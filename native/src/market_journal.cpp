#include "market_journal.hpp"
#include "economic_ledger.hpp"
#include <algorithm>

namespace coc {
namespace {
Row lot_field(const World& world, Row lot, std::string_view key) {
    return lot == missing || world.source.is_null(lot) ? missing : world.dictionary_find(lot, key);
}
Row list_entries(const World& world, Row list) {
    Row object = world.resolve(list);
    return world.source.nodes[object].tag == 'l' ? object : world.source.field(object, "items");
}
Row append_list(World& world, Row owner, std::string_view field) {
    Row list = world.attribute(owner, field);
    if (list == missing || world.source.is_null(list)) {
        list = world.new_list({});
        world.set_attribute(owner, field, list);
    }
    return world.source.field(world.resolve(list), "items");
}
}

std::vector<Row> take_acquisition_rows(World& world, Row list, int64_t quantity, Row good) {
    auto& snapshot = world.source;
    std::vector<Row> rows;
    if (list != missing && !snapshot.is_null(list)) {
        Row entries = list_entries(world, list);
        for (uint32_t i = 0; i < snapshot.nodes[entries].count && quantity > 0; ++i) {
            Row link = snapshot.child(entries, i);
            if (good != missing) {
                Row name = world.dictionary_find(link, "good");
                if (name == missing || snapshot.is_null(name) || snapshot.string(name) != snapshot.string(good)) continue;
            }
            Row available_row = world.dictionary_find(link, "quantity");
            if (available_row == missing) continue;
            int64_t available = static_cast<int64_t>(snapshot.numeric(available_row));
            int64_t taken = std::min(available, quantity);
            if (taken <= 0) continue;

            std::vector<std::pair<Row, Row>> copied;
            Row keys = snapshot.field(world.resolve(link), "insertion_keys");
            Row taken_row = snapshot.add_integer(taken);
            for (uint32_t j = 0; j < snapshot.nodes[keys].count; ++j) {
                Row key = snapshot.child(keys, j);
                auto name = snapshot.string(key);
                copied.emplace_back(key, name == "quantity" ? taken_row : world.dictionary_find(link, name));
            }
            rows.push_back(world.new_dictionary(copied));
            world.dictionary_put(link, "quantity", snapshot.add_integer(available - taken));
            quantity -= taken;
        }
    }
    if (quantity > 0) rows.push_back(economic_event_detail(world, {
        {"quantity", snapshot.add_integer(quantity)}, {"status", snapshot.add_text("unlinked_legacy_cargo")},
    }));
    return rows;
}

uint64_t record_market_sale(World& world, uint64_t turn, const MarketFill& fill, Row good,
                            Row purpose, const SalePayment& payment, Row source_acquisitions) {
    auto& snapshot = world.source;
    Row market = world.regions.objects[world.actors.regions[fill.buyer]];
    Row seller_home = world.regions.objects[world.actors.regions[fill.seller]];
    Row market_name = world.attribute(market, "name");
    Row currency = world.attribute(market, "home_currency");
    Row lot = fill.import_lot;
    double amount = fill.quantity * fill.unit_price;
    double receipt = payment.cash + payment.wallet;
    EconomicEvent sale{};
    sale.kind = "spot_sale";
    sale.turn = turn;
    sale.payer = fill.buyer_id;
    sale.recipient = fill.seller_id;
    sale.good = good;
    sale.quantity = fill.quantity;
    sale.amount = amount;
    auto list_or_empty = [&](Row list) {
        if (list == missing || snapshot.is_null(list)) return world.new_list({});
        Row entries = list_entries(world, list);
        std::vector<Row> rows;
        rows.reserve(snapshot.nodes[entries].count);
        for (uint32_t i = 0; i < snapshot.nodes[entries].count; ++i) rows.push_back(snapshot.child(entries, i));
        return world.new_list(rows);
    };
    Row cost_status = lot_field(world, lot, "source_cost_status");
    if (cost_status == missing && fill.imported) cost_status = snapshot.add_text("unlinked_legacy_cargo");
    sale.detail = economic_event_detail(world, {
        {"unit_price", snapshot.add_number(fill.unit_price)},
        {"imported", snapshot.add_boolean(fill.imported)}, {"order_purpose", purpose},
        {"parked", snapshot.add_boolean(fill.import_parked)}, {"shipment_id", lot_field(world, lot, "shipment_id")},
        {"source_unit_cost", lot_field(world, lot, "unit_cost")}, {"freight_per_unit", lot_field(world, lot, "freight_per_unit")},
        {"source_currency", lot_field(world, lot, "source_currency")}, {"source_cost_status", cost_status},
        {"source_shipment_id", lot_field(world, lot, "source_shipment_id")},
        {"source_region", lot_field(world, lot, "source_region")},
        {"seller_account_tile", world.attribute(seller_home, "name")},
        {"route_history", list_or_empty(lot_field(world, lot, "route_history"))},
        {"source_acquisitions", list_or_empty(source_acquisitions)},
        {"seller_receipt", snapshot.add_number(receipt)}, {"cash_receipt", snapshot.add_number(payment.cash)},
        {"wallet_receipt", snapshot.add_number(payment.wallet)}, {"government_receipt", snapshot.add_number(payment.government)},
    });
    if (fill.imported) {
        world.dictionary_put(sale.detail, "destination_currency", currency == missing ? snapshot.add_null() : currency);
        world.dictionary_put(sale.detail, "import_tariff_assessed", snapshot.add_number(payment.tariff));
        world.dictionary_put(sale.detail, "import_tariff_rebate", snapshot.add_number(payment.rebate));
        world.dictionary_put(sale.detail, "import_tariff_paid", snapshot.add_number(payment.government));
        world.dictionary_put(sale.detail, "import_tariff_assessed_per_unit", snapshot.add_number(payment.tariff / fill.quantity));
        world.dictionary_put(sale.detail, "import_tariff_rebate_per_unit", snapshot.add_number(payment.rebate / fill.quantity));
        world.dictionary_put(sale.detail, "import_tariff_paid_per_unit", snapshot.add_number(payment.government / fill.quantity));
        world.dictionary_put(sale.detail, "seller_net_receipt", snapshot.add_number(receipt));
        world.dictionary_put(sale.detail, "seller_net_receipt_per_unit", snapshot.add_number(receipt / fill.quantity));
    }
    uint64_t sale_id = record_economic_event(world, market, sale);
    auto remote_receipt = [&](bool wallet) {
        std::string transfer = std::string(wallet ? "market-wallet-receipt:" : "market-cash-receipt:") +
            std::to_string(turn) + ":" + std::string(snapshot.string(market_name)) + ":" + std::to_string(sale_id);
        EconomicEvent event{};
        event.kind = wallet ? "wallet_transfer_in" : "market_sale_cash_receipt";
        event.turn = turn;
        event.recipient = fill.seller_id;
        event.amount = wallet ? payment.wallet : payment.cash;
        event.asset = snapshot.add_text(transfer);
        event.source = snapshot.add_integer(sale_id);
        event.currency = currency;
        event.detail = economic_event_detail(world, {
            {"transfer_id", event.asset}, {"sale_event_id", event.source},
            {"payment_kind", snapshot.add_text(wallet ? "imported_market_sale" : "market_sale")},
            {"tender", snapshot.add_text(wallet ? "destination_currency_wallet" : "hand_cash")},
            {"seller_id", snapshot.add_integer(fill.seller_id)}, {"buyer_id", snapshot.add_integer(fill.buyer_id)},
            {"good", good}, {"quantity", snapshot.add_integer(fill.quantity)},
            {"unit_price", snapshot.add_number(fill.unit_price)}, {"total_paid", snapshot.add_number(amount)},
            {wallet ? "seller_cash_receipt" : "cash_receipt", snapshot.add_number(payment.cash)},
            {"currency", currency}, {"settlement_region", market_name},
        });
        if (wallet) world.dictionary_put(event.detail, "wallet_receipt", snapshot.add_number(payment.wallet));
        record_economic_event(world, seller_home, event);
    };
    if (payment.cash > 0 && seller_home != market) remote_receipt(false);
    if (payment.wallet > 0) remote_receipt(true);
    return sale_id;
}

void record_public_food_sale(World& world, uint64_t turn, Row seller, std::optional<uint64_t> buyer,
                             Row good, int64_t quantity, double price, bool emergency) {
    auto& snapshot = world.source;
    EconomicEvent sale{};
    sale.kind = "spot_sale";
    sale.turn = turn;
    sale.payer = buyer;
    sale.recipient = world.actors.ids[seller];
    sale.good = good;
    sale.quantity = quantity;
    sale.amount = quantity * price;
    sale.detail = economic_event_detail(world, {
        {"unit_price", snapshot.add_number(price)},
        {"public_buyer", snapshot.add_text(buyer ? "government" : "charity")},
        {"seller_receipt", snapshot.add_number(sale.amount)},
    });
    if (buyer) world.dictionary_put(sale.detail, "emergency_surplus", snapshot.add_boolean(emergency));
    record_economic_event(world, world.regions.objects[world.actors.regions[seller]], sale);
}

void record_export_purchase(World& world, const MarketFill& fill, Row good, uint64_t sale_id, int64_t quantity) {
    auto& snapshot = world.source;
    Row buyer = world.actors.objects[fill.buyer];
    Row market = world.regions.objects[world.actors.regions[fill.buyer]];
    Row name = world.attribute(market, "name");
    Row link = economic_event_detail(world, {
        {"tile", name}, {"id", snapshot.add_integer(sale_id)},
    });
    Row row = economic_event_detail(world, {
        {"good", good}, {"quantity", snapshot.add_integer(quantity)}, {"unit_cost", snapshot.add_number(fill.unit_price)},
        {"acquisition_event", link}, {"source_region", name}, {"source_seller_id", snapshot.add_integer(fill.seller_id)},
        {"source_currency", world.attribute(market, "home_currency")},
        {"parent_shipment_id", lot_field(world, fill.import_lot, "shipment_id")},
        {"parent_source_shipment_id", lot_field(world, fill.import_lot, "source_shipment_id")},
        {"status", snapshot.add_text("market_purchase_recorded")},
    });
    snapshot.append_child(append_list(world, buyer, "trade_acquisition_lots"), row);
}
}
