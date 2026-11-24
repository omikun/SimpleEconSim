#include "core_histories.hpp"
#include "ordered_arithmetic.hpp"
#include "exact_mean.hpp"
#include <algorithm>
#include <stdexcept>

namespace coc {
void CoreHistories::append_actor(const World& world, Row actor) {
    if (actor != employees.size()) throw std::runtime_error("History actors must append in slot order");
    employees.push_back(world.employee_count(actor));
    start_cash.push_back(0);
    start_deposits.push_back(0);
    delta_cash.push_back(0);
    delta_deposits.push_back(0);
}
void CoreHistories::set_production(Row row, uint32_t good_id, double units) {
    for (auto& good : regions.at(row).goods)
        if (good.id == good_id) { good.production_this_turn += units; return; }
}

void CoreHistories::add_firm_surplus(Row row, double surplus, double variable_capital) {
    auto& region = regions.at(row);
    region.surplus_this_turn += surplus;
    region.variable_capital_this_turn += std::max(0.0, variable_capital);
}

void CoreHistories::record_birth(World& world, Row row, Row newborn_reference) {
    auto& source = world.source;
    Row child = world.resolve(newborn_reference);
    Row output_value = world.field(child, "output");
    auto output_name = source.string(source.field(world.resolve(output_value), "name"));
    Row schema = source.field(source.root, "goods");
    uint32_t output_id = UINT32_MAX;
    for (uint32_t i = 0; i < source.nodes[schema].count; ++i) {
        Row good = source.child(schema, i);
        if (source.string(source.field(good, "name")) == output_name) {
            output_id = source.integer(source.field(good, "value"));
            break;
        }
    }
    if (output_id == UINT32_MAX) throw std::runtime_error("Unknown newborn output in history record");
    Newborn newborn{child, output_id};
    regions.at(row).newborns.push_back(std::move(newborn));
}
void CoreHistories::record_death(Row row, bool starved) {
    auto& region = regions.at(row);
    ++region.deaths_this_turn;
    if (starved) ++region.starved_deaths_this_turn;
}

void CoreHistories::record_infant_fatality(World& world, Row row) {
    auto& region = regions.at(row);
    ++region.pending_infants;
    world.set_attribute(region.object, "infant_fatalities_this_turn",
                        world.source.add_integer(int64_t(region.pending_infants)));
}

void CoreHistories::set_disease_summary(World& world, Row row,
                                        const std::array<uint64_t, 5>& cases,
                                        double private_spending, double public_spending,
                                        uint64_t untreated) {
    auto& region = regions.at(row);
    region.disease_cases = cases;
    region.disease_summary_set = true;
    const std::array<std::pair<std::string_view, double>, 3> values = {{
        {"medical_spending_private_log", private_spending},
        {"medical_spending_public_log", public_spending},
        {"untreated_cases_log", double(untreated)},
    }};
    for (const auto& [name, value] : values) {
        const Row history = world.attribute(region.object, name);
        const Row items = history == missing || world.source.is_null(history)
            ? missing : world.source.field(world.resolve(history), "items");
        for (auto& constant : region.constants)
            if (constant.items == items) constant.value = value;
    }
}

void CoreHistories::set_food_purchased(World& world, Row row, int64_t units) {
    Row history = regions.at(row).source_counters[1];
    if (!world.source.nodes[history].count) throw std::runtime_error("Missing food purchased history sample");
    world.source.set_integer(world.source.child(history, world.source.nodes[history].count - 1), units);
}
void CoreHistories::set_food_foraged(World& world, Row row, double units) {
    auto& region = regions.at(row);
    Row history = region.source_counters[0];
    if (!world.source.nodes[history].count) throw std::runtime_error("Missing food foraged history sample");
    world.source.set_number(world.source.child(history, world.source.nodes[history].count - 1), units);
    if (!world.wilderness_enabled || !world.regions.wilderness[row]) return;

    const double price = world.source.numeric(world.dictionary(
        world.region_recipe(row, food), "price"));
    const double nominal_output = units * price;
    for (const auto& good : region.goods) if (good.id == food) {
        auto set_last = [&](Row items, double value) {
            if (items != missing && world.source.nodes[items].count)
                world.source.set_number(world.source.child(items, world.source.nodes[items].count - 1), value);
        };
        set_last(good.production, units);
        set_last(good.gdp, nominal_output);
    }
    if (region.gdp != missing && world.source.nodes[region.gdp].count)
        world.source.set_number(world.source.child(region.gdp, world.source.nodes[region.gdp].count - 1), nominal_output);

    uint64_t residents = 0;
    for (Row position = world.regions.actor_offsets[row];
         position < world.regions.actor_offsets[row + 1]; ++position)
        residents += world.actors.alive[world.regions.actor_roster[position]];
    if (world.source.nodes[region.forage].count) {
        Row record = world.source.child(region.forage, world.source.nodes[region.forage].count - 1);
        Row tuple = world.source.field(record, "tuple");
        world.source.set_number(world.source.child(tuple, 1), units);
        world.source.set_integer(world.source.child(tuple, 2), int64_t(residents));
    }
}
void CoreHistories::begin_region(World& world, const BankSettlement& banks, const ActorOrder& order, Row row) {
    auto& region = regions[row];
    region.opened = true;
    uint64_t workers = 0;
    double weighted = 0;
    for (auto i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
        Row actor = order.rows[i];
        start_cash[actor] = world.actors.cash[actor];
        start_deposits[actor] = banks.deposit_balance(region.bank, world.actors.objects[actor]);
        if (world.has_actor_role(actor, CorporationRole)) {
            workers += employees[actor];
            weighted += world.actors.shift_hours[actor] * std::max<uint32_t>(1, employees[actor]);
        }
    }
    region.average_shift = workers ? weighted / workers : 8;
}
void CoreHistories::capture_deltas(World& world, const BankSettlement& banks, Row row) {
    for (auto position = world.regions.actor_offsets[row]; position < world.regions.actor_offsets[row + 1]; ++position) {
        auto actor = world.regions.actor_roster[position];
        delta_cash[actor] = world.actors.cash[actor] - start_cash[actor];
        delta_deposits[actor] = banks.deposit_balance(regions[row].bank, world.actors.objects[actor]) - start_deposits[actor];
    }
}
void CoreHistories::save(World& world) const {
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) if (regions[world.actors.regions[actor]].opened) {
        Row object = world.actors.objects[actor];
        world.set_attribute(object, "_start_cash", world.source.add_number(start_cash[actor]));
        world.set_attribute(object, "_start_deposits", world.source.add_number(start_deposits[actor]));
        world.set_attribute(object, "_delta_cash", world.source.add_number(delta_cash[actor]));
        world.set_attribute(object, "_delta_deposits", world.source.add_number(delta_deposits[actor]));
    }
}
double CoreHistories::gini(World& world, std::vector<Row>& actors,
                           const std::vector<std::pair<double, bool>>& extra_cash) const {
    if (actors.empty() && extra_cash.empty()) return 0;
    std::vector<std::pair<double, bool>> cash;
    cash.reserve(actors.size() + extra_cash.size());
    for (Row actor : actors) cash.emplace_back(world.actors.cash[actor], world.actors.cash_floating[actor]);
    cash.insert(cash.end(), extra_cash.begin(), extra_cash.end());
    std::stable_sort(cash.begin(), cash.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    OrderedArithmetic total, weighted;
    for (size_t i = 0; i < cash.size(); ++i) {
        total.add(cash[i].first, cash[i].second);
        weighted.add((i + 1) * cash[i].first, cash[i].second);
    }
    double n = cash.size();
    return total.value() == 0 ? 0 : (2 * weighted.value()) / (n * total.value()) - (n + 1) / n;
}
void CoreHistories::sample_goods(World& world, Nutrition& nutrition, const ActorOrder& order,
                                 Region& region, Row row, uint64_t turn) {
    auto begin = world.regions.actor_offsets[row], end = world.regions.actor_offsets[row + 1];
    for (auto& good : region.goods) {
        bool trading = good.id == UINT32_MAX;
        bool governing = !trading && good.id == gov;
        double cash = 0, inventory = 0;
        uint64_t population = 0, hungry = 0;
        OrderedArithmetic trader_cash;
        ExactMean per_capita;
        std::vector<std::pair<double, bool>> newborn_cash;
        scratch.clear();
        if (region.active) for (auto i = begin; i < end; ++i) {
            Row actor = order.rows[i];
            auto offset = world.actors.inventory_offsets[actor];
            if (trading) {
                if (!world.has_actor_role(actor, TraderRole) || !world.actors.alive[actor]) continue;
                ++population;
                trader_cash.add(world.actors.cash[actor], world.actors.cash_floating[actor]);
                if (nutrition.hunger(actor) > 0) ++hungry;
                inventory += world.actors.inventory[offset + food] + world.actors.inventory[offset + wood] + world.actors.inventory[offset + furniture];
                if (world.actor_output(actor) != food) per_capita.add(world.actors.inventory[offset + food]);
                if (world.actor_output(actor) == food) scratch.push_back(actor);
                continue;
            }
            if (world.actor_output(actor) == good.id && nutrition.hunger(actor) > 0) ++hungry;
            if (!world.has_actor_role(actor, TraderRole) && world.actors.alive[actor] && !governing
                    && world.actor_output(actor) != good.id)
                per_capita.add(world.actors.inventory[offset + good.id]);
            if (world.has_actor_role(actor, TraderRole) || !world.actors.alive[actor]
                    || world.actor_output(actor) != good.id) continue;
            if (world.has_actor_role(actor, CorporationRole) || !governing) cash += world.actors.cash[actor];
            if (!governing) inventory += world.actors.inventory[offset + good.id];
            if (!world.has_actor_role(actor, CorporationRole) && !governing) { ++population; scratch.push_back(actor); }
        }
        if (region.active && !trading) for (const auto& newborn : region.newborns) {
            Row cash_cell = world.field(newborn.object, "cash");
            Row inventory_items = world.source.field(world.resolve(world.field(newborn.object, "inventory")), "items");
            if (world.source.nodes[inventory_items].count <= good.id) continue;
            if (newborn.output == good.id && !governing) {
                ++population;
                double cash_now = world.source.numeric(cash_cell);
                cash += cash_now;
                inventory += world.source.numeric(world.source.child(inventory_items, good.id));
                newborn_cash.emplace_back(cash_now, world.source.nodes[cash_cell].tag == 'd');
            }
            if (!governing && newborn.output != good.id)
                per_capita.add(world.source.numeric(world.source.child(inventory_items, good.id)));
        }
        if (!region.active && good.id == food) {
            population = 0;
            for (auto position = begin; position < end; ++position)
                population += world.actors.alive[order.rows[position]];
        }
        append(world, good.population, population, false);
        append(world, good.hungry, hungry, false);
        append(world, good.cash, trading ? trader_cash.value() : cash);
        if (!governing) {
            append(world, good.inventory, inventory);
            append(world, good.per_capita, per_capita.value());
        }
        double inequality = region.active && turn % 10 != 0 ? last(world, good.gini) : gini(world, scratch, newborn_cash);
        append(world, good.gini, inequality);
        const double price = good.recipe == missing ? 0 :
            world.source.numeric(world.dictionary(good.recipe, "price"));
        append(world, good.price, price);
        append(world, good.production, good.production_this_turn);
        const double nominal_output = good.gdp == missing ? 0 : good.production_this_turn * price;
        region.gdp_this_turn += nominal_output;
        append(world, good.gdp, nominal_output);
        good.production_this_turn = 0;
    }
}
void CoreHistories::sample(World& world, Nutrition& nutrition, BankSettlement& banks,
                           const ActorOrder& order, const Opening& opening, SocialStatus& social, Row row, uint64_t turn) {
    auto& region = regions.at(row);
    auto begin = world.regions.actor_offsets[row], end = world.regions.actor_offsets[row + 1];
    const bool resident_history = region.active ||
        (world.wilderness_enabled && world.regions.wilderness[row]);
    for (const auto& constant : region.constants) append(world, constant.items, constant.value, constant.floating);
    sample_goods(world, nutrition, order, region, row, turn);
    uint64_t population = 0;
    for (const auto& good : region.goods) population += last(world, good.population);
    append(world, region.population, population, false);
    append(world, region.living_cost, region.active ? opening.costs[row] : region.initial_cost);
    append(world, region.gdp, region.gdp_this_turn);
    region.gdp_this_turn = 0;
    append(world, region.surplus_value, region.surplus_this_turn);
    append(world, region.exploitation_rate, region.variable_capital_this_turn > 0
        ? region.surplus_this_turn / region.variable_capital_this_turn : 0);
    region.surplus_this_turn = 0;
    region.variable_capital_this_turn = 0;
    append(world, region.shifts, region.average_shift);
    append(world, region.dead_population, resident_history ? region.deaths_this_turn : 0, false);
    region.cumulative_starved_deaths += region.starved_deaths_this_turn;
    append(world, region.dead_starved_population,
           resident_history ? region.cumulative_starved_deaths : 0, false);
    region.deaths_this_turn = 0;
    region.starved_deaths_this_turn = 0;
    double equity = region.active ? banks.equity(region.bank) : 0;
    append(world, region.bank_cash, equity);
    OrderedArithmetic cash, trader_cash;
    double need = 0;
    for (auto i = begin; i < end; ++i) {
        Row actor = order.rows[i];
        cash.add(world.actors.cash[actor], world.actors.cash_floating[actor]);
        if (world.has_actor_role(actor, TraderRole)) trader_cash.add(world.actors.cash[actor], world.actors.cash_floating[actor]);
        if (world.actors.alive[actor] && !world.has_actor_role(actor, CorporationRole)
            && !world.has_actor_role(actor, GovernmentRole)) need += nutrition.basic(actor);
    }
    for (const auto& newborn : region.newborns) {
        Row value = world.field(newborn.object, "cash");
        double amount = world.source.numeric(value);
        cash.add(amount, world.source.nodes[value].tag == 'd');
    }
    double charity = region.charity_account == missing ? 0 : banks.liquid_cash(world, region.bank, region.charity_account);
    append(world, region.total_cash, region.active ? cash.value() + equity + charity : 0);
    append(world, region.trader_cash, region.active ? trader_cash.value() : 0);
    auto count = world.source.nodes[region.population].count;
    double baseline = count >= 10 ? world.source.numeric(world.source.child(region.population, count - 10)) : 0;
    append(world, region.population_rate, region.active && baseline > 0 ? (population - baseline) / baseline * 100 : 0);
    world.set_attribute(region.object, "food_turn_need", world.source.add_integer(need));
    if (region.active) {
        append(world, region.infants, region.pending_infants, false);
        region.pending_infants = 0;
        world.set_attribute(region.object, "infant_fatalities_this_turn", world.source.add_integer(0));
        social.update(world, row);
        Row social_classes = social.distribution(world, order, row);
        for (const auto& newborn : region.newborns) {
            std::string_view newborn_class = social.update_newborn(world, row, newborn.object);
            Row count = world.dictionary_find(social_classes, newborn_class);
            const uint64_t next = count == missing ? 1 : world.source.integer(count) + 1;
            world.dictionary_put(social_classes, newborn_class, world.source.add_integer(int64_t(next)));
        }
        world.source.append_child(region.social, social_classes);
        world.set_attribute(region.object, "unrest_flag", world.source.add_boolean(false));
        world.set_attribute(region.object, "fertilizer_consumed_last_turn", world.source.add_number(0));
        world.set_attribute(region.object, "fertilizer_inflow_last_turn", world.source.add_number(0));
        std::vector<Row> traders;
        for (auto i = begin; i < end; ++i) if (world.has_actor_role(order.rows[i], TraderRole) && world.actors.alive[order.rows[i]])
            traders.push_back(world.reference(world.actors.objects[order.rows[i]]));
        world.set_attribute(region.object, "trader_agents", world.new_list(traders));
        for (Row history : region.bought) append(world, history, 0, false);
    } else {
        Row classes = world.new_dictionary();
        world.dictionary_put(classes, "serf", world.source.add_integer(end - begin));
        world.source.append_child(region.social, classes);
    }
    append(world, region.tenure, region.active ? social.commons(row) : 1);
    for (Row history : region.source_counters) append(world, history, 0, false);
    neutral_records(world, order, region, row, turn);
    region.newborns.clear();
}
}
