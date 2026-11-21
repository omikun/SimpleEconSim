#include "trader_lifecycle.hpp"
#include <algorithm>
#include <string_view>
#include <stdexcept>

namespace coc {
namespace {
double number(const World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

double numeric(const World& world, Row value) {
    return value == missing || world.source.is_null(value) ? 0 : world.source.numeric(value);
}

void write_number(World& world, Row object, std::string_view name, double value) {
    Row cell = world.attribute(object, name);
    if (cell == missing) world.set_attribute(object, name, world.source.add_number(value));
    else world.source.set_number(cell, value);
}

double committed_goods(const World& world, Row actor) {
    Row exported = world.source.field(world.resolve(world.field(actor, "inventory_export")), "items");
    Row foreign = world.source.field(world.resolve(world.field(actor, "inventory_foreign")), "items");
    Row costs = world.source.field(world.resolve(world.field(actor, "cost_basis")), "items");
    double committed = 0;
    const uint32_t size = std::min({world.source.nodes[exported].count,
                                    world.source.nodes[foreign].count,
                                    world.source.nodes[costs].count});
    Row goods = world.source.field(world.source.root, "goods");
    const uint32_t good_count = std::min(size, world.source.nodes[goods].count);
    for (uint32_t good = 0; good < good_count; ++good) {
        Row object = world.source.child(goods, good);
        const std::string_view name = world.source.string(world.source.field(object, "name"));
        if (name == "none" || name == "transport") continue;
        const double quantity = numeric(world, world.source.child(exported, good))
                              + numeric(world, world.source.child(foreign, good));
        committed += quantity * numeric(world, world.source.child(costs, good));
    }
    Row parked = world.attribute(actor, "parked_foreign");
    if (parked != missing && !world.source.is_null(parked)) {
        Row entries = world.source.field(world.resolve(parked), "items");
        for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
            Row bucket = world.source.child(world.source.child(entries, i), 1);
            Row lots = world.source.field(world.resolve(bucket), "items");
            for (uint32_t j = 0; j < world.source.nodes[lots].count; ++j) {
                Row pair = world.source.child(lots, j);
                Row good = world.resolve(world.source.child(pair, 0));
                const std::string_view name = world.source.string(world.source.field(good, "name"));
                if (name == "none" || name == "transport") continue;
                const uint32_t index = world.source.integer(world.source.field(good, "value"));
                if (index < good_count)
                    committed += numeric(world, world.source.child(pair, 1))
                               * numeric(world, world.source.child(costs, index));
            }
        }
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
    Row recipes = world.attribute(region, "recipes");
    if (recipes == missing || world.source.is_null(recipes)) return 0;
    Row items = world.source.field(world.resolve(recipes), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row entry = world.source.child(items, i);
        if (enum_name(world, world.source.child(entry, 0)) != good) continue;
        Row price = world.dictionary(world.source.child(entry, 1), "price");
        return price == missing || world.source.is_null(price) ? 0 : world.source.numeric(price);
    }
    return 0;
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
    Row employer = world.attribute(worker, "employer");
    if (employer == missing || world.source.is_null(employer)) return;
    employer = world.resolve(employer);
    Row employees = world.attribute(employer, "employees");
    if (employees != missing && !world.source.is_null(employees)) {
        Row items = world.source.field(world.resolve(employees), "items");
        std::vector<Row> retained;
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row reference = world.source.child(items, i);
            if (world.resolve(reference) != worker) retained.push_back(reference);
        }
        world.source.replace_children(items, retained);
    }
    Row agreement = world.attribute(worker, "labor_agreement");
    if (agreement != missing && !world.source.is_null(agreement))
        world.set_attribute(world.resolve(agreement), "active", world.source.add_boolean(false));
    world.set_attribute(worker, "employer", world.source.add_null());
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

    Row schema = world.source.field(world.source.root, "goods");
    for (auto wallet_name : {"inventory_export", "inventory_foreign"}) {
        Row wallet = world.attribute(actor, wallet_name);
        if (wallet == missing || world.source.is_null(wallet)) continue;
        Row cells = world.source.field(world.resolve(wallet), "items");
        for (uint32_t i = 0; i < world.source.nodes[schema].count; ++i) {
            Row entry = world.source.child(schema, i);
            if (world.source.string(world.source.field(entry, "name")) == "none") continue;
            uint32_t index = world.source.integer(world.source.field(entry, "value"));
            if (index >= world.source.nodes[cells].count) continue;
            Row cell = world.source.child(cells, index);
            if (world.source.nodes[cell].tag == 'i') world.source.set_integer(cell, 0);
            else world.source.set_number(cell, 0);
        }
    }
    world.set_attribute(actor, "trade_acquisition_lots", world.new_list({}));
    world.clear_parked_inventory(actor);
    world.set_attribute(actor, "parked_foreign", world.new_dictionary());
    world.actor_table_dirty = true;
}
}

std::vector<Row> process_trader_exits(World& world, Row region, uint64_t turn) {
    std::vector<Row> exited;
    if (turn % 20 != 0) return exited;
    const double cost_of_living = number(world, world.regions.objects[region], "cost_of_living", 11.25);
    for (Row actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
        Row object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || !world.flag(object, "is_trader")) continue;
        std::string context = "read trader metrics";
        try {
        const double revenue = number(world, object, "_trader_revenue");
        const double previous = number(world, object, "_trader_revenue_check");
        write_number(world, object, "_trader_revenue_check", revenue);
        context = "read trader age";
        const double age = double(turn) - world.source.numeric(world.field(object, "birth_round"));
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
    if (!exited.empty()) world.actor_table_dirty = true;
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
            && double(turn) - number(world, object, "birth_round") < 14;
        if (parent_trader && !is_trader && !child && trader_count < max_traders
                && random.uniform() < .5) {
            make_trader(world, region_object, object);
            converted.push_back(actor);
            ++trader_count;
        } else if (!is_trader && !child && arbitrage
                && (world.actors.cash[actor] < 20 || number(world, object, "hungry_steps") > 0)
                && trader_count < max_traders && random.uniform() < .003) {
            make_trader(world, region_object, object);
            converted.push_back(actor);
            ++trader_count;
        }
    }
    return converted;
}
}
