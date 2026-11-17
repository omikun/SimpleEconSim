#include "consumption.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace coc {
Consumption::Consumption(World& world) {
    auto& source = world.source;
    Row schema = source.field(source.root, "goods");
    std::unordered_map<std::string, uint32_t> ids;
    for (size_t i = 0; i < source.nodes[schema].count; ++i) {
        Row good = source.child(schema, i);
        auto id = source.integer(source.field(good, "value"));
        ids.emplace(std::string(source.string(source.field(good, "name"))), id);
    }
    food = ids.at("food"); prepared = ids.at("prepared_food"); government = ids.at("gov");
    transport = ids.at("transport"); wood = ids.at("wood"); furniture = ids.at("furniture");
    // The reference input-commodity helper reads econsim_states.recipes.
    Row globals = source.field(world.resolve(world.dictionary(world.graph_root(), "globals")), "items");
    Row recipes = missing;
    for (uint32_t i = 0; i < source.nodes[globals].count; ++i) {
        Row pair = source.child(globals, i);
        Row key = source.child(pair, 0);
        if (source.nodes[key].tag != 'o') continue;
        Row tuple = source.find(key, "tuple");
        if (tuple != missing && source.nodes[tuple].count == 3
                && source.string(source.child(tuple, 0)) == "econsim_states"
                && source.string(source.child(tuple, 2)) == "recipes") recipes = source.child(pair, 1);
    }
    if (recipes == missing) throw std::runtime_error("Missing input commodity recipes");
    std::unordered_map<uint32_t, uint32_t> inputs;
    Row entries = source.field(world.resolve(recipes), "items");
    for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
        Row pair = source.child(entries, i);
        auto good = ids.at(std::string(source.string(source.field(source.child(pair, 0), "name"))));
        Row input = world.dictionary_find(source.child(pair, 1), "input");
        inputs[good] = input == missing ? ids.at("none") : ids.at(std::string(source.string(source.field(input, "name"))));
    }
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        Row object = world.actors.objects[actor];
        auto output = ids.at(std::string(source.string(source.field(world.field(object, "output"), "name"))));
        output_goods.push_back(output);
        input_goods.push_back(inputs.count(output) ? inputs.at(output) : ids.at("none"));
        multipliers.push_back(source.numeric(world.field(object, "consumption_multiplier")));
        if (multipliers.back() < 0 || multipliers.back() > 1e6) throw std::runtime_error("Invalid consumption multiplier");
        consumers.push_back(world.actors.alive[actor]
            && !world.flag(object, "is_corporation")
            && !world.flag(object, "is_government"));
        if (world.flag(object, "military_unit_id")) consumers.back() = false;
        Row region = world.regions.objects[world.actors.regions[actor]];
        Row recipe = source.field(world.resolve(world.field(region, "recipes")), "items");
        uint32_t quantity = 0;
        for (uint32_t i = 0; i < source.nodes[recipe].count; ++i) {
            Row pair = source.child(recipe, i);
            if (ids.at(std::string(source.string(source.field(source.child(pair, 0), "name")))) == output) {
                Row num = world.dictionary_find(source.child(pair, 1), "numInput");
                if (num != missing) quantity = source.numeric(num);
            }
        }
        input_quantities.push_back(quantity);
    }
    // Every tile has its own ordered commodity selection.
    for (Row region : world.regions.objects) {
        Row values = source.field(world.resolve(world.field(region, "goods")), "items");
        for (uint32_t i = 0; i < source.nodes[values].count; ++i)
            goods.push_back(ids.at(std::string(source.string(source.field(source.child(values, i), "name")))));
        goods_offsets.push_back(goods.size());
    }
    records.reserve(ids.size());
}
const std::vector<NonfoodUse>& Consumption::consume_nonfood(World& world, Row actor, RandomCache& random) {
    records.clear();
    if (!consumers[actor]) return records;
    auto start = world.actors.inventory_offsets[actor];
    auto consume = [&](uint32_t good, double amount) {
        if (amount <= 0) return;
        double before = world.actors.inventory[start + good];
        world.actors.inventory[start + good] -= amount;
        records.push_back({world.actors.ids[actor], good, before, world.actors.inventory[start + good]});
    };
    auto multiplier = multipliers[actor];
    if (multiplier > 1) {
        auto region = world.actors.regions[actor];
        for (uint32_t i = goods_offsets[region]; i < goods_offsets[region + 1]; ++i) {
            auto good = goods[i];
            if (good == food || good == prepared || good == government || good == transport) continue;
            auto stock = world.actors.inventory[start + good];
            if (stock <= 0 || output_goods[actor] == good) continue;
            auto reserve = input_goods[actor] == good ? 2 * input_quantities[actor] : 0;
            consume(good, std::min({std::max(1.0, double(int(multiplier * 0.5))), std::max(0.0, stock - reserve), 5.0}));
        }
    }
    if (world.actors.inventory[start + wood] > 2 && input_goods[actor] != wood && output_goods[actor] != wood) consume(wood, 1);
    if (world.actors.inventory[start + furniture] > 0 && output_goods[actor] != furniture && random.uniform() < 0.066) consume(furniture, 1);
    return records;
}
void Consumption::save(World& world) const {
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        Row multiplier = world.field(world.actors.objects[actor], "consumption_multiplier");
        if (world.source.numeric(multiplier) != multipliers[actor]) world.source.set_number(multiplier, multipliers[actor]);
        Row items = world.source.field(world.resolve(world.field(world.actors.objects[actor], "inventory")), "items");
        auto begin = world.actors.inventory_offsets[actor];
        auto end = world.actors.inventory_offsets[actor + 1];
        for (auto index = begin; index < end; ++index) {
            Row cell = world.source.child(items, index - begin);
            double value = world.actors.inventory[index];
            if (world.source.numeric(cell) != value) {
                if (std::floor(value) == value) world.source.set_integer(cell, value);
                else world.source.set_number(cell, value);
            }
        }
    }
}
}
