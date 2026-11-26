#pragma once
#include "world.hpp"
#include <string_view>

namespace coc {

inline double graph_attr_number(const World& world, Row object, std::string_view key, double fallback = 0.0) {
    Row value = world.attribute(object, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

inline double graph_region_or_attr_number(const World& world, Row object, std::string_view key, double fallback = 0.0) {
    const Row region = world.region_row(object);
    if (region != missing) {
        if (key == "cost_of_living") return world.region_opening_value(region, RegionOpeningValue::CostOfLiving);
        if (key == "food_price") return world.region_opening_value(region, RegionOpeningValue::FoodPrice);
        if (key == "all_goods_price") return world.region_opening_value(region, RegionOpeningValue::AllGoodsPrice);
    }
    return graph_attr_number(world, object, key, fallback);
}

inline double graph_dict_number(const World& world, Row dictionary, std::string_view key, double fallback = 0.0) {
    if (dictionary == missing) return fallback;
    Row value = world.dictionary_find(dictionary, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

inline std::string_view graph_attr_text(const World& world, Row object, std::string_view key) {
    Row value = world.attribute(object, key);
    return value == missing || world.source.is_null(value) ? std::string_view{} : world.source.string(value);
}

inline std::string_view graph_enum_name(const World& world, Row value) {
    if (value == missing || world.source.is_null(value)) return {};
    value = world.resolve(value);
    if (world.source.nodes[value].tag == 's') return world.source.string(value);
    if (world.source.nodes[value].tag != 'o') return {};
    if (Row name = world.source.find(value, "name"); name != missing)
        return world.source.string(name);
    if (Row name = world.attribute(value, "name"); name != missing && !world.source.is_null(name))
        return world.source.string(name);
    return {};
}

} // namespace coc
