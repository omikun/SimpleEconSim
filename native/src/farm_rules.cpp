#include "farm_rules.hpp"
#include "graph_helpers.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
namespace {
std::string_view enum_name(const World& world, Row value) {
    return graph_enum_name(world, value);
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
    return uint32_t((turn + world.regions.seasonal_phase_offset[region]) % 10);
}

double farm_scale_efficiency(double area) {
    if (area <= 1.0) return 1.0;
    return 1.0 + std::min(1.0, 0.35 * std::log1p(area - 1.0));
}

double crop_work_productivity(const World& world, Row region, Row producer, uint32_t phase, double area) {
    const double scale = farm_scale_efficiency(area);
    Row list = world.attribute(world.regions.objects[region], "buildings");
    if (list == missing || world.source.is_null(list)) return scale;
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
    return factor * scale;
}

double crop_yield_factor(const World& world, const Water& water, Row region, Row producer,
                         std::string_view plot, uint64_t turn) {
    Row tile = world.regions.objects[region];
    double terrain = world.regions.food_terrain[region];
    double soil = std::max(0.0, world.regions.soil_fertility[region]);
    double irrigation = std::clamp(water.allocation(region, plot), .25, 1.25);
    double shock = world.regions.scenario_food_yield_modifier[region];
    if (world.regions.scenario_food_yield_modifier_until_present[region]
            && turn > world.regions.scenario_food_yield_modifier_until[region]) shock = 1;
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
    Row tmap = world.attribute(tile, "tech_multipliers");
    if (tmap != missing && !world.source.is_null(tmap)) {
        Row fval = world.dictionary_find(world.resolve(tmap), "food");
        if (fval != missing && !world.source.is_null(fval))
            technology *= std::max(0.1, world.source.numeric(fval));
    }
    const double pollution = std::max(.4, 1 - std::max(0.0, world.regions.pollution_water[region] - 10) * .01);
    double chemical = world.regions.crop_input_turn[region] == turn
        ? world.regions.crop_input_factor[region] : 1;
    return terrain * soil * irrigation * technology * shock * secular_yield(turn) * pollution * chemical;
}
}
