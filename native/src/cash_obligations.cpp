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
            Row collateral = field(world, object, "collateral_plot_id");
            if (collateral != missing && !world.source.is_null(collateral))
                claim.collateral_plot_id = text(world, object, "collateral_plot_id");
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

Row CashObligations::assess(World& world, Row region, uint64_t debtor_id, uint64_t creditor_id,
                            std::string origin, double amount, uint64_t due_turn,
                            double interest_rate, std::optional<std::string> collateral_plot_id,
                            RecordWriter* evidence) {
    if (region >= region_claims.size()) throw std::out_of_range("Invalid obligation region");
    if (disabled_origin(origin)) return missing;
    amount = std::max(0.0, amount);
    interest_rate = std::max(0.0, interest_rate);
    if (amount <= 0 || debtor_id == creditor_id) return missing;
    auto& rows = region_claims[region];
    for (Row row : rows) {
        const auto& claim = claims[row];
        if (claim.status == "active" && claim.debtor_id == debtor_id &&
                claim.creditor_id == creditor_id && claim.origin == origin &&
                claim.due_turn == due_turn && claim.collateral_plot_id == collateral_plot_id)
            return claim.object;
    }
    auto& source = world.source;
    Row region_object = world.regions.objects[region];
    Row next_id = world.attribute(region_object, "_next_obligation_id");
    uint64_t maximum_next_id = 1;
    for (Row row : rows) maximum_next_id = std::max(maximum_next_id, claims[row].id + 1);
    const uint64_t id = next_id == missing || source.is_null(next_id)
        ? maximum_next_id : source.integer(next_id);
    if (id >= uint64_t(INT64_MAX)) throw std::runtime_error("Obligation ID sequence exhausted");
    if (due_turn >= uint64_t(INT64_MAX)) throw std::runtime_error("Obligation due turn exceeds supported clock");
    Row fields = source.add_collection('o', {});
    source.put(fields, "id", source.add_integer(static_cast<int64_t>(id)));
    source.put(fields, "debtor_id", source.add_integer(static_cast<int64_t>(debtor_id)));
    source.put(fields, "creditor_id", source.add_integer(static_cast<int64_t>(creditor_id)));
    source.put(fields, "origin", source.add_text(origin));
    source.put(fields, "original_principal", source.add_number(amount));
    source.put(fields, "balance", source.add_number(amount));
    source.put(fields, "interest_rate", source.add_number(interest_rate));
    source.put(fields, "due_turn", source.add_integer(static_cast<int64_t>(due_turn)));
    source.put(fields, "collateral_plot_id", collateral_plot_id
        ? source.add_text(*collateral_plot_id) : source.add_null());
    source.put(fields, "status", source.add_text("active"));
    source.put(fields, "last_accrued_turn", source.add_integer(-1));
    source.put(fields, "last_settled_turn", source.add_integer(-1));
    Row object = world.resolve(world.new_instance("labor_institutions.CashObligation", fields));
    Row book = world.attribute(region_object, "cash_obligations");
    if (book == missing || source.is_null(book)) {
        book = world.new_list({});
        world.set_attribute(region_object, "cash_obligations", book);
    }
    source.append_child(source.field(world.resolve(book), "items"), object);
    world.set_attribute(region_object, "_next_obligation_id", source.add_integer(static_cast<int64_t>(id + 1)));
    Claim claim;
    claim.object = object;
    claim.region = region;
    claim.id = id;
    claim.debtor_id = debtor_id;
    claim.creditor_id = creditor_id;
    claim.due_turn = due_turn;
    claim.balance = amount;
    claim.interest_rate = interest_rate;
    claim.origin = std::move(origin);
    claim.status = "active";
    claim.collateral_plot_id = std::move(collateral_plot_id);
    claim.debtor = world.actor_row(world.actor_object(debtor_id));
    claim.creditor = world.actor_row(world.actor_object(creditor_id));
    const Row row = claims.size();
    claims.push_back(std::move(claim));
    rows.push_back(row);
    if (claims.back().debtor != missing && claims.back().debtor < debtor_claims.size() &&
            world.actors.regions[claims.back().debtor] == region)
        debtor_claims[claims.back().debtor].push_back(row);
    if (evidence) *evidence << "{\"turn\":" << world.turn << ",\"kind\":\"cash_obligation_assessed\",\"obligation_id\":"
                           << id << ",\"debtor_id\":" << debtor_id << ",\"creditor_id\":"
                           << creditor_id << ",\"amount\":" << amount << "}\n";
    return object;
}

bool CashObligations::cancel(World& world, Row region, uint64_t obligation_id, uint64_t turn,
                             RecordWriter* evidence) {
    if (region >= region_claims.size()) throw std::out_of_range("Invalid obligation region");
    auto& source = world.source;
    for (Row row : region_claims[region]) {
        auto& claim = claims[row];
        if (claim.id != obligation_id || claim.status != "active") continue;
        const double balance_before = claim.balance;
        if (balance_before > 0) {
            EconomicEvent writeoff{};
            writeoff.kind = "cash_obligation_writeoff";
            writeoff.turn = turn;
            writeoff.payer = claim.debtor_id;
            writeoff.recipient = claim.creditor_id;
            writeoff.amount = balance_before;
            writeoff.asset = source.add_integer(static_cast<int64_t>(claim.id));
            writeoff.detail = economic_event_detail(world, {
                {"origin", source.add_text(claim.origin)},
                {"due_turn", source.add_integer(static_cast<int64_t>(claim.due_turn))},
                {"balance_before", source.add_number(balance_before)},
                {"balance_after", source.add_number(0)},
                {"collateral_plot_id", claim.collateral_plot_id
                    ? source.add_text(*claim.collateral_plot_id) : source.add_null()},
            });
            record_economic_event(world, world.regions.objects[region], writeoff);
        }
        claim.balance = 0;
        claim.status = "canceled";
        source.set_number(world.dictionary(claim.object, "balance"), 0);
        world.set_attribute(claim.object, "status", source.add_text("canceled"));
        if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"cash_obligation_cancelled\",\"obligation_id\":"
                               << claim.id << ",\"balance_before\":" << balance_before << "}\n";
        return true;
    }
    return false;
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
