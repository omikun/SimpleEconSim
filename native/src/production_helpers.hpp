#pragma once
#include "world.hpp"
#include <algorithm>

namespace coc::production_detail {
inline std::string_view enum_name(World& world, Row value) {
    if (value == missing || world.source.is_null(value)) return {};
    value = world.resolve(value);
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    return name == missing ? std::string_view{} : world.source.string(name);
}
inline Row enum_id(World& world, std::string_view name) {
    return world.commodity_id(name);
}
inline Row recipe_for(World& world, Row region, std::string_view output) {
    return world.region_recipe(region, world.commodity_id(output));
}
inline double tech_multiplier(const World& world, Row region, std::string_view output) {
    Row tmap = world.attribute(world.regions.objects[region], "tech_multipliers");
    if (tmap == missing || world.source.is_null(tmap)) return 1.0;
    Row val = world.dictionary_find(world.resolve(tmap), output);
    if (val == missing || world.source.is_null(val)) return 1.0;
    return std::max(0.1, world.source.numeric(val));
}
inline double terrain_factor(World& world, Row region, std::string_view output) {
    Row terrain = world.resolve(world.field(world.regions.objects[region], "terrain"));
    Row entries = world.source.field(terrain, "items");
    double base = 1.0;
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i);
        if (enum_name(world, world.source.child(pair, 0)) == output) {
            base = world.source.numeric(world.source.child(pair, 1));
            break;
        }
    }
    return base * tech_multiplier(world, region, output);
}
inline double recipe_number(World& world, Row recipe, std::string_view key, double fallback = 0) {
    Row value = world.dictionary_find(recipe, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
inline bool recipe_flag(World& world, Row recipe, std::string_view key) {
    Row value = world.dictionary_find(recipe, key);
    return value != missing && world.source.nodes[value].tag == 't';
}
inline bool is_nonworking_native_child(World& world, Row actor, uint64_t turn) {
    const Row slot = world.actor_row(actor);
    if (slot == missing || !world.has_actor_role(slot, NativeChildRole)) return false;
    return double(turn) - world.actors.birth_round[slot] < 14.0;
}
inline double tenure_factor(World& world, Row actor, std::string_view output, uint64_t turn) {
    const Row actor_slot = world.actor_row(actor);
    if (actor_slot == missing || world.actor_output_name(actor_slot) != output) return 1;
    Row switched = world.attribute(actor, "last_career_switch");
    double last = switched == missing || world.source.is_null(switched)
        ? 0 : world.source.numeric(switched);
    return 1 + std::min(.20, .02 * std::max(0.0, double(turn) - last));
}
}
