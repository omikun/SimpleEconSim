#pragma once
#include "world.hpp"
#include <algorithm>

namespace coc::production_detail {
inline std::string_view enum_name(World& world, Row value) {
    value = world.resolve(value);
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    return name == missing ? std::string_view{} : world.source.string(name);
}
inline Row enum_id(World& world, std::string_view name) {
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row entry = world.source.child(goods, i);
        if (world.source.string(world.source.field(entry, "name")) == name)
            return world.source.integer(world.source.field(entry, "value"));
    }
    return missing;
}
inline Row recipe_for(World& world, Row region, std::string_view output) {
    Row recipes = world.resolve(world.field(world.regions.objects[region], "recipes"));
    Row entries = world.source.field(recipes, "items");
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i);
        if (enum_name(world, world.source.child(pair, 0)) == output)
            return world.source.child(pair, 1);
    }
    return missing;
}
inline double terrain_factor(World& world, Row region, std::string_view output) {
    Row terrain = world.resolve(world.field(world.regions.objects[region], "terrain"));
    Row entries = world.source.field(terrain, "items");
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i);
        if (enum_name(world, world.source.child(pair, 0)) == output)
            return world.source.numeric(world.source.child(pair, 1));
    }
    return 1;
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
    if (!world.flag(actor, "is_native_child")) return false;
    const Row born = world.field(actor, "birth_round");
    return born != missing && double(turn) - world.source.numeric(born) < 14.0;
}
inline double tenure_factor(World& world, Row actor, std::string_view output, uint64_t turn) {
    if (enum_name(world, world.field(actor, "output")) != output) return 1;
    Row switched = world.attribute(actor, "last_career_switch");
    double last = switched == missing || world.source.is_null(switched)
        ? 0 : world.source.numeric(switched);
    return 1 + std::min(.20, .02 * std::max(0.0, double(turn) - last));
}
}
