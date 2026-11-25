#include "market_outlook.hpp"
#include "cash_obligations.hpp"
#include "ordered_arithmetic.hpp"
#include "production_helpers.hpp"
#include "market_quotes.hpp"
#include "work_allocation.hpp"
#include <algorithm>
#include <cmath>
#include <string_view>

namespace coc {
namespace {
double number(const World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
std::string_view text(const World& world, Row object, std::string_view name) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? std::string_view{} : world.source.string(value);
}
Row keyed_good(const World& world, Row dictionary, std::string_view name) {
    if (dictionary == missing || world.source.is_null(dictionary)) return missing;
    Row items = world.source.field(world.resolve(dictionary), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row pair = world.source.child(items, i), key = world.source.child(pair, 0);
        if (world.source.nodes[key].tag != 'o') continue;
        Row label = world.source.find(key, "name");
        if (label != missing && world.source.string(label) == name) return world.source.child(pair, 1);
    }
    return missing;
}
double recipe_number(const World& world, Row recipe, std::string_view key, double fallback = 0) {
    if (recipe == missing) return fallback;
    Row value = world.dictionary_find(recipe, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
std::string enum_name(const World& world, Row value) {
    return value == missing || world.source.is_null(value) ? "" : std::string(world.source.string(world.source.field(value, "name")));
}
double access(const World& world, Row region, Row actor, std::string_view resource) {
    Row tile = world.regions.objects[region], rights = world.attribute(tile, "access_rights");
    if (rights == missing || world.source.is_null(rights)) return 0;
    Row entries = world.source.field(world.resolve(rights), "items"), list = missing;
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i), id = world.source.child(pair, 0);
        if (world.source.numeric(id) == double(world.actors.ids[actor])) { list = world.source.child(pair, 1); break; }
    }
    if (list == missing) return 0;
    Row plots = world.source.field(world.resolve(world.field(world.field(tile, "tenure"), "plots")), "items");
    Row items = world.source.field(world.resolve(list), "items");
    double total = 0;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row right = world.resolve(world.source.child(items, i));
        if (text(world, right, "resource") != resource) continue;
        auto plot_id = text(world, right, "plot_id");
        for (uint32_t j = 0; j < world.source.nodes[plots].count; ++j) {
            Row plot = world.resolve(world.source.child(plots, j));
            if (text(world, plot, "plot_id") != plot_id) continue;
            auto tenure = enum_name(world, world.field(plot, "tenure"));
            double weight = tenure == "FEUDAL" || tenure == "COMMONS" ? 1 : tenure == "LEASEHOLD" ? .5 : 0;
            total += number(world, plot, "fraction") * weight * number(world, right, "usable_share");
            break;
        }
    }
    return std::clamp(total, 0.0, 1.0);
}
}
MarketOutlook corporate_credit_outlook(World& world, const BankSettlement& banks,
                                       const WorkAllocation& work, const MarketSales& sales,
                                       Row actor, uint64_t turn) {
    if (actor >= world.actors.objects.size() || !world.actors.alive[actor]
            || !world.has_actor_role(actor, CorporationRole)) return {false, false, 0};
    const Row firm = world.actors.objects[actor];
    if (world.flag(firm, "business_closed") || !world.actor_pay_mode_allows_cash(actor))
        return {true, false, 0};
    const Row region = world.actors.regions[actor];
    const std::string output(world.actor_output_name(actor));
    if (output.empty() || output == "food" || output == "prepared_food" || output == "wood"
            || output == "cotton" || output == "sugar" || output == "tobacco")
        return {false, false, 0};
    const Row recipe = production_detail::recipe_for(world, region, output);
    if (recipe == missing || production_detail::recipe_flag(world, recipe, "import_only")
            || production_detail::recipe_number(world, recipe, "setup_units") > 0)
        return {false, false, 0};
    const double input_count = production_detail::recipe_number(world, recipe, "numInput");
    const double base = production_detail::recipe_number(world, recipe, "production");
    const double max_inventory = production_detail::recipe_number(world, recipe, "maxinv");
    const std::string_view input_name = production_detail::enum_name(
        world, world.dictionary_find(recipe, "input"));
    const Row input_good = world.commodity_id(input_name);
    const Row output_good = world.commodity_id(output);
    const Row input_recipe = input_good == missing ? missing : world.region_recipe(region, input_good);
    if (input_count <= 0 || base <= 0 || max_inventory <= 0
            || input_good == missing || output_good == missing || input_recipe == missing)
        return {false, false, 0};

    std::vector<Row> workers;
    OrderedArithmetic payroll_total;
    const size_t listed = world.employee_count(actor);
    for (size_t i = 0; i < listed; ++i) {
        const Row worker = world.employee_at(actor, i);
        if (!world.actors.alive[worker] || world.actors.regions[worker] != region
                || world.actors.employers[worker] != actor || work.withholds_work(world, worker)) continue;
        workers.push_back(worker);
        double pay = world.actor_wage(actor, number(world, firm, "wage"));
        const Row agreement = world.attribute(world.actors.objects[worker], "labor_agreement");
        if (agreement != missing && !world.source.is_null(agreement)
                && world.flag(agreement, "active")
                && number(world, agreement, "firm_id", -1) == double(world.actors.ids[actor]))
            pay = number(world, agreement, "pay_rate", pay);
        payroll_total.add(std::max(0.0, pay), true);
    }
    if (workers.empty()) return {true, true, -banks.loan_interest_due(world, firm)};

    const double shift_hours = std::clamp(world.actor_shift_hours(actor), 0.0, 16.0);
    auto shift = [](double hours) {
        if (hours <= 0) return 0.0;
        return hours >= 8 ? std::min(1.5, 1 + .5 * (hours - 8) / 8)
                          : std::max(.25, hours / 8);
    };
    double effort_total = 0;
    for (Row worker : workers) {
        double hours = shift_hours, pace = 1;
        const Row agreement = world.attribute(world.actors.objects[worker], "labor_agreement");
        if (agreement != missing && !world.source.is_null(agreement)
                && world.flag(agreement, "active")
                && number(world, agreement, "firm_id", -1) == double(world.actors.ids[actor])) {
            hours = std::clamp(number(world, agreement, "hours", shift_hours), 0.0, 16.0);
            pace = std::clamp(number(world, agreement, "pace", 1), .25, 2.0);
        }
        const double pace_factor = std::min(1.25, pace) + std::max(0.0, pace - 1.25) * .15;
        const double fatigue = std::clamp(world.actors.work_fatigue[worker], 0.0, 4.0);
        effort_total += shift(hours) * pace_factor * std::max(.4, 1 - fatigue * .20)
                      * std::max(0.0, work.forecast_main_hours(worker, turn));
    }
    const double slots = double(workers.size());
    const double coefficient = slots < 4 ? .15 : slots < 8 ? .20 : slots < 12 ? .25 : .30;
    double units_per_slot = base * (1 + coefficient * slots)
        * production_detail::terrain_factor(world, region, output) * effort_total / slots;
    const double machinery = std::max(0.0, number(world, firm, "machinery_level", 1)
                                           - number(world, firm, "broken_machinery"));
    if (machinery < 1) units_per_slot *= .5;
    else if (machinery > 1) units_per_slot *= 1 + .4 * std::min(3.0, machinery - 1);

    const uint32_t inventory_begin = world.actors.inventory_offsets[actor];
    const double input_stock = world.actors.inventory[inventory_begin + input_good];
    const double output_stock = world.actors.inventory[inventory_begin + output_good];
    const uint32_t active_slots = std::min<uint32_t>(uint32_t(workers.size()),
        uint32_t(std::max(0.0, std::floor(input_stock / input_count))));
    const double capacity = max_inventory * (1 + slots);
    double chance = 1 / (1 + std::max(0.0, world.actors.hungry_steps[actor]) * .2);
    chance *= std::max(0.0, 1 - output_stock / std::max(1.0, capacity));
    chance = std::clamp(chance, 0.0, 1.0);
    double expected_units = 0, expected_inputs = 0;
    if (active_slots && chance > 0 && units_per_slot > 0) {
        double probability = chance == 1 ? 0 : std::pow(1 - chance, active_slots);
        for (uint32_t successes = 0; successes <= active_slots; ++successes) {
            if (chance == 1 && successes == active_slots) probability = 1;
            const double made = std::trunc(successes * units_per_slot);
            expected_units += probability * made;
            if (made > 0) expected_inputs += probability * successes * input_count;
            if (successes < active_slots && chance < 1)
                probability *= double(active_slots - successes) / (successes + 1)
                            * chance / (1 - chance);
        }
    }
    const Row tile = world.regions.objects[region];
    const double lower = std::clamp(number(world, tile, "ASK_URGENCY_MIN", .7), 0.0, 10.0);
    const double reference = production_detail::recipe_number(world, recipe, "price");
    const double input_reference = production_detail::recipe_number(world, input_recipe, "price");
    double input_price = input_reference;
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        const Row supplier = world.regions.actor_roster[position];
        if (supplier == actor || !world.actors.alive[supplier]
                || world.actors.employers[supplier] != missing
                || world.actor_output_name(supplier) != input_name
                || world.has_actor_role(supplier, TraderRole)) continue;
        const uint32_t begin = world.actors.inventory_offsets[supplier];
        const double stock = world.actors.inventory[begin + input_good];
        if (stock <= 0) continue;
        const AskTerms ask = market_ask_terms(input_reference, stock,
            production_detail::recipe_number(world, input_recipe, "maxinv"),
            world.actors.hungry_steps[supplier], lower,
            number(world, tile, "ASK_URGENCY_MAX", 1.8));
        input_price = std::max(input_price, ask.price);
    }
    const double output_price = reference * lower;
    const double funded_demand = sales.funded(world, banks, region, actor, output, turn, output_price).units;
    const double sales_value = std::min(funded_demand, expected_units) * output_price;
    const double payroll = payroll_total.value();
    const double input_cost = expected_inputs * input_price;
    const double interest = banks.loan_interest_due(world, firm);
    double owner_salary = 0;
    const Row owner = world.attribute(firm, "owner");
    if (owner != missing && !world.source.is_null(owner)) {
        const Row owner_row = world.actor_row(world.resolve(owner));
        const double salary = number(world, firm, "wage");
        if (owner_row != missing && world.actors.alive[owner_row]
                && std::max(0.0, world.actors.cash[actor]) + sales_value - input_cost - payroll
                    > payroll * 2 + salary)
            owner_salary = salary;
    }
    return {true, true, sales_value - input_cost - payroll - interest - owner_salary};
}

