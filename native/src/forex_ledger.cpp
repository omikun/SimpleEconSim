#include "forex_ledger.hpp"
#include "economic_ledger.hpp"

namespace coc {
namespace {
std::string name(const World& world, Row row) {
    if (row == missing || world.source.is_null(row)) return {};
    return std::string(world.source.string(row));
}
}

void record_fx_match(World& world, Row region, Row desk, uint64_t turn, size_t index,
                     uint64_t buyer, uint64_t seller, const FxPayment& payment) {
    auto& snapshot = world.source;
    Row home = world.attribute(desk, "home"), foreign = world.attribute(desk, "other");
    Row transfer = snapshot.add_text("fx-order:" + std::to_string(turn) + ":" +
        name(world, world.attribute(region, "name")) + ":" + name(world, home) + ":" +
        name(world, foreign) + ":" + std::to_string(index) + ":" +
        std::to_string(buyer) + ":" + std::to_string(seller));
    Row buyer_id = snapshot.add_integer(buyer), seller_id = snapshot.add_integer(seller);
    Row quantity = snapshot.add_number(payment.foreign), paid = snapshot.add_number(payment.home);
    EconomicEvent cash{};
    cash.kind = "fx_order_cash_transfer";
    cash.turn = turn;
    cash.payer = buyer;
    cash.recipient = seller;
    cash.amount = payment.home;
    cash.asset = cash.source = transfer;
    cash.currency = home;
    cash.detail = economic_event_detail(world, {
        {"transfer_id", transfer}, {"buyer_id", buyer_id}, {"seller_id", seller_id},
        {"foreign_currency", foreign}, {"foreign_quantity", quantity},
        {"home_price_per_foreign", snapshot.add_number(payment.rate)}, {"home_paid", paid},
        {"tender", snapshot.add_text("bilateral_fx_order")},
    });
    record_economic_event(world, region, cash);

    auto wallet = [&](bool incoming) {
        EconomicEvent event{};
        event.kind = incoming ? "wallet_transfer_in" : "wallet_transfer_out";
        event.turn = turn;
        if (incoming) event.recipient = buyer;
        else event.payer = seller;
        event.amount = payment.foreign;
        event.asset = event.source = transfer;
        event.currency = foreign;
        event.detail = economic_event_detail(world, {
            {"transfer_id", transfer}, {"payment_kind", snapshot.add_text("fx_order_match")},
            {"counterparty_id", incoming ? seller_id : buyer_id}, {"foreign_quantity", quantity},
            {"home_paid", paid}, {"home_currency", home},
        });
        record_economic_event(world, region, event);
    };
    wallet(false);
    wallet(true);
}

void record_fx_bank_conversion(World& world, Row region, uint64_t turn, uint64_t actor,
                               std::string_view currency, bool buy, const FxPayment& payment) {
    auto& snapshot = world.source;
    EconomicEvent event{};
    event.kind = "fx_conversion";
    event.turn = turn;
    if (buy) event.payer = actor;
    else event.recipient = actor;
    event.amount = payment.home;
    event.detail = economic_event_detail(world, {
        {"direction", snapshot.add_text(buy ? "buy_foreign" : "sell_foreign")},
        {"foreign_currency", snapshot.add_text(currency)}, {"foreign_amount", snapshot.add_number(payment.foreign)},
        {"rate_home_per_foreign", snapshot.add_number(payment.rate)},
        {"bank_fx_pool_delta", snapshot.add_number(buy ? payment.home : -payment.home)},
    });
    record_economic_event(world, region, event);
}

void record_fx_home_wallet_conversion(World& world, Row region, uint64_t turn, uint64_t actor,
                                      std::string_view currency, double amount, double before, double after) {
    auto& snapshot = world.source;
    Row currency_row = snapshot.add_text(currency);
    Row counter = world.attribute(region, "_next_economic_event_id");
    auto next = counter == missing ? 1 : snapshot.integer(counter);
    Row transfer = snapshot.add_text("cash-wallet:" + std::to_string(turn) + ":" +
        name(world, world.attribute(region, "name")) + ":" + std::to_string(actor) + ":" +
        name(world, currency_row) + ":wallet_to_cash:" + std::to_string(next));
    EconomicEvent event{};
    event.kind = "fx_conversion";
    event.turn = turn;
    event.recipient = actor;
    event.amount = amount;
    event.asset = event.source = transfer;
    event.currency = currency_row;
    event.detail = economic_event_detail(world, {
        {"transfer_id", transfer}, {"direction", snapshot.add_text("wallet_to_cash")}, {"currency", currency_row},
        {"amount", snapshot.add_number(amount)}, {"cash_before", snapshot.add_number(before)},
        {"cash_after", snapshot.add_number(after)}, {"wallet_before", snapshot.add_number(amount)},
        {"wallet_after", snapshot.add_number(0)},
    });
    record_economic_event(world, region, event);
    event.kind = "wallet_transfer_out";
    event.recipient.reset();
    event.payer = actor;
    record_economic_event(world, region, event);
}
}
