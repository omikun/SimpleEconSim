#include "trade_routes.hpp"
#include "economic_ledger.hpp"

namespace coc {
void TradeRoutes::record_departure(Row route, Row shipment, uint64_t turn, Row unit_cost) {
    auto& snapshot = world.source;
    Row items = snapshot.field(world.resolve(shipment), "items");
    auto part = [&](size_t index) { return snapshot.child(items, index); };
    EconomicEvent event{};
    event.kind = "shipment_departure";
    event.turn = turn;
    event.payer = snapshot.integer(world.field(part(0), "id"));
    event.good = snapshot.field(part(1), "name");
    event.quantity = snapshot.numeric(part(2));
    event.asset = part(4);
    event.currency = part(7);
    event.detail = economic_event_detail(world, {
        {"destination", world.attribute(world.field(route, "dst"), "name")},
        {"shipment_id", event.asset}, {"source_shipment_id", part(8)},
        {"source_region", part(9)}, {"source_unit_cost", unit_cost == missing ? part(5) : unit_cost},
        {"freight_per_unit", part(6)}, {"source_cost_status", part(10)},
        {"route_history", part(11)}, {"source_acquisitions", part(12)},
    });
    record_economic_event(world, world.resolve(world.field(route, "src")), event);
}

void TradeRoutes::record_arrival(Row source, Row trader, Row lot) {
    auto field = [&](std::string_view key) { return world.dictionary_find(lot, key); };
    EconomicEvent event{};
    event.kind = "shipment_arrival";
    event.payer = world.source.integer(world.field(trader, "id"));
    event.good = field("good");
    event.quantity = world.source.numeric(field("quantity"));
    event.asset = field("shipment_id");
    event.currency = field("source_currency");
    event.detail = economic_event_detail(world, {
        {"destination", field("destination")},
        {"shipment_id", event.asset}, {"source_shipment_id", field("source_shipment_id")},
        {"source_region", field("source_region")}, {"source_unit_cost", field("unit_cost")},
        {"freight_per_unit", field("freight_per_unit")}, {"source_cost_status", field("source_cost_status")},
        {"route_history", field("route_history")}, {"source_acquisitions", field("source_acquisitions")},
        {"parked", field("parked")},
    });
    record_economic_event(world, source, event);
}

Row TradeRoutes::record_away_food_sale(const AwayFoodSale& sale, double trader_wallet_after,
                                      double trader_food_after, double seller_food_after) {
    auto& snapshot = world.source;
    Row source_name = world.attribute(sale.source, "name");
    Row destination_name = world.attribute(sale.destination, "name");
    Row counter = world.attribute(sale.destination, "_next_trader_food_transfer_id");
    uint64_t id = counter == missing ? 1 : snapshot.integer(counter);
    Row transfer_id = snapshot.add_text("trader-food:" + std::to_string(sale.turn) + ":" +
        std::string(snapshot.string(source_name)) + ":" + std::string(snapshot.string(destination_name)) +
        ":" + std::to_string(id));
    world.set_attribute(sale.destination, "_next_trader_food_transfer_id", snapshot.add_integer(id + 1));
    const double amount = sale.quantity * sale.unit_price;
    auto detail = [&]() {
        return economic_event_detail(world, {
            {"transfer_id", transfer_id}, {"payment_kind", snapshot.add_text("away_trader_food_purchase")},
            {"tender", snapshot.add_text(sale.wallet_payment ? "foreign_wallet" : "hand_cash")},
            {"source_tile", source_name}, {"destination_tile", destination_name},
            {"trader_id", snapshot.add_integer(world.actors.ids[sale.trader])},
            {"seller_id", snapshot.add_integer(world.actors.ids[sale.seller])}, {"good", sale.good},
            {"quantity", snapshot.add_integer(static_cast<int64_t>(sale.quantity))},
            {"unit_price", snapshot.add_number(sale.unit_price)}, {"amount", snapshot.add_number(amount)},
            {"currency", sale.currency}, {"trader_cash_before", snapshot.add_number(sale.trader_cash_before)},
            {"trader_cash_after", snapshot.add_number(world.actors.cash[sale.trader])},
            {"trader_wallet_before", snapshot.add_number(sale.trader_wallet_before)},
            {"trader_wallet_after", snapshot.add_number(trader_wallet_after)},
            {"seller_cash_before", snapshot.add_number(sale.seller_cash_before)},
            {"seller_cash_after", snapshot.add_number(world.actors.cash[sale.seller])},
            {"trader_food_before", snapshot.add_integer(static_cast<int64_t>(sale.trader_food_before))},
            {"trader_food_after", snapshot.add_integer(static_cast<int64_t>(trader_food_after))},
            {"seller_food_before", snapshot.add_integer(static_cast<int64_t>(sale.seller_food_before))},
            {"seller_food_after", snapshot.add_integer(static_cast<int64_t>(seller_food_after))},
        });
    };
    EconomicEvent event{};
    event.turn = sale.turn;
    event.payer = world.actors.ids[sale.trader];
    event.amount = amount;
    event.asset = event.source = transfer_id;
    event.currency = sale.currency;
    if (sale.wallet_payment) {
        event.kind = "wallet_transfer_out";
        event.detail = detail();
        world.dictionary_put(event.detail, "settlement_leg", snapshot.add_text("trader_wallet_debit"));
        record_economic_event(world, sale.source, event);
        event.payer.reset();
    }
    event.kind = "spot_sale";
    event.recipient = world.actors.ids[sale.seller];
    event.good = sale.good;
    event.quantity = sale.quantity;
    event.detail = detail();
    world.dictionary_put(event.detail, "cash_receipt", snapshot.add_number(amount));
    world.dictionary_put(event.detail, "seller_receipt", snapshot.add_number(amount));
    world.dictionary_put(event.detail, "wallet_receipt", snapshot.add_number(0));
    world.dictionary_put(event.detail, "away_trader_purchase", snapshot.add_boolean(true));
    record_economic_event(world, sale.destination, event);
    return transfer_id;
}
}
