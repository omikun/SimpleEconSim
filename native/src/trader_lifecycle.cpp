#include "trader_lifecycle.hpp"
#include <algorithm>
#include <string_view>
#include <stdexcept>

namespace coc {
namespace {
double number(const World& world, Row object, std::string_view name, double fallback = 0) {
    const Row region = world.region_row(object);
    if (region != missing) {
        if (name == "cost_of_living") return world.region_opening_value(region, RegionOpeningValue::CostOfLiving);
        if (name == "food_price") return world.region_opening_value(region, RegionOpeningValue::FoodPrice);
        if (name == "all_goods_price") return world.region_opening_value(region, RegionOpeningValue::AllGoodsPrice);
    }
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

void write_number(World& world, Row object, std::string_view name, double value) {
    Row cell = world.attribute(object, name);
    if (cell == missing) world.set_attribute(object, name, world.source.add_number(value));
    else world.source.set_number(cell, value);
}

double committed_goods(const World& world, Row actor) {
    Row actor_row = world.actor_row(actor);
    if (actor_row == missing) return 0;
    Row begin = world.actors.inventory_offsets[actor_row];
    Row size = world.actors.inventory_offsets[actor_row + 1] - begin;
    double committed = 0;
    Row goods = world.source.field(world.source.root, "goods");
    const uint32_t good_count = std::min(size, world.source.nodes[goods].count);
    for (uint32_t good = 0; good < good_count; ++good) {
        Row object = world.source.child(goods, good);
        const std::string_view name = world.source.string(world.source.field(object, "name"));
        if (name == "none" || name == "transport") continue;
        const Row cell = begin + good;
        const double quantity = world.actors.inventory_export[cell] + world.actors.inventory_foreign[cell];
        committed += quantity * world.actors.cost_basis[cell];
    }
    for (const auto& parked : world.actors.parked_cargo[actor_row])
        for (uint32_t good = 0; good < good_count && good < parked.goods.size(); ++good) {
            Row object = world.source.child(goods, good);
            const std::string_view name = world.source.string(world.source.field(object, "name"));
            if (name != "none" && name != "transport")
                committed += parked.goods[good] * world.actors.cost_basis[begin + good];
        }
    return committed;
}

std::string_view enum_name(const World& world, Row value) {
    value = world.resolve(value);
    if (world.source.nodes[value].tag == 's') return world.source.string(value);
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    return name == missing ? std::string_view{} : world.source.string(name);
}

double recipe_price(const World& world, Row region, std::string_view good) {
    Row row = world.region_row(region), recipe = world.region_recipe(row, world.commodity_id(good));
    Row price = recipe == missing ? missing : world.dictionary(recipe, "price");
    return price == missing || world.source.is_null(price) ? 0 : world.source.numeric(price);
}

bool has_arbitrage_neighbor(const World& world, Row region) {
    std::vector<Row> destinations;
    Row neighbors = world.attribute(region, "neighbors");
    if (neighbors != missing && !world.source.is_null(neighbors)) {
        Row values = world.source.field(world.resolve(neighbors), "items");
        for (uint32_t i = 0; i < world.source.nodes[values].count; ++i)
            destinations.push_back(world.resolve(world.source.child(world.source.child(values, i), 1)));
    }
    if (destinations.empty()) {
        Row destination = world.attribute(region, "destination_region");
        if (destination != missing && !world.source.is_null(destination))
            destinations.push_back(world.resolve(destination));
    }
    for (Row other : destinations) {
        for (auto good : {"wood", "furniture"}) {
            if (recipe_price(world, region, good) < recipe_price(world, other, good) * .95)
                return true;
        }
    }
    return false;
}

void remove_from_employer(World& world, Row worker) {
    const Row worker_slot = world.actor_row(worker);
    const Row employer_slot = worker_slot == missing ? missing : world.actors.employers[worker_slot];
    if (employer_slot == missing) return;
    Row agreement = world.attribute(worker, "labor_agreement");
    if (agreement != missing && !world.source.is_null(agreement))
        world.set_attribute(world.resolve(agreement), "active", world.source.add_boolean(false));
    world.set_attribute(worker, "employer", world.source.add_null());
}

bool permit_voluntary_departure(World& world, Row actor, Row region) {
    const Row employer = world.actors.employers[actor];
    std::string_view profession = employer == missing
        ? world.actor_output_name(actor) : world.actor_output_name(employer);
    if ((profession.empty() || profession == "none") && employer == missing
            && world.actors.outputs[actor] == missing && world.actors.has_primary_livelihood[actor]) {
        Row livelihood = world.attribute(world.actors.objects[actor], "primary_livelihood");
        if (livelihood != missing && !world.source.is_null(livelihood)) {
            livelihood = world.resolve(livelihood);
            Row name = world.source.nodes[livelihood].tag == 's'
                ? livelihood : world.source.field(livelihood, "name");
            if (name != missing && !world.source.is_null(name)) profession = world.source.string(name);
        }
    }
    if (profession.empty() || profession == "none" || profession == "gov") return true;

    Row state = world.attribute(world.regions.objects[region], "career_transition_state");
    // Python's opening phase creates a career ledger every turn even when the
    // career-mobility gate is off. An absent ledger therefore cannot grant a
    // voluntary departure in native execution.
    if (state == missing || world.source.is_null(state)) return false;
    state = world.resolve(state);
    if (!world.flag(state, "prepared")) return false;
    Row budgets = world.dictionary(state, "budgets");
    Row budget = budgets == missing ? missing : world.dictionary_find(budgets, profession);
    if (budget == missing || world.source.is_null(budget)) return false;
    const double used = number(world, budget, "used");
    const double quota = number(world, budget, "quota");
    if (used >= quota) return false;

    Row committed = world.dictionary(state, "committed");
    Row ids = committed == missing || world.source.is_null(committed)
        ? missing : world.source.field(world.resolve(committed), "items");
    const uint64_t actor_id = world.actors.ids[actor];
    if (ids != missing) for (uint32_t i = 0; i < world.source.nodes[ids].count; ++i)
        if (world.source.integer(world.source.child(ids, i)) == actor_id) return false;

    Row used_cell = world.dictionary_find(budget, "used");
    if (used_cell == missing) world.dictionary_put(budget, "used", world.source.add_number(used + 1));
    else world.source.set_number(used_cell, used + 1);
    std::vector<Row> rows;
    if (ids != missing) for (uint32_t i = 0; i < world.source.nodes[ids].count; ++i)
        rows.push_back(world.source.child(ids, i));
    rows.push_back(world.source.add_integer(int64_t(actor_id)));
    world.set_attribute(state, "committed", world.new_list(rows));
    return true;
}

void make_trader(World& world, Row region, Row actor) {
    Row best_good = missing;
    double best_gap = -1;
    Row goods = world.attribute(region, "goods");
    Row destination = world.attribute(region, "destination_region");
    if (goods != missing && destination != missing && !world.source.is_null(destination)) {
        destination = world.resolve(destination);
        Row items = world.source.field(world.resolve(goods), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row good = world.source.child(items, i);
            const auto name = enum_name(world, good);
            if (name == "none" || name == "gov" || name == "transport") continue;
            double gap = recipe_price(world, destination, name) - recipe_price(world, region, name);
            if (gap > best_gap) { best_gap = gap; best_good = good; }
        }
    }
    if (best_good == missing && goods != missing) {
        Row items = world.source.field(world.resolve(goods), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row good = world.source.child(items, i);
            if (enum_name(world, good) == "food") { best_good = good; break; }
        }
    }
    remove_from_employer(world, actor);
    world.set_attribute(actor, "is_trader", world.source.add_boolean(true));
    Row name = world.attribute(region, "name");
    world.set_attribute(actor, "home_region", name == missing || world.source.is_null(name)
        ? world.source.add_null() : world.source.add_text(world.source.string(name)));
    world.set_attribute(actor, "destination_region", destination == missing
        ? world.source.add_null() : world.attribute(region, "destination_region"));
    if (best_good != missing) world.set_attribute(actor, "trade_good", best_good);

    Row actor_slot = world.actor_row(actor);
    Row schema = world.source.field(world.source.root, "goods");
    for (auto wallet_name : {"inventory_export", "inventory_foreign"}) {
        for (uint32_t i = 0; i < world.source.nodes[schema].count; ++i) {
            Row entry = world.source.child(schema, i);
            if (world.source.string(world.source.field(entry, "name")) == "none") continue;
            uint32_t index = world.source.integer(world.source.field(entry, "value"));
            if (index >= world.actors.inventory_offsets[actor_slot + 1] - world.actors.inventory_offsets[actor_slot]) continue;
            if (wallet_name == std::string_view("inventory_export")) {
                world.actors.inventory_export[world.actors.inventory_offsets[actor_slot] + index] = 0;
                world.mark_actor_trade_inventory_dirty(actor_slot, index, true);
            } else {
                world.actors.inventory_foreign[world.actors.inventory_offsets[actor_slot] + index] = 0;
                world.mark_actor_trade_inventory_dirty(actor_slot, index, false);
            }
        }
    }
    world.set_attribute(actor, "trade_acquisition_lots", world.new_list({}));
    world.clear_parked_inventory(actor);
    world.set_attribute(actor, "parked_foreign", world.new_dictionary());
}
}

std::vector<Row> process_trader_exits(World& world, Row region, uint64_t turn) {
    std::vector<Row> exited;
    if (turn % 20 != 0) return exited;
    const double cost_of_living = number(world, world.regions.objects[region], "cost_of_living", 11.25);
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        Row object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || !world.flag(object, "is_trader")) continue;
        std::string context = "read trader metrics";
        try {
        const double revenue = number(world, object, "_trader_revenue");
        const double previous = number(world, object, "_trader_revenue_check");
        write_number(world, object, "_trader_revenue_check", revenue);
        context = "read trader age";
        const double age = double(turn) - world.actors.birth_round[actor];
        if (age < 40) continue;
        context = "value committed inventory";
        const double benchmark = cost_of_living + .02 * committed_goods(world, object);
        if (revenue - previous >= benchmark) continue;
        context = "write exit state";
        world.set_attribute(object, "is_trader", world.source.add_boolean(false));
        world.set_attribute(object, "trade_good", world.source.add_null());
        world.set_attribute(object, "employer", world.source.add_null());
        exited.push_back(actor);
        } catch (const std::exception& error) {
            throw std::runtime_error("turn " + std::to_string(turn) + " actor "
                + std::to_string(world.actors.ids[actor]) + " " + context + ": " + error.what());
        }
    }
    return exited;
}

