#include "opening.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace coc {
namespace {
double decimal_round(double value) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.3f", value);
    return std::strtod(text, nullptr);
}
void number(World& world, Row object, std::string_view key, double value) {
    Row cell = world.source.add_number(value);
    world.set_attribute(object, key, cell);
}
void integer(World& world, Row object, std::string_view key, int64_t value) {
    Row cell = world.source.add_number(0);
    world.source.set_integer(cell, value);
    world.set_attribute(object, key, cell);
}
void put(World& world, Row dictionary, std::string_view key, double value) {
    world.dictionary_put(dictionary, key, world.source.add_number(value));
}
void text(World& world, Row dictionary, std::string_view key, std::string_view value) {
    world.dictionary_put(dictionary, key, world.source.add_text(value));
}
}
Opening::Opening(World& world) {
    auto& source = world.source;
    for (Row region : world.regions.objects) {
        Prices row{};
        row.multiplier = source.numeric(world.field(region, "col_multiplier"));
        Row region_row = world.region_row(region);
        auto price = [&](std::string_view name) {
            Row recipe = world.region_recipe(region_row, world.commodity_id(name));
            if (recipe == missing) throw std::runtime_error("Missing core basket price");
            return source.numeric(world.dictionary(recipe, "price"));
        };
        row.food = price("food");
        row.wood = price("wood");
        row.furniture = price("furniture");
        prices.push_back(row);
        costs.push_back(0);
    }
    for (Row row = 0; row < world.actors.ids.size(); ++row) {
        Row object = world.actors.objects[row];
        if (world.flag(object, "is_native_child")) {
            child_rows.push_back(row);
            dependent_needs.emplace_back(row, 0);
        }
    }
}
void Opening::append_actor(const World& world, Row actor) {
    Row object = world.actors.objects.at(actor);
    if (!world.flag(object, "is_native_child")) return;
    child_rows.push_back(actor);
    dependent_needs.emplace_back(actor, 0);
}
void Opening::advance(World& world, uint64_t current_turn) {
    turn = current_turn;
    double phase = (turn % 80) / 80.0;
    anomaly = 0.5 * std::sin(2.0 * std::acos(-1.0) * phase);
    warm = anomaly > 0.15;
    cold = anomaly < -0.15;
    climate_cost = warm ? 0.95 : cold ? 1.15 : 1.0;
    yield = warm ? std::max(1.0, 1.0 + anomaly * 0.5)
          : cold ? std::max(0.65, 1.0 + anomaly * 0.70) : 1.0;
    for (Row row = 0; row < prices.size(); ++row) {
        auto& price = prices[row];
        auto current = [&](std::string_view name) {
            Row recipe = world.region_recipe(row, world.commodity_id(name));
            if (recipe == missing) throw std::runtime_error("Missing core basket price");
            return world.source.numeric(world.dictionary(recipe, "price"));
        };
        price.food = current("food");
        price.wood = current("wood");
        price.furniture = current("furniture");
        costs[row] = std::max(0.1, (4 * price.food + price.wood + 0.25 * price.furniture) * price.multiplier * climate_cost);
    }
    if (turn > 0) for (size_t i = 0; i < child_rows.size(); ++i) {
        if (!world.actors.alive[child_rows[i]]) continue;
        double age = turn - world.actors.birth_round[child_rows[i]];
        dependent_needs[i].second = age < 5 ? 1000 : age < 14 ? 1500 : 2000;
        world.actors.calorie_need_kcal[child_rows[i]] = dependent_needs[i].second;
        world.set_attribute(world.actors.objects[child_rows[i]], "calorie_need_kcal",
                            world.source.add_number(dependent_needs[i].second));
    }
}
void Opening::begin_turn(World& world, const std::vector<uint8_t>* active_regions) const {
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        if (!world.actors.alive[actor]) continue;
        const Row region = world.actors.regions[actor];
        if (active_regions && !active_regions->at(region)) continue;
        Row object = world.actors.objects[actor];
        integer(world, object, "food_foraged", 0);
        integer(world, object, "food_purchased", 0);
        number(world, object, "temporary_work_share", 0);
    }
}

void Opening::publish_prices(World& world, Row row) const {
    const auto& price = prices[row];
    world.set_region_opening_value(row, RegionOpeningValue::CostOfLiving, costs[row]);
    world.set_region_opening_value(row, RegionOpeningValue::FoodPrice, price.food);
    world.set_region_opening_value(row, RegionOpeningValue::AllGoodsPrice,
                                   price.food + price.wood + price.furniture);
}

void Opening::save(World& world, const std::vector<uint8_t>* active_regions) const {
    for (Row row = 0; row < world.regions.objects.size(); ++row) {
        Row object = world.regions.objects[row];
        integer(world, object, "_last_turn", turn);
        integer(world, object, "births_this_turn", 0);
        integer(world, object, "deaths_this_turn", 0);
        world.set_attribute(object, "deaths_by_cause_this_turn", world.new_dictionary());
        if (active_regions && !active_regions->at(row)) continue;
        publish_prices(world, row);
        Row climate = world.new_dictionary();
        world.set_attribute(object, "secular_climate", climate);
        Row time = world.source.add_number(0);
        world.source.set_integer(time, turn);
        world.dictionary_put(climate, "turn", time);
        put(world, climate, "anomaly", decimal_round(anomaly));
        text(world, climate, "epoch", warm ? "warm_optimum" : cold ? "ice_age" : "temperate");
        text(world, climate, "epoch_name", warm ? "Warm Optimum" : cold ? "Little Ice Age" : "Temperate");
        text(world, climate, "epoch_icon", warm ? "☀️" : cold ? "❄️" : "⛅");
        text(world, climate, "epoch_code", warm ? "warm" : cold ? "cold" : "temperate");
        put(world, climate, "yield_multiplier", decimal_round(yield));
        put(world, climate, "col_modifier", climate_cost);
        text(world, climate, "description", warm ? "Prolonged mild temperatures and longer growing seasons boost agricultural yields."
             : cold ? "Colder seasons and torrential rains cause crop blights, rotting harvests, and famine vulnerability."
             : "Balanced climatic conditions with standard seasonal variability.");
    }
    world.flush_region_opening_values_to_graph();
    world.flush_region_food_economy_version_to_graph();
    for (size_t i = 0; i < child_rows.size(); ++i) {
        if (!world.actors.alive[child_rows[i]]) continue;
        if (active_regions && !active_regions->at(world.actors.regions[child_rows[i]])) continue;
        Row object = world.actors.objects[child_rows[i]];
        number(world, object, "calorie_need_kcal", dependent_needs[i].second);
    }
}
}
