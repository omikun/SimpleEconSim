#include "cash_obligations.hpp"
#include "economic_ledger.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace coc {
namespace {
Row field(const World& world, Row object, std::string_view key) {
    return world.dictionary_find(object, key);
}
double number(const World& world, Row object, std::string_view key, double fallback = 0) {
    Row value = field(world, object, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
std::string text(const World& world, Row object, std::string_view key, std::string fallback = {}) {
    Row value = field(world, object, key);
    return value == missing || world.source.is_null(value)
        ? std::move(fallback) : std::string(world.source.string(world.resolve(value)));
}
bool disabled_origin(std::string_view origin) {
    // These two feature gates have not yet been wired into the native profile.
    return origin == "rent" || origin == "advance";
}
double round_cents(double value) {
    return std::round(value * 100.0) / 100.0;
}
}

CashObligations::CashObligations(World& world)
    : region_claims(world.regions.objects.size()), debtor_claims(world.actors.ids.size()) {
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row book = world.attribute(world.regions.objects[region], "cash_obligations");
        if (book == missing || world.source.is_null(book)) continue;
        Row entries = world.source.field(world.resolve(book), "items");
        auto& rows = region_claims[region];
        rows.reserve(world.source.nodes[entries].count);
        for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
            Row object = world.resolve(world.source.child(entries, i));
            Claim claim;
            claim.object = object;
            claim.region = region;
            claim.id = world.source.integer(field(world, object, "id"));
            claim.debtor_id = world.source.integer(field(world, object, "debtor_id"));
            claim.creditor_id = world.source.integer(field(world, object, "creditor_id"));
            claim.due_turn = static_cast<uint64_t>(number(world, object, "due_turn"));
            claim.last_accrued_turn = static_cast<int64_t>(number(world, object, "last_accrued_turn", -1));
            claim.last_settled_turn = static_cast<int64_t>(number(world, object, "last_settled_turn", -1));
            claim.balance = number(world, object, "balance");
            claim.interest_rate = number(world, object, "interest_rate");
            claim.origin = text(world, object, "origin");
            claim.status = text(world, object, "status", "active");
            claim.debtor = world.actor_row(world.actor_object(claim.debtor_id));
            claim.creditor = world.actor_row(world.actor_object(claim.creditor_id));
            rows.push_back(claims.size());
            if (claim.debtor != missing && claim.debtor < debtor_claims.size() &&
                    world.actors.regions[claim.debtor] == region)
                debtor_claims[claim.debtor].push_back(claims.size());
            claims.push_back(std::move(claim));
        }
        std::stable_sort(rows.begin(), rows.end(), [&](Row left, Row right) {
            return claims[left].id < claims[right].id;
        });
    }
}

double CashObligations::due_cash(Row actor, uint64_t turn) const {
    if (actor >= debtor_claims.size()) return 0;
    double total = 0;
    for (Row row : debtor_claims[actor]) {
        const auto& claim = claims[row];
        if (disabled_origin(claim.origin) || claim.status != "active" || claim.due_turn > turn) continue;
        total += claim.balance * (claim.last_accrued_turn < static_cast<int64_t>(turn)
            ? 1.0 + claim.interest_rate : 1.0);
    }
    return total;
}

void CashObligations::settle_region(World& world, Row region, uint64_t turn, RecordWriter* evidence) {
    if (region >= region_claims.size()) throw std::out_of_range("Invalid obligation region");
    auto& source = world.source;
    auto& rows = region_claims[region];
    std::vector<Row> events;
    for (Row row : rows) {
        auto& claim = claims[row];
        if (disabled_origin(claim.origin) || claim.status != "active" || claim.due_turn > turn) continue;
        if (claim.last_accrued_turn < static_cast<int64_t>(turn)) {
            claim.balance *= 1.0 + claim.interest_rate;
            claim.last_accrued_turn = static_cast<int64_t>(turn);
            source.set_number(world.dictionary(claim.object, "balance"), claim.balance);
            source.set_integer(world.dictionary(claim.object, "last_accrued_turn"), static_cast<int64_t>(turn));
        }
        if (claim.last_settled_turn == static_cast<int64_t>(turn)) continue;
        Row debtor = claim.debtor, creditor = claim.creditor;
        if (debtor == missing || creditor == missing || world.actors.regions[debtor] != region ||
                world.actors.regions[creditor] != region || !world.actors.alive[debtor] ||
                !world.actors.alive[creditor]) continue;
        const double debtor_cash_before = world.actors.cash[debtor];
        const double paid = std::min(std::max(0.0, debtor_cash_before), std::max(0.0, claim.balance));
        if (paid > 0) {
            world.change_actor_cash(debtor, -paid);
            world.change_actor_cash(creditor, paid);
            claim.balance = std::max(0.0, claim.balance - paid);
        }
        claim.last_settled_turn = static_cast<int64_t>(turn);
        if (claim.balance <= 1e-9) {
            claim.balance = 0;
            claim.status = "paid";
            world.set_attribute(claim.object, "status", source.add_text(claim.status));
        }
        source.set_number(world.dictionary(claim.object, "balance"), claim.balance);
        source.set_integer(world.dictionary(claim.object, "last_settled_turn"), static_cast<int64_t>(turn));
        Row detail = economic_event_detail(world, {{"origin", source.add_text(claim.origin)},
                                                   {"balance_after", source.add_number(claim.balance)}});
        if (paid > 0) {
            EconomicEvent payment{};
            payment.kind = (claim.origin == "rent" || claim.origin == "cash_tax")
                ? std::string_view(claim.origin) : std::string_view("obligation_payment");
            payment.turn = turn;
            payment.payer = claim.debtor_id;
            payment.recipient = claim.creditor_id;
            payment.amount = paid;
            payment.asset = source.add_integer(static_cast<int64_t>(claim.id));
            payment.currency = world.attribute(world.regions.objects[region], "home_currency");
            payment.detail = detail;
            record_economic_event(world, world.regions.objects[region], payment);
        }
        Row event = economic_event_detail(world, {
            {"id", source.add_integer(static_cast<int64_t>(claim.id))},
            {"debtor_id", source.add_integer(static_cast<int64_t>(claim.debtor_id))},
            {"creditor_id", source.add_integer(static_cast<int64_t>(claim.creditor_id))},
            {"origin", source.add_text(claim.origin)}, {"turn", source.add_integer(static_cast<int64_t>(turn))},
            {"paid", source.add_number(round_cents(paid))}, {"balance", source.add_number(round_cents(claim.balance))},
        });
        events.push_back(event);
        if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"cash_obligation_settlement\",\"obligation_id\":"
                               << claim.id << ",\"debtor_id\":" << claim.debtor_id << ",\"creditor_id\":"
                               << claim.creditor_id << ",\"paid\":" << paid << ",\"balance\":" << claim.balance << "}\n";
    }
    Row list = world.attribute(world.regions.objects[region], "obligation_events");
    if (list == missing || source.is_null(list)) {
        list = world.new_list({});
        world.set_attribute(world.regions.objects[region], "obligation_events", list);
    }
    Row entries = source.field(world.resolve(list), "items");
    for (Row event : events) source.append_child(entries, event);
    if (source.nodes[entries].count > 500) {
        const uint32_t first = source.nodes[entries].count - 500;
        std::vector<Row> keep;
        keep.reserve(500);
        for (uint32_t i = first; i < source.nodes[entries].count; ++i) keep.push_back(source.child(entries, i));
        source.replace_children(entries, keep);
    }
}
}
