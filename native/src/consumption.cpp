#include "consumption.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace coc {
Consumption::Consumption(World& world) : world(world) {
    auto& source = world.source;
    auto commodity = [&](std::string_view name) {
        Row id = world.commodity_id(name);
        if (id == missing) throw std::runtime_error("Missing consumption commodity");
        return uint32_t(id);
    };
    food = commodity("food"); prepared = commodity("prepared_food"); government = commodity("gov");
    transport = commodity("transport"); wood = commodity("wood"); furniture = commodity("furniture");
    auto opt_commodity = [&](std::string_view name) -> uint32_t {
        Row id = world.commodity_id(name);
        return id == missing ? UINT32_MAX : uint32_t(id);
    };
    coal = opt_commodity("coal"); cloth = opt_commodity("cloth");
    tools = opt_commodity("tools"); porcelain = opt_commodity("porcelain");
    tea = opt_commodity("tea"); tobacco = opt_commodity("tobacco");
    sugar = opt_commodity("sugar"); rum = opt_commodity("rum");
    fine_textiles = opt_commodity("fine_textiles");
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) append_actor(world, actor);
    // Every tile has its own ordered commodity selection.
    for (Row region : world.regions.objects) {
        Row values = source.field(world.resolve(world.field(region, "goods")), "items");
        for (uint32_t i = 0; i < source.nodes[values].count; ++i)
            goods.push_back(commodity(source.string(source.field(source.child(values, i), "name"))));
        goods_offsets.push_back(goods.size());
    }
    records.reserve(world.actors.ids.size());
}
void Consumption::append_actor(const World& world, Row actor) {
    if (actor != output_goods.size()) throw std::runtime_error("Consumption actor rows must append in slot order");
    const Row output = world.actor_output(actor);
    Row none = world.commodity_id("none");
    if (output == missing || none == missing) throw std::runtime_error("Missing consumption recipe commodity");
    output_goods.push_back(output);
    uint32_t input_good = none;
    const double multiplier = world.actors.consumption_multiplier.at(actor);
    if (multiplier < 0 || multiplier > 1e6) throw std::runtime_error("Invalid consumption multiplier");
    Row region = world.actors.regions[actor];
    Row recipe = world.region_recipe(region, output);
    uint32_t quantity = 0;
    if (recipe != missing) {
        Row input = world.dictionary_find(recipe, "input");
        if (input != missing && !world.source.is_null(input)) {
            input_good = world.commodity_id(world.source.string(world.source.field(input, "name")));
            if (input_good == missing) throw std::runtime_error("Unknown consumption input commodity");
        }
        Row num = world.dictionary_find(recipe, "numInput");
        if (num != missing) quantity = world.source.numeric(num);
    }
    input_goods.push_back(input_good);
    input_quantities.push_back(quantity);
}
const std::vector<NonfoodUse>& Consumption::consume_nonfood(World& world, Row actor, RandomCache& random) {
    records.clear();
    if (!world.actors.alive.at(actor) || world.has_actor_role(actor, CorporationRole)
        || world.has_actor_role(actor, GovernmentRole) || world.actors.military.at(actor)) return records;
    auto start = world.actors.inventory_offsets[actor];
    auto consume = [&](uint32_t good, double amount) {
        if (amount <= 0) return;
        double before = world.actors.inventory[start + good];
        world.actors.inventory[start + good] -= amount;
        records.push_back({world.actors.ids[actor], good, before, world.actors.inventory[start + good]});
    };
    auto multiplier = world.actors.consumption_multiplier[actor];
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
    if (coal != UINT32_MAX && world.actors.inventory[start + coal] > 1 && input_goods[actor] != coal && output_goods[actor] != coal) consume(coal, 1);
    if (cloth != UINT32_MAX && world.actors.inventory[start + cloth] > 0 && input_goods[actor] != cloth && output_goods[actor] != cloth && random.uniform() < 0.08) consume(cloth, 1);
    if (tools != UINT32_MAX && world.actors.inventory[start + tools] > 0 && input_goods[actor] != tools && output_goods[actor] != tools && random.uniform() < 0.05) consume(tools, 1);
    if (porcelain != UINT32_MAX && world.actors.inventory[start + porcelain] > 0 && output_goods[actor] != porcelain && random.uniform() < 0.04) consume(porcelain, 1);
    if (tea != UINT32_MAX && world.actors.inventory[start + tea] > 0 && input_goods[actor] != tea && output_goods[actor] != tea && random.uniform() < 0.12) consume(tea, 1);
    if (tobacco != UINT32_MAX && world.actors.inventory[start + tobacco] > 0 && input_goods[actor] != tobacco && output_goods[actor] != tobacco && random.uniform() < 0.12) consume(tobacco, 1);
    if (sugar != UINT32_MAX && world.actors.inventory[start + sugar] > 0 && input_goods[actor] != sugar && output_goods[actor] != sugar && random.uniform() < 0.10) consume(sugar, 1);
    if (rum != UINT32_MAX && world.actors.inventory[start + rum] > 0 && input_goods[actor] != rum && output_goods[actor] != rum && random.uniform() < 0.10) consume(rum, 1);
    if (fine_textiles != UINT32_MAX && world.actors.inventory[start + fine_textiles] > 0 && input_goods[actor] != fine_textiles && output_goods[actor] != fine_textiles && random.uniform() < 0.05) consume(fine_textiles, 1);
    return records;
}
void Consumption::set_multiplier(Row actor, double value) {
    if (actor >= world.actors.consumption_multiplier.size()) throw std::out_of_range("Invalid actor multiplier slot");
    if (world.actors.consumption_multiplier[actor] == value) return;
    world.actors.consumption_multiplier[actor] = value;
    world.actors.consumption_multiplier_dirty[actor] = 1;
}
void Consumption::save(World& world) {
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        if (world.actors.consumption_multiplier_dirty[actor]) {
            world.source.set_number(world.actors.consumption_multiplier_cells[actor],
                                    world.actors.consumption_multiplier[actor]);
            world.actors.consumption_multiplier_dirty[actor] = 0;
        }
        auto begin = world.actors.inventory_offsets[actor];
        auto end = world.actors.inventory_offsets[actor + 1];
        for (auto index = begin; index < end; ++index) {
            double value = world.actors.inventory[index];
            const auto good = static_cast<uint32_t>(index - begin);
            if (world.actor_inventory_graph_value(actor, good) != value) {
                if (std::floor(value) == value) world.set_actor_inventory_graph_integer(actor, good, static_cast<int64_t>(value));
                else world.set_actor_inventory_graph_number(actor, good, value);
            }
        }
    }
}
}
