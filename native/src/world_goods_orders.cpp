#include "world_goods_orders.hpp"
#include <stdexcept>

namespace coc {
namespace {
std::string name_of(const World& world, Row value) {
    if (value == missing || world.source.is_null(value)) return {};
    if (world.source.nodes[value].tag == 's') return std::string(world.source.string(value));
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    return name == missing ? std::string{} : std::string(world.source.string(name));
}
double recipe_number(const World& world, Row recipe, std::string_view key, double fallback = 0) {
    if (recipe == missing) return fallback;
    Row value = world.dictionary_find(recipe, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
}
WorldGoodsOrders::WorldGoodsOrders(const World& world, Row row) : region(row) {
    Row schema = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[schema].count; ++i) {
        Row entry = world.source.child(schema, i);
        goods.emplace(std::string(world.source.string(world.source.field(entry, "name"))),
                      world.source.integer(world.source.field(entry, "value")));
    }
    Row tile = world.regions.objects.at(region);
    Row entries = world.source.field(world.resolve(world.field(tile, "recipes")), "items");
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i);
        auto name = name_of(world, world.source.child(pair, 0));
        recipes.emplace(name, world.source.child(pair, 1));
    }
    Row catalogue = world.source.field(world.resolve(world.field(tile, "goods")), "items");
    for (uint32_t i = 0; i < world.source.nodes[catalogue].count; ++i)
        ordered_goods.push_back(name_of(world, world.source.child(catalogue, i)));
}
GoodsOrderInputs WorldGoodsOrders::inputs(const World& world, const Consumption& consumption, Row actor,
                                          std::string_view good, double price, double food_price,
                                          double remaining_cash, double desired) const {
    if (actor >= world.actors.ids.size() || world.actors.regions[actor] != region)
        throw std::runtime_error("Invalid goods order actor");
    auto id = goods.find(std::string(good));
    if (id == goods.end() || good == "food" || good == "transport" || good == "none" || good == "gov")
        throw std::runtime_error("Unsupported local goods order commodity");
    Row object = world.actors.objects[actor];
    if (world.flag(object, "is_trader")) throw std::runtime_error("Trader goods orders require route valuation");
    std::string output = name_of(world, world.field(object, "output"));
    auto found = recipes.find(output);
    Row recipe = found == recipes.end() ? missing : found->second;
    Row input = recipe == missing ? missing : world.dictionary_find(recipe, "input");
    Row setup = recipe == missing ? missing : world.dictionary_find(recipe, "setup_good");
    std::string input_name = name_of(world, input);
    double cost = 0;
    auto input_id = goods.find(input_name);
    if (input_id != goods.end()) {
        Row costs = world.source.field(world.resolve(world.field(object, "cost_basis")), "items");
        if (input_id->second < world.source.nodes[costs].count)
            cost = world.source.numeric(world.source.child(costs, input_id->second));
    }
    Row employee_list = world.source.field(world.resolve(world.field(object, "employees")), "items");
    Row wage = world.attribute(object, "wage");
    auto kind = good == "wood" ? MarketGoodKind::Wood : good == "furniture" ? MarketGoodKind::Furniture : MarketGoodKind::Other;
    return {kind, price, food_price, world.actors.inventory[world.actors.inventory_offsets[actor] + id->second],
            remaining_cash, consumption.multiplier(actor), desired,
            recipe_number(world, recipe, "numInput"), recipe_number(world, recipe, "production"), cost,
            recipe_number(world, recipe, "setup_units", 1), wage == missing ? 0 : world.source.numeric(wage),
            int(world.source.nodes[employee_list].count), world.flag(object, "is_corporation"),
            world.flag(object, "is_government"), world.actors.employers[actor] != missing,
            world.flag(object, "is_lord"), output == good, output == "gov", input_name == good,
            name_of(world, setup) == good, world.flag(object, "business_closed")};
}
}
