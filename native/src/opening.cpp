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
        Row entries = source.field(world.resolve(world.field(region, "recipes")), "items");
        unsigned found = 0;
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            Row pair = source.child(entries, i);
            auto name = source.string(source.field(source.child(pair, 0), "name"));
            if (name == "food" || name == "wood" || name == "furniture") {
                double price = source.numeric(world.dictionary(source.child(pair, 1), "price"));
                if (name == "food") row.food = price;
                else if (name == "wood") row.wood = price;
                else row.furniture = price;
                ++found;
            }
        }
        if (found != 3) throw std::runtime_error("Missing core basket price");
        prices.push_back(row);
        costs.push_back(0);
    }
    for (Row row = 0; row < world.actors.ids.size(); ++row) {
        Row object = world.actors.objects[row];
        if (world.flag(object, "is_native_child")) {
            child_rows.push_back(row);
            birth_turns.push_back(source.numeric(world.field(object, "birth_round")));
            dependent_needs.emplace_back(row, 0);
        }
    }
}
void Opening::append_actor(const World& world, Row actor) {
    Row object = world.actors.objects.at(actor);
    if (!world.flag(object, "is_native_child")) return;
    child_rows.push_back(actor);
    birth_turns.push_back(world.source.numeric(world.field(object, "birth_round")));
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
        Row region = world.regions.objects[row];
        Row recipes = world.source.field(world.resolve(world.field(region, "recipes")), "items");
        for (uint32_t i = 0; i < world.source.nodes[recipes].count; ++i) {
            Row pair = world.source.child(recipes, i);
            auto name = world.source.string(world.source.field(world.source.child(pair, 0), "name"));
            double current = world.source.numeric(world.dictionary(world.source.child(pair, 1), "price"));
            if (name == "food") price.food = current;
            else if (name == "wood") price.wood = current;
            else if (name == "furniture") price.furniture = current;
        }
        costs[row] = std::max(0.1, (4 * price.food + price.wood + 0.25 * price.furniture) * price.multiplier * climate_cost);
    }
    for (size_t i = 0; i < child_rows.size(); ++i) {
        if (!world.actors.alive[child_rows[i]]) continue;
        double age = turn - birth_turns[i];
        dependent_needs[i].second = age < 5 ? 1000 : age < 14 ? 1500 : 2000;
        world.set_attribute(world.actors.objects[child_rows[i]], "calorie_need_kcal",
                            world.source.add_number(dependent_needs[i].second));
    }
}
void Opening::publish_prices(World& world, Row row) const {
    Row object = world.regions.objects[row];
    const auto& price = prices[row];
    for (auto [key, value] : {std::pair{"cost_of_living", costs[row]},
                              std::pair{"food_price", price.food},
                              std::pair{"all_goods_price", price.food + price.wood + price.furniture}}) {
        Row cell = world.attribute(object, key);
        if (cell == missing) number(world, object, key, value);
        else world.source.set_number(cell, value);
    }
}

void Opening::save(World& world, const std::vector<uint8_t>* active_regions, bool preserve_food_purchased) const {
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
    for (Row row = 0; row < world.actors.ids.size(); ++row) {
        if (!world.actors.alive[row]) continue;
        Row object = world.actors.objects[row];
        if (!active_regions || active_regions->at(world.actors.regions[row])) {
            integer(world, object, "food_foraged", 0);
            if (!preserve_food_purchased) integer(world, object, "food_purchased", 0);
            number(world, object, "temporary_work_share", 0);
        }
    }
    for (size_t i = 0; i < child_rows.size(); ++i) {
        if (!world.actors.alive[child_rows[i]]) continue;
        if (active_regions && !active_regions->at(world.actors.regions[child_rows[i]])) continue;
        Row object = world.actors.objects[child_rows[i]];
        number(world, object, "calorie_need_kcal", dependent_needs[i].second);
    }
}
}
