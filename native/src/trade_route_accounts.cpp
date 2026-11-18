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
}
