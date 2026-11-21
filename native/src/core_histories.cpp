#include "core_histories.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <stdexcept>

namespace coc {
Row CoreHistories::list(World& world, Row object, std::string_view name) {
    Row value = world.attribute(object, name);
    if (value == missing) {
        value = world.new_list({});
        world.set_attribute(object, name, value);
    }
    return world.source.field(world.resolve(value), "items");
}
Row CoreHistories::good_list(World& world, Row object, std::string_view name, std::string_view good) {
    Row items = world.source.field(world.resolve(world.field(object, name)), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row entry = world.source.child(items, i), key = world.source.child(entry, 0);
        auto label = world.source.nodes[key].tag == 's' ? world.source.string(key) : world.source.string(world.source.field(key, "name"));
        if (label == good) return world.source.field(world.resolve(world.source.child(entry, 1)), "items");
    }
    return missing;
}
void CoreHistories::append(World& world, Row items, double value, bool floating) {
    if (items != missing) world.source.append_child(items, floating ? world.source.add_number(value) : world.source.add_integer(value));
}
double CoreHistories::last(const World& world, Row items, double fallback) {
    if (items == missing || !world.source.nodes[items].count) return fallback;
    return world.source.numeric(world.source.child(items, world.source.nodes[items].count - 1));
}
CoreHistories::CoreHistories(World& world, const TurnSchedule& schedule) {
    auto& source = world.source;
    std::vector<uint8_t> active;
    for (Row object : world.regions.objects) active.push_back(!world.flag(object, "wilderness"));
    for (const auto& group : schedule.groups) if (group.province != missing)
        for (Row row : group.regions) active[row] = true;
    Row schema = source.field(source.root, "goods");
    auto commodity = [&](std::string_view name) -> uint32_t {
        for (uint32_t i = 0; i < source.nodes[schema].count; ++i) {
            Row item = source.child(schema, i);
            if (source.string(source.field(item, "name")) == name) return source.integer(source.field(item, "value"));
        }
        throw std::runtime_error("Unknown history commodity");
    };
    food = commodity("food"); wood = commodity("wood"); furniture = commodity("furniture"); gov = commodity("gov");
    for (Row object : world.actors.objects) {
        output.push_back(commodity(source.string(source.field(world.field(object, "output"), "name"))));
        corporate.push_back(world.flag(object, "is_corporation"));
        government.push_back(world.flag(object, "is_government"));
        trader.push_back(world.flag(object, "is_trader"));
        std::vector<std::string> illnesses;
        Row items = source.field(world.resolve(world.field(object, "diseases")), "items");
        for (uint32_t i = 0; i < source.nodes[items].count; ++i) illnesses.emplace_back(source.string(source.child(items, i)));
        diseases.push_back(std::move(illnesses));
        Row workers = source.field(world.resolve(world.field(object, "employees")), "items");
        employees.push_back(source.nodes[workers].count);
        Row shifts = world.attribute(object, "shift_hours");
        shift_hours.push_back(shifts == missing ? 8 : source.numeric(shifts));
    }
    for (Row row = 0; row < world.regions.objects.size(); ++row) {
        Region region{};
        Row object = region.object = world.regions.objects[row];
        region.active = active[row]; region.bank = world.regions.banks[row];
        Row charity = world.field(world.field(object, "_institutions"), "charity");
        region.charity_account = source.is_null(charity) ? missing : world.resolve(world.field(charity, "agent"));
        auto bind = [&](std::string_view name) { return list(world, object, name); };
        region.population = bind("total_population"); region.living_cost = bind("cost_of_living_log");
        region.gdp = bind("gdp_log"); region.total_cash = bind("total_cash_log"); region.bank_cash = bind("bank_cash_log");
        region.surplus_value = bind("surplus_value_log"); region.exploitation_rate = bind("rate_of_exploitation_log");
        region.trader_cash = bind("trader_cash_log"); region.population_rate = bind("population_change_rate_log");
        region.social = bind("social_class_log"); region.unrest = bind("unrest_log"); region.disease = bind("disease_cases_log");
        region.tax = bind("tax_distribution_log"); region.forage = bind("forage_log");
        region.tenure = bind("tenure_log");
        region.shifts = bind("avg_shift_hours_log");
        region.infants = bind("infant_fatalities_log");
        region.dead_population = bind("dead_pop");
        region.dead_starved_population = bind("dead_starved_population");
        region.cumulative_starved_deaths = last(world, region.dead_starved_population);
        Row pending_infants = world.attribute(object, "infant_fatalities_this_turn");
        if (pending_infants != missing) region.pending_infants = source.integer(pending_infants);
        region.faction_support = bind("faction_support_log"); region.faction_grievance = bind("faction_grievance_log");
        region.initial_cost = source.numeric(world.field(object, "cost_of_living"));
        region.workday = source.numeric(world.field(object, "workday_cap"));
        if (region.active) {
            Row factions = world.field(world.field(object, "factions"), "factions");
            Row keys = source.field(world.resolve(factions), "insertion_keys");
            for (uint32_t i = 0; i < source.nodes[keys].count; ++i) {
                std::string name(source.string(source.child(keys, i)));
                Row faction = world.dictionary(factions, name);
                region.supports.emplace_back(name, source.numeric(world.field(faction, "support")));
                Row grievances = world.field(faction, "grievances");
                Row grievance_keys = source.field(world.resolve(grievances), "insertion_keys");
                OrderedArithmetic total;
                for (uint32_t j = 0; j < source.nodes[grievance_keys].count; ++j) {
                    Row value = world.dictionary(grievances, source.string(source.child(grievance_keys, j)));
                    total.add(source.numeric(value), source.nodes[value].tag == 'd');
                }
                region.grievances.emplace_back(name, std::max(0.0, total.value()));
            }
        }
        region.source_counters[0] = bind("food_foraged_log"); region.source_counters[1] = bind("food_purchased_log");
        region.pending_trade[0] = bind("export_value_log"); region.pending_trade[1] = bind("import_value_log"); region.pending_trade[2] = bind("net_trade_value_log");
        auto constant = [&](std::string_view name, double value, bool floating = true) {
            region.constants.push_back({bind(name), value, floating});
        };
        region.trade_flow = bind("trade_flow_log");
        for (auto name : {"protest_energy_log", "medical_spending_private_log", "medical_spending_public_log"}) constant(name, 0);
        for (auto name : {"workplace_accidents_log", "sabotage_log", "untreated_cases_log"}) constant(name, 0, false);
        for (auto name : {"avg_alienation_log", "avg_health_attrition_log", "avg_consciousness_log", "strikers_log", "broken_machinery_log"})
            constant(name, region.active ? last(world, bind(name)) : 0);
        constant("entertainment_log", region.active ? source.numeric(world.field(object, "entertainment_level")) : 0);
        for (auto pair : {std::make_pair("soil_fertility_log", "soil_fertility"), {"nutrition_density_log", "nutrition_density"},
                          {"pollution_air_log", "pollution_air"}, {"pollution_water_log", "pollution_water"}, {"pollution_soil_log", "pollution_soil"}})
            constant(pair.first, source.numeric(world.field(object, pair.second)));
        constant("workday_cap_log", region.workday);
        for (auto name : {"rent_collected_log", "rent_arrears_log", "tribute_collected_log"}) constant(name, 0);
        Row fatalities = world.attribute(object, "disease_fatalities_this_turn");
        constant("disease_fatalities_log", region.active && fatalities != missing ? source.numeric(fatalities) : 0, false);
        if (region.active) {
            uint64_t confined = 0;
            for (auto position = world.regions.actor_offsets[row]; position < world.regions.actor_offsets[row + 1]; ++position) {
                auto actor = world.regions.actor_roster[position];
                if (world.actors.alive[actor] && world.flag(world.actors.objects[actor], "in_workhouse")) ++confined;
            }
            constant("workhouse_inmates_log", confined, false);
        }
        Row goods = source.field(world.resolve(world.field(object, "goods")), "items");
        Row recipes = source.field(world.resolve(world.field(object, "recipes")), "items");
        for (uint32_t i = 0; i <= source.nodes[goods].count; ++i) {
            bool is_trader = i == source.nodes[goods].count;
            auto name = is_trader ? std::string_view("trader") : source.string(source.field(source.child(goods, i), "name"));
            Good good{};
            good.id = is_trader ? UINT32_MAX : commodity(name);
            auto series = [&](std::string_view history) { return good_list(world, object, history, name); };
            good.population = series("population_log"); good.hungry = series("hungry_log"); good.cash = series("cash_log");
            good.inventory = series("inventory_log"); good.per_capita = series("per_capita_inventory"); good.gini = series("gini_log");
            good.price = name == "gov" || is_trader ? missing : series("price_log");
            good.production = name == "gov" ? missing : series("production_log"); good.gdp = name == "gov" ? missing : series("gdp_by_profession_log");
            good.recipe = missing;
            if (!is_trader) for (uint32_t j = 0; j < source.nodes[recipes].count; ++j) {
                Row entry = source.child(recipes, j);
                if (source.string(source.field(source.child(entry, 0), "name")) == name)
                    good.recipe = source.child(entry, 1);
            }
            if (!region.active && name != "gov" && !is_trader)
                for (auto history : {"demand_ratio_log", "demand_log", "supply_log", "sold_log"})
                    region.constants.push_back({series(history), 0, false});
            if (name != "gov" || region.active) region.goods.push_back(good);
        }
        if (!region.active) for (auto name : {"food", "wood", "furniture", "transport"})
            for (auto history : {"export_vol", "export_val", "import_vol", "import_val", "price_spread_log"})
                region.constants.push_back({good_list(world, object, history, name), 0, false});
        if (region.active) {
            Row groups = source.field(world.resolve(world.field(object, "bought_log")), "items");
            for (uint32_t i = 0; i < source.nodes[groups].count; ++i) {
                Row table = source.child(source.child(groups, i), 1);
                Row entries = source.field(world.resolve(table), "items");
                for (uint32_t j = 0; j < source.nodes[entries].count; ++j)
                    region.bought.push_back(source.field(world.resolve(source.child(source.child(entries, j), 1)), "items"));
            }
        }
        regions.push_back(std::move(region));
    }
    scratch.reserve(world.actors.ids.size());
    start_cash.resize(output.size()); start_deposits.resize(output.size());
    delta_cash.resize(output.size()); delta_deposits.resize(output.size());
}
void CoreHistories::close_world(World& world) {
    for (const auto& region : regions) {
        for (size_t i = 0; i < 3; ++i) append(world, region.pending_trade[i], region.trade_values[i]);
        append(world, region.trade_flow, region.trade_values[2]);
    }
}
void CoreHistories::record_trade_pair(World& world, Row source, Row destination,
                                      std::string_view good, int64_t quantity, double value) {
    append(world, good_list(world, source, "export_vol", good), quantity, false);
    append(world, good_list(world, source, "export_val", good), value);
    append(world, good_list(world, destination, "import_vol", good), quantity, false);
    append(world, good_list(world, destination, "import_val", good), value);
}
void CoreHistories::set_trade_values(Row region, double exports, double imports) {
    auto& values = regions.at(region).trade_values;
    values[0] = exports;
    values[1] = imports;
    values[2] = exports - imports;
}
}
