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
WorldGoodsOrders::WorldGoodsOrders(const World& world, Row row)
    : region(row) {
    Row tile = world.regions.objects.at(region);
    Row catalogue = world.source.field(world.resolve(world.field(tile, "goods")), "items");
    for (uint32_t i = 0; i < world.source.nodes[catalogue].count; ++i)
        ordered_goods.push_back(name_of(world, world.source.child(catalogue, i)));
}
GoodsOrderInputs WorldGoodsOrders::inputs(const World& world, const Consumption& consumption, Row actor,
                                          std::string_view good, double price, double food_price,
                                          double remaining_cash, double desired) const {
    if (actor >= world.actors.ids.size() || world.actors.regions[actor] != region)
        throw std::runtime_error("Invalid goods order actor");
    Row id = world.commodity_id(good);
    if (id == missing || good == "food" || good == "transport" || good == "none" || good == "gov")
        throw std::runtime_error("Unsupported local goods order commodity");
    Row object = world.actors.objects[actor];
    if (world.flag(object, "is_trader")) throw std::runtime_error("Trader goods orders require route valuation");
    const Row output_good = world.actor_output(actor);
    const std::string output(world.commodity_name(output_good));
    Row recipe = world.region_recipe(region, output_good);
    Row input = recipe == missing ? missing : world.dictionary_find(recipe, "input");
    Row setup = recipe == missing ? missing : world.dictionary_find(recipe, "setup_good");
    std::string input_name = name_of(world, input);
    double cost = 0;
    Row input_id = world.commodity_id(input_name);
    if (input_id != missing && input_id < world.actors.inventory_offsets[actor + 1] -
            world.actors.inventory_offsets[actor])
        cost = world.actors.cost_basis[world.actors.inventory_offsets[actor] + input_id];
    auto kind = (good == "wood" || good == "coal") ? MarketGoodKind::Wood
              : (good == "furniture" || good == "cloth" || good == "tools") ? MarketGoodKind::Furniture
              : (good == "wool" || good == "iron_ore" || good == "iron" || good == "cotton" || good == "nitrates")
                  ? MarketGoodKind::IndustrialInput
              : MarketGoodKind::Other;
    // Household fuel substitution: skip household coal demand when wood is already
    // stocked or locally cheaper than coal — UNLESS Era 3 industrial coal/steam
    // techs (coal_coking / steam_engines) have unlocked on this tile.
    bool steam_fuel_demand = false;
    bool nitrate_input_demand = false;
    if (good == "nitrates" && (output == "food" || output == "iron_ore" || output == "coal")
            && world.actors.employers[actor] == missing) {
        Row ul = world.attribute(world.regions.objects[region], "unlocked_techs");
        if (ul != missing && !world.source.is_null(ul)) {
            Row uobj = world.resolve(ul);
            Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
            for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                Row r = world.resolve(world.source.child(uitems, k));
                if (world.source.nodes[r].tag != 's') continue;
                auto ts = world.source.string(r);
                if ((output == "food" && ts == "guano_nitrate_fertilizer")
                        || ((output == "iron_ore" || output == "coal") && ts == "gunpowder_blasting")) {
                    nitrate_input_demand = true;
                    desired = std::max(desired, 2.0 * (1.0 + 0.25 * double(world.employee_count(actor))));
                    break;
                }
            }
        }
    }
    if (good == "coal") {
        bool industrial_coal = false;
        bool has_steam = false;
        bool has_coking = false;
        bool has_haber = false;
        bool has_dynamo = false;
        bool has_kilns = false;
        bool has_mech_harv = false;
        Row ul = world.attribute(world.regions.objects[region], "unlocked_techs");
        if (ul != missing && !world.source.is_null(ul)) {
            Row uobj = world.resolve(ul);
            Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
            for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                Row r = world.resolve(world.source.child(uitems, k));
                if (world.source.nodes[r].tag == 's') {
                    auto ts = world.source.string(r);
                    if (ts == "coal_coking" || ts == "steam_engines" || ts == "dynamo_electrification") industrial_coal = true;
                    if (ts == "coal_coking") has_coking = true;
                    if (ts == "steam_engines") has_steam = true;
                    if (ts == "haber_bosch_nitrogen") has_haber = true;
                    if (ts == "dynamo_electrification") has_dynamo = true;
                    if (ts == "continuous_ceramic_kilns") has_kilns = true;
                    if (ts == "mechanized_harvesting") has_mech_harv = true;
                }
            }
        }
        Row mn = world.attribute(object, "machinery_level");
        const double mach = (mn != missing && !world.source.is_null(mn)) ? world.source.numeric(mn) : 1.0;
        if ((has_steam || has_dynamo) && output != "coal" && output != "food" && output != "gov" && output != "none") {
            if (mach > 1.01 || has_dynamo || world.flag(object, "is_corporation") || output == "iron_ore") {
                steam_fuel_demand = true;
                desired = std::max(desired, std::ceil(mach * (1.0 + 0.25 * double(world.employee_count(actor)))));
            }
        } else if (has_coking && (output == "iron" || output == "tools") && world.actors.employers[actor] == missing) {
            steam_fuel_demand = true;
            desired = std::max(desired, std::ceil(1.5 * (1.0 + 0.25 * double(world.employee_count(actor)))));
        } else if (has_kilns && output == "porcelain" && world.actors.employers[actor] == missing) {
            steam_fuel_demand = true;
            desired = std::max(desired, 2.0);
        } else if ((has_haber || (has_mech_harv && mach > 1.01)) && output == "food" && world.actors.employers[actor] == missing) {
            steam_fuel_demand = true;
            desired = std::max(desired, 2.0);
        }
        Row wood_id = world.commodity_id("wood");
        if (!industrial_coal && wood_id != missing) {
            double wood_stock = world.actors.inventory[world.actors.inventory_offsets[actor] + wood_id];
            Row wood_rec = world.region_recipe(region, wood_id);
            double wood_price = recipe_number(world, wood_rec, "price", 1.0);
            if (wood_stock >= 1.0 || wood_price <= price * 1.25)
                kind = MarketGoodKind::IndustrialInput;
        }
    }
    return {kind, price, food_price, world.actors.inventory[world.actors.inventory_offsets[actor] + id],
            remaining_cash, consumption.multiplier(actor), desired,
            recipe_number(world, recipe, "numInput"), recipe_number(world, recipe, "production"), cost,
            recipe_number(world, recipe, "setup_units", 1), world.actor_wage(actor),
            int(world.employee_count(actor)), world.flag(object, "is_corporation"),
            world.flag(object, "is_government"), world.actors.employers[actor] != missing,
            world.flag(object, "is_lord"), output == good, output == "gov",
            input_name == good || steam_fuel_demand || nitrate_input_demand,
            name_of(world, setup) == good, world.flag(object, "business_closed")};
}
}
