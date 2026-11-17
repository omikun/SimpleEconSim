#include "market_outlook.hpp"
#include "ordered_arithmetic.hpp"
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
Row keyed_integer(const World& world, Row dictionary, uint64_t key) {
    if (dictionary == missing || world.source.is_null(dictionary)) return missing;
    Row items = world.source.field(world.resolve(dictionary), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row pair = world.source.child(items, i), candidate = world.source.child(pair, 0);
        if (world.source.numeric(candidate) == double(key)) return world.source.child(pair, 1);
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
MarketOutlook household_credit_outlook(World& world, const BankSettlement& banks,
                                       const Households& households, const Nutrition& nutrition,
                                       Row actor, uint64_t turn, double food_price, const MarketSales* sales) {
    Row object = world.actors.objects.at(actor), region = world.actors.regions[actor];
    if (world.flag(object, "is_corporation")) return {false, false, 0};
    double birth = number(world, object, "birth_round"), elapsed = std::max(0.0, double(turn) - birth);
    double offset = number(world, object, "founding_age_offset");
    double age = world.flag(object, "is_native_child") ? elapsed :
                 birth < 0 ? std::max(0.0, double(turn) - birth) : (offset > 0 ? offset : 22) + elapsed;
    Row social = world.attribute(object, "social_class");
    bool constable = false;
    if (social != missing && !world.source.is_null(social)) {
        if (world.source.nodes[social].tag == 's') constable = world.source.string(social) == "constable";
        else if (world.source.nodes[social].tag == 'o') {
            Row name = world.source.find(social, "name");
            constable = name != missing && world.source.string(name) == "constable";
        }
    }
    if (!world.actors.alive[actor] || age < 14 || world.flag(object, "is_government") ||
        world.flag(object, "is_trader") || world.flag(object, "is_lord") ||
        world.flag(object, "in_workhouse") || world.flag(object, "military_unit_id") || constable)
        return {true, false, 0};
    Row employer = world.field(object, "employer");
    double due = 0;
    Row claims = world.attribute(world.regions.objects[region], "cash_obligations");
    if (claims != missing && !world.source.is_null(claims)) {
        Row items = world.source.field(world.resolve(claims), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row claim = world.resolve(world.source.child(items, i));
            if (number(world, claim, "debtor_id", -1) != double(world.actors.ids[actor]) ||
                text(world, claim, "status") != "active" || number(world, claim, "due_turn") > double(turn)) continue;
            auto origin = text(world, claim, "origin");
            if (origin == "rent" || origin == "advance") continue; // Both gates are off in this profile.
            double balance = number(world, claim, "balance");
            due += balance * (number(world, claim, "last_accrued_turn") < double(turn)
                              ? 1.0 + number(world, claim, "interest_rate") : 1.0);
        }
    }
    double need = households.demand(world, nutrition, actor, 0).ordinary;
    double costs = need * food_price + due;
    double interest = banks.loan_interest_due(world, object);
    if (!world.source.is_null(employer)) {
        employer = world.resolve(employer);
        Row pay_mode = world.attribute(employer, "pay_mode");
        if (!world.flag(employer, "alive") || (pay_mode != missing &&
            (world.source.is_null(pay_mode) || world.source.string(pay_mode) != "cash")))
            return {true, false, 0};
        double pay = number(world, employer, "wage");
        Row agreement = world.attribute(object, "labor_agreement");
        if (agreement != missing && !world.source.is_null(agreement) && world.flag(agreement, "active") &&
            number(world, agreement, "firm_id", -1) == world.source.numeric(world.field(employer, "id")))
            pay = number(world, agreement, "pay_rate");
        return {true, true, pay - costs - interest};
    }
    std::string good = enum_name(world, world.field(object, "output"));
    if (good == "food" || !sales) return {false, false, 0};
    Row tile = world.regions.objects[region], recipes = world.field(tile, "recipes");
    Row recipe = keyed_good(world, recipes, good);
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
    uint32_t good_id = UINT32_MAX, input_id = UINT32_MAX;
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row item = world.source.child(goods, i);
        auto name = world.source.string(world.source.field(item, "name"));
        if (name == good) good_id = world.source.integer(world.source.field(item, "value"));
        if (name == input_name) input_id = world.source.integer(world.source.field(item, "value"));
    }
    if (good_id == UINT32_MAX) return {true, false, 0};
    OrderedArithmetic stock;
    if (input_id != UINT32_MAX) {
        for (Row person = world.regions.actor_offsets[region]; person < world.regions.actor_offsets[region + 1]; ++person)
            if (person != actor && world.actors.alive[person])
                stock.add(world.actors.inventory[world.actors.inventory_offsets[person] + input_id], true);
    }
    double own_input = input_id == UINT32_MAX ? 0 : world.actors.inventory[world.actors.inventory_offsets[actor] + input_id];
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
    // Match main_work(..., default=1): use a current saved allocation when one
    // exists, and otherwise assume the producer can devote a full shift.
    double work = 1;
    Row allocation = world.attribute(tile, "work_allocations");
    if (allocation != missing && !world.source.is_null(allocation)) {
        Row clock = world.dictionary_find(allocation, "turn");
        if (clock != missing && world.source.numeric(clock) == double(turn)) {
            Row people = world.dictionary_find(allocation, "people");
            Row person = keyed_integer(world, people, world.actors.ids[actor]);
            Row activities = world.dictionary_find(person, "activities");
            Row main = world.dictionary_find(activities, "main");
            work = main == missing || world.source.is_null(main) ? 0 : world.source.numeric(main);
        }
    }
    double inventory = world.actors.inventory[world.actors.inventory_offsets[actor] + good_id];
    double probability = work * std::max(0.0, 1 - inventory / std::max(1.0, recipe_number(world, recipe, "maxinv", 1)));
    units = std::nearbyint(units) * probability;
    double materials = inputs * probability;
    Row input_recipe = keyed_good(world, recipes, input_name);
    double input_price = recipe_number(world, input_recipe, "price");
    double demand = sales->funded(world, banks, region, actor, good, turn, price).units;
    return {true, true, std::min(units, demand) * price - materials * input_price - costs - interest};
}
}
