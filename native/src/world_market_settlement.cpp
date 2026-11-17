#include "market_settlement.hpp"
#include "market_settlement_math.hpp"
#include <cmath>
#include <stdexcept>

namespace coc {

WorldMarketSettlement::WorldMarketSettlement(World& state, uint32_t commodity, bool food, bool is_consumption)
    : world(state), good(commodity), is_food(food), consumption(is_consumption) {
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        Row object = world.actors.objects[actor];
        Row stock = world.source.field(world.resolve(world.field(object, "inventory")), "items");
        Row export_stock = world.source.field(world.resolve(world.field(object, "inventory_export")), "items");
        Row foreign_stock = world.source.field(world.resolve(world.field(object, "inventory_foreign")), "items");
        Row basis = world.source.field(world.resolve(world.field(object, "cost_basis")), "items");
        if (good >= world.source.nodes[stock].count || good >= world.source.nodes[export_stock].count ||
            good >= world.source.nodes[foreign_stock].count ||
            good >= world.source.nodes[basis].count)
            throw std::runtime_error("Market commodity outside actor inventory");
        stock_cells.push_back(world.source.child(stock, good));
        export_cells.push_back(world.source.child(export_stock, good));
        exports.push_back(world.source.numeric(export_cells.back()));
        foreign_cells.push_back(world.source.child(foreign_stock, good));
        foreign.push_back(world.source.numeric(foreign_cells.back()));
        cost_cells.push_back(world.source.child(basis, good));
        costs.push_back(world.source.numeric(cost_cells.back()));
        Row purchased = world.attribute(object, "food_purchased");
        food_purchased.push_back(purchased == missing ? 0 : world.source.numeric(purchased));
    }
    changed.resize(costs.size()); changed_export.resize(costs.size()); changed_foreign.resize(costs.size()); changed_food.resize(costs.size());
}
void WorldMarketSettlement::settle(const MarketFill& fill) {
    if (fill.buyer >= costs.size() || fill.seller >= costs.size() || fill.buyer == fill.seller ||
        world.actors.ids[fill.buyer] != fill.buyer_id || world.actors.ids[fill.seller] != fill.seller_id ||
        (!fill.imported && world.actors.regions[fill.buyer] != world.actors.regions[fill.seller]))
        throw std::runtime_error("Invalid local market actor identity");
    bool buyer_trader = world.flag(world.actors.objects[fill.buyer], "is_trader");
    bool seller_trader = world.flag(world.actors.objects[fill.seller], "is_trader");
    bool transport = false;
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row entry = world.source.child(goods, i);
        if (world.source.integer(world.source.field(entry, "value")) == good)
            transport = world.source.string(world.source.field(entry, "name")) == "transport";
    }
    bool buyer_export = buyer_trader && !consumption && !transport;
    if (consumption && seller_trader)
        throw std::runtime_error("Trader food orders require their meal wallet rules");
    auto buyer_cell = world.actors.inventory_offsets[fill.buyer] + good;
    auto seller_cell = world.actors.inventory_offsets[fill.seller] + good;
    double& buyer_stock = world.actors.inventory[buyer_cell];
    double& seller_stock = fill.imported ? foreign[fill.seller] :
        seller_trader ? exports[fill.seller] : world.actors.inventory[seller_cell];
    double& buyer_cash = world.actors.cash[fill.buyer];
    double& seller_cash = world.actors.cash[fill.seller];
    double next_basis = detail::new_basis(buyer_cash, seller_cash, buyer_stock, seller_stock, costs[fill.buyer], fill);
    double amount = fill.quantity * fill.unit_price;
    buyer_cash -= amount; seller_cash += amount;
    if (buyer_export) { exports[fill.buyer] += fill.quantity; changed_export[fill.buyer] = true; }
    else buyer_stock += fill.quantity;
    seller_stock -= fill.quantity;
    costs[fill.buyer] = next_basis;
    changed[fill.buyer] = true;
    if (!seller_trader) changed[fill.seller] = true;
    if (fill.imported) changed_foreign[fill.seller] = true;
    else if (seller_trader) changed_export[fill.seller] = true;
    world.actors.cash_floating[fill.buyer] = world.actors.cash_floating[fill.seller] = true;
    if (is_food) { food_purchased[fill.buyer] += fill.quantity; changed_food[fill.buyer] = true; }
}
void WorldMarketSettlement::save() {
    for (Row actor = 0; actor < costs.size(); ++actor) if (changed[actor]) {
        world.source.set_number(stock_cells[actor], world.actors.inventory[world.actors.inventory_offsets[actor] + good]);
        world.source.set_number(cost_cells[actor], costs[actor]);
        world.source.set_number(world.field(world.actors.objects[actor], "cash"), world.actors.cash[actor]);
        if (changed_food[actor])
            world.set_attribute(world.actors.objects[actor], "food_purchased", world.source.add_integer(food_purchased[actor]));
    }
    for (Row actor = 0; actor < costs.size(); ++actor) if (changed_export[actor])
        world.source.set_number(export_cells[actor], exports[actor]);
    for (Row actor = 0; actor < costs.size(); ++actor) if (changed_foreign[actor])
        world.source.set_number(foreign_cells[actor], foreign[actor]);
}
}