std::vector<Row> process_trader_conversions(World& world, const std::vector<Row>& actor_order,
                                            Row region, uint64_t turn, size_t living_count,
                                            RandomCache& random) {
    std::vector<Row> converted;
    if (turn == 0) return converted;
    Row region_object = world.regions.objects[region];
    Row neighbors = world.attribute(region_object, "neighbors");
    Row destination = world.attribute(region_object, "destination_region");
    if ((neighbors == missing || world.source.is_null(neighbors)
            || world.source.nodes[world.source.field(world.resolve(neighbors), "items")].count == 0)
            && (destination == missing || world.source.is_null(destination))) return converted;

    const size_t max_traders = size_t(double(living_count) * .2);
    size_t trader_count = 0;
    const auto begin = world.regions.actor_offsets[region];
    const auto end = world.regions.actor_offsets[region + 1];
    for (Row index = begin; index < end; ++index) {
        Row actor = actor_order[index];
        if (world.actors.alive[actor] && world.flag(world.actors.objects[actor], "is_trader")) ++trader_count;
    }
    const bool arbitrage = has_arbitrage_neighbor(world, region_object);
    for (Row index = begin; index < end; ++index) {
        Row actor = actor_order[index];
        Row object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "is_corporation")) continue;
        const bool is_trader = world.flag(object, "is_trader");
        Row parent = world.attribute(object, "parent");
        const bool parent_trader = parent != missing && !world.source.is_null(parent)
            && world.flag(world.resolve(parent), "is_trader");
        const bool child = world.flag(object, "is_native_child")
            && double(turn) - world.actors.birth_round[actor] < 14;
        if (parent_trader && !is_trader && !child && trader_count < max_traders
                && random.uniform() < .5) {
            if (permit_voluntary_departure(world, actor, region)) {
                make_trader(world, region_object, object);
                converted.push_back(actor);
                ++trader_count;
            }
        } else if (!is_trader && !child && arbitrage
                && (world.actors.cash[actor] < 20 || world.actors.hungry_steps[actor] > 0)
                && trader_count < max_traders && random.uniform() < .003) {
            if (permit_voluntary_departure(world, actor, region)) {
                make_trader(world, region_object, object);
                converted.push_back(actor);
                ++trader_count;
            }
        }
    }
    return converted;
}
}