MarketOutlook household_credit_outlook(World& world, const BankSettlement& banks,
                                       const CashObligations& obligations,
                                       const Households& households, const Nutrition& nutrition,
                                       const WorkAllocation& work,
                                       Row actor, uint64_t turn, double food_price, const MarketSales* sales) {
    Row object = world.actors.objects.at(actor), region = world.actors.regions[actor];
    if (world.flag(object, "is_corporation")) return {false, false, 0};
    double birth = world.actors.birth_round[actor], elapsed = std::max(0.0, double(turn) - birth);
    double offset = world.actors.founding_age_offset[actor];
    double age = world.flag(object, "is_native_child") ? elapsed :
                 birth < 0 ? std::max(0.0, double(turn) - birth) : (offset > 0 ? offset : 22) + elapsed;
    const bool constable = world.actors.social_classes.at(actor) == ConstableClass;
    if (!world.actors.alive[actor] || age < 14 || world.flag(object, "is_government") ||
        world.flag(object, "is_trader") || world.flag(object, "is_lord") ||
        world.flag(object, "in_workhouse") || world.flag(object, "military_unit_id") || constable)
        return {true, false, 0};
    const Row employer_slot = world.actors.employers[actor];
    const double due = obligations.due_cash(actor, turn);
    double need = households.demand(world, nutrition, actor, 0).ordinary;
    double costs = need * food_price + due;
    double interest = banks.loan_interest_due(world, object);
    if (employer_slot != missing) {
        if (!world.actors.alive[employer_slot] || !world.actor_pay_mode_allows_cash(employer_slot))
            return {true, false, 0};
        double pay = world.actor_wage(employer_slot);
        Row agreement = world.attribute(object, "labor_agreement");
        if (agreement != missing && !world.source.is_null(agreement) && world.flag(agreement, "active") &&
            number(world, agreement, "firm_id", -1) == double(world.actors.ids[employer_slot]))
            pay = number(world, agreement, "pay_rate");
        return {true, true, pay - costs - interest};
    }
    std::string good(world.actor_output_name_for_object(object));
    if (good == "food" || !sales) return {false, false, 0};
    Row tile = world.regions.objects[region];
    Row recipe = world.region_recipe(region, world.commodity_id(good));
    if (recipe == missing) return {true, false, 0};
    Row import_only = world.dictionary_find(recipe, "import_only");
    if (import_only != missing && world.source.nodes[import_only].tag == 't') return {true, false, 0};
    std::string resource = good == "wood" ? "commons_food" : good == "wool" ? "pasture" : good == "cotton" ? "field" : "";
    if (!resource.empty() && access(world, region, actor, resource) <= 0) return {true, false, 0};
    // Water yield for cotton requires its own rights-weighted calculation.
    if (good == "cotton" || good == "sugar" || good == "tobacco") return {false, false, 0};
    double inputs = recipe_number(world, recipe, "numInput"), price = recipe_number(world, recipe, "price");
    Row input = world.dictionary_find(recipe, "input");
    std::string input_name = enum_name(world, input);
    const Row good_id = world.commodity_id(good);
    const Row input_id = world.commodity_id(input_name);
    if (good_id == missing) return {true, false, 0};
    OrderedArithmetic stock;
    if (input_id != missing) {
        for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
            Row person = world.regions.actor_roster[position];
            if (person != actor && world.actors.alive[person])
                stock.add(world.actors.inventory[world.actors.inventory_offsets[person] + input_id], true);
        }
    }
    double own_input = input_id == missing ? 0 : world.actors.inventory[world.actors.inventory_offsets[actor] + input_id];
    if (own_input + stock.value() < inputs) return {true, false, 0};
    double terrain = 1;
    Row terrain_value = keyed_good(world, world.field(tile, "terrain"), good);
    if (terrain_value != missing) terrain = world.source.numeric(terrain_value);
    Row buildings = world.attribute(tile, "buildings");
    if (buildings != missing && !world.source.is_null(buildings)) {
        Row items = world.source.field(world.resolve(buildings), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row building = world.resolve(world.source.child(items, i));
            Row owner = world.attribute(building, "private_owner_id");
            if (owner != missing && !world.source.is_null(owner) && world.source.numeric(owner) != double(world.actors.ids[actor])) continue;
            Row bonuses = world.attribute(building, "production_bonuses");
            Row bonus = keyed_good(world, bonuses, good);
            if (bonus != missing) terrain *= world.source.numeric(bonus);
        }
    }
    if (good == "wool" && (text(world, tile, "farming_regime").empty() || text(world, tile, "farming_regime") == "rotation")) terrain *= 1.35;
    double tenure = std::max(0.0, double(turn) - number(world, object, "last_career_switch"));
    double units = recipe_number(world, recipe, "production") * terrain * (1 + std::min(.20, .02 * tenure));
    double work_hours = work.forecast_main_hours(actor, turn);
    double inventory = world.actors.inventory[world.actors.inventory_offsets[actor] + good_id];
    double probability = work_hours * std::max(0.0, 1 - inventory / std::max(1.0, recipe_number(world, recipe, "maxinv", 1)));
    units = std::nearbyint(units) * probability;
    double materials = inputs * probability;
    Row input_recipe = world.region_recipe(region, world.commodity_id(input_name));
    double input_price = recipe_number(world, input_recipe, "price");
    double demand = sales->funded(world, banks, region, actor, good, turn, price).units;
    return {true, true, std::min(units, demand) * price - materials * input_price - costs - interest};
}
}
