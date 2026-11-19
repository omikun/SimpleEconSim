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
}
