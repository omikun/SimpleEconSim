#include "farm_rules.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
namespace {
double number(const World& world, Row object, std::string_view name, double fallback) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

std::string_view enum_name(const World& world, Row value) {
    if (value == missing || world.source.is_null(value)) return {};
    if (world.source.nodes[value].tag == 's') return world.source.string(value);
    Row name = world.attribute(world.resolve(value), "name");
    return name == missing ? std::string_view{} : world.source.string(name);
}

double food_bonus(const World& world, Row building) {
    Row bonuses = world.attribute(building, "production_bonuses");
    if (bonuses == missing || world.source.is_null(bonuses)) return 1;
    Row items = world.source.field(world.resolve(bonuses), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row entry = world.source.child(items, i);
        if (enum_name(world, world.source.child(entry, 0)) == "food")
            return std::max(1.0, world.source.numeric(world.source.child(entry, 1)));
    }
    return 1;
}

bool applies_to(const World& world, Row building, Row producer) {
    Row owner = world.attribute(building, "private_owner_id");
    if (owner == missing || world.source.is_null(owner)) return true;
    return producer != missing && world.source.integer(owner) == world.actors.ids[producer];
}

double secular_yield(uint64_t turn) {
    const double anomaly = .5 * std::sin(2 * std::acos(-1.0) * ((turn % 80) / 80.0));
    double value = anomaly > .15 ? std::max(1.0, 1 + anomaly * .5)
                 : anomaly < -.15 ? std::max(.65, 1 + anomaly * .70) : 1.0;
    return std::nearbyint(value * 1000.0) / 1000.0;
}
}

uint32_t crop_phase(const World& world, Row region, uint64_t turn) {
    Row offset = world.attribute(world.regions.objects[region], "seasonal_phase_offset");
    uint64_t shift = offset == missing || world.source.is_null(offset)
        ? 0 : world.source.integer(offset);
    return uint32_t((turn + shift) % 10);
}

double crop_work_productivity(const World& world, Row region, Row producer, uint32_t phase) {
    Row list = world.attribute(world.regions.objects[region], "buildings");
    if (list == missing || world.source.is_null(list)) return 1;
    Row items = world.source.field(world.resolve(list), "items");
    double factor = 1;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row building = world.resolve(world.source.child(items, i));
        std::string_view name = enum_name(world, world.attribute(building, "name"));
        if (name.size() > 10 && name.substr(name.size() - 10) == "_prototype")
            name = name.substr(0, name.size() - 10);
        const bool applies = name == "seed_drills" ? phase < 6
                           : name == "mechanized_harvesting" ? phase < 8 : false;
        if (applies && applies_to(world, building, producer)) factor *= food_bonus(world, building);
    }
    return factor;
}

double crop_yield_factor(const World& world, const Water& water, Row region, Row producer,
                         std::string_view plot, uint64_t turn) {
    Row tile = world.regions.objects[region];
    double terrain = 1;
    Row terrain_map = world.source.field(world.resolve(world.field(tile, "terrain")), "items");
    for (uint32_t i = 0; i < world.source.nodes[terrain_map].count; ++i) {
        Row pair = world.source.child(terrain_map, i);
        if (enum_name(world, world.source.child(pair, 0)) == "food")
            terrain = world.source.numeric(world.source.child(pair, 1));
    }
    double soil = std::max(0.0, number(world, tile, "soil_fertility", 1));
    double irrigation = std::clamp(water.allocation(region, plot), .25, 1.25);
    double shock = number(world, tile, "scenario_food_yield_modifier", 1);
    Row expires = world.attribute(tile, "scenario_food_yield_modifier_until");
    if (expires != missing && !world.source.is_null(expires) && turn > world.source.integer(expires)) shock = 1;
    double technology = 1;
    Row buildings = world.attribute(tile, "buildings");
    if (buildings != missing && !world.source.is_null(buildings)) {
        Row items = world.source.field(world.resolve(buildings), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row building = world.resolve(world.source.child(items, i));
            std::string_view name = enum_name(world, world.attribute(building, "name"));
            if (name.size() > 10 && name.substr(name.size() - 10) == "_prototype")
                name = name.substr(0, name.size() - 10);
            if (name == "seed_drills" || name == "mechanized_harvesting") continue;
            if (applies_to(world, building, producer)) technology *= food_bonus(world, building);
        }
    }
    const double pollution = std::max(.4, 1 - std::max(0.0, number(world, tile, "pollution_water", 0) - 10) * .01);
    double chemical = 1;
    Row inputs = world.attribute(tile, "crop_inputs");
    if (inputs != missing && !world.source.is_null(inputs)) {
        Row input_turn = world.dictionary_find(inputs, "turn");
        if (input_turn != missing && world.source.integer(input_turn) == turn) {
            Row value = world.dictionary_find(inputs, "factor");
            if (value != missing) chemical = world.source.numeric(value);
        }
    }
    return terrain * soil * irrigation * technology * shock * secular_yield(turn) * pollution * chemical;
}
}
