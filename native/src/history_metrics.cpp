#include "core_histories.hpp"
#include "ordered_arithmetic.hpp"
#include "exact_mean.hpp"
#include <algorithm>
#include <stdexcept>

namespace coc {
void CoreHistories::set_production(Row row, uint32_t good_id, double units) {
    for (auto& good : regions.at(row).goods)
        if (good.id == good_id) { good.production_this_turn += units; return; }
}

void CoreHistories::add_firm_surplus(Row row, double surplus, double variable_capital) {
    auto& region = regions.at(row);
    region.surplus_this_turn += surplus;
    region.variable_capital_this_turn += std::max(0.0, variable_capital);
}

void CoreHistories::set_food_purchased(World& world, Row row, int64_t units) {
    Row history = regions.at(row).source_counters[1];
    if (!world.source.nodes[history].count) throw std::runtime_error("Missing food purchased history sample");
    world.source.set_integer(world.source.child(history, world.source.nodes[history].count - 1), units);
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
        if (corporate[actor]) {
            workers += employees[actor];
            weighted += shift_hours[actor] * std::max<uint32_t>(1, employees[actor]);
        }
    }
    region.average_shift = workers ? weighted / workers : 8;
}
void CoreHistories::capture_deltas(World& world, const BankSettlement& banks, Row row) {
    for (auto actor = world.regions.actor_offsets[row]; actor < world.regions.actor_offsets[row + 1]; ++actor) {
        delta_cash[actor] = world.actors.cash[actor] - start_cash[actor];
        delta_deposits[actor] = banks.deposit_balance(regions[row].bank, world.actors.objects[actor]) - start_deposits[actor];
    }
}
void CoreHistories::save(World& world) const {
    for (Row actor = 0; actor < output.size(); ++actor) if (regions[world.actors.regions[actor]].opened) {
        Row object = world.actors.objects[actor];
        world.set_attribute(object, "_start_cash", world.source.add_number(start_cash[actor]));
        world.set_attribute(object, "_start_deposits", world.source.add_number(start_deposits[actor]));
        world.set_attribute(object, "_delta_cash", world.source.add_number(delta_cash[actor]));
        world.set_attribute(object, "_delta_deposits", world.source.add_number(delta_deposits[actor]));
    }
}
double CoreHistories::gini(World& world, std::vector<Row>& actors) const {
    if (actors.empty()) return 0;
    std::stable_sort(actors.begin(), actors.end(), [&](Row a, Row b) { return world.actors.cash[a] < world.actors.cash[b]; });
    OrderedArithmetic total, weighted;
    for (size_t i = 0; i < actors.size(); ++i) {
        Row actor = actors[i];
        total.add(world.actors.cash[actor], world.actors.cash_floating[actor]);
        weighted.add((i + 1) * world.actors.cash[actor], world.actors.cash_floating[actor]);
    }
    double n = actors.size();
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
        scratch.clear();
        if (region.active) for (auto i = begin; i < end; ++i) {
            Row actor = order.rows[i];
            auto offset = world.actors.inventory_offsets[actor];
            if (trading) {
                if (!trader[actor] || !world.actors.alive[actor]) continue;
                ++population;
                trader_cash.add(world.actors.cash[actor], world.actors.cash_floating[actor]);
                if (nutrition.hunger(actor) > 0) ++hungry;
                inventory += world.actors.inventory[offset + food] + world.actors.inventory[offset + wood] + world.actors.inventory[offset + furniture];
                if (output[actor] != food) per_capita.add(world.actors.inventory[offset + food]);
                if (output[actor] == food) scratch.push_back(actor);
                continue;
            }
            if (output[actor] == good.id && nutrition.hunger(actor) > 0) ++hungry;
            if (!trader[actor] && !governing && output[actor] != good.id) per_capita.add(world.actors.inventory[offset + good.id]);
            if (trader[actor] || !world.actors.alive[actor] || output[actor] != good.id) continue;
            if (corporate[actor] || !governing) cash += world.actors.cash[actor];
            if (!governing) inventory += world.actors.inventory[offset + good.id];
            if (!corporate[actor] && !governing) { ++population; scratch.push_back(actor); }
        }
        if (!region.active && good.id == food) population = end - begin;
        append(world, good.population, population, false);
        append(world, good.hungry, hungry, false);
        append(world, good.cash, trading ? trader_cash.value() : cash);
        if (!governing) {
            append(world, good.inventory, inventory);
            append(world, good.per_capita, per_capita.value());
        }
        double inequality = region.active && turn % 10 != 0 ? last(world, good.gini) : gini(world, scratch);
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
    double equity = region.active ? banks.equity(region.bank) : 0;
    append(world, region.bank_cash, equity);
    OrderedArithmetic cash, trader_cash;
    double need = 0;
    for (auto i = begin; i < end; ++i) {
        Row actor = order.rows[i];
        cash.add(world.actors.cash[actor], world.actors.cash_floating[actor]);
        if (trader[actor]) trader_cash.add(world.actors.cash[actor], world.actors.cash_floating[actor]);
        if (world.actors.alive[actor] && !corporate[actor] && !government[actor]) need += nutrition.basic(actor);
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
        world.source.append_child(region.social, social.distribution(world, order, row));
        world.set_attribute(region.object, "unrest_flag", world.source.add_boolean(false));
        world.set_attribute(region.object, "fertilizer_consumed_last_turn", world.source.add_number(0));
        world.set_attribute(region.object, "fertilizer_inflow_last_turn", world.source.add_number(0));
        std::vector<Row> traders;
        for (auto i = begin; i < end; ++i) if (trader[order.rows[i]] && world.actors.alive[order.rows[i]])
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
}
}
