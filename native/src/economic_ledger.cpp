#include "economic_ledger.hpp"
#include <algorithm>
#include <stdexcept>
#include <string>

namespace coc {
namespace {
constexpr uint32_t history_limit = 2000;

int64_t turn_of(const World& world, Row value, int64_t fallback) {
    return value == missing || world.source.is_null(value) ? fallback :
        static_cast<int64_t>(world.source.numeric(value));
}

void prune(World& world, Row entries, int64_t active_turn) {
    uint32_t count = world.source.nodes[entries].count;
    if (count <= history_limit) return;
    uint32_t cutoff = count - history_limit;
    std::vector<Row> keep;
    for (uint32_t i = 0; i < cutoff; ++i) {
        Row event = world.source.child(entries, i);
        if (turn_of(world, world.dictionary_find(event, "turn"), active_turn) >= active_turn)
            keep.push_back(event);
    }
    if (keep.size() == cutoff) return;
    keep.reserve(keep.size() + history_limit);
    for (uint32_t i = cutoff; i < count; ++i) keep.push_back(world.source.child(entries, i));
    world.source.replace_children(entries, keep);
}
}

Row economic_event_detail(World& world,
                          std::initializer_list<std::pair<std::string_view, Row>> fields) {
    std::vector<std::pair<Row, Row>> values;
    values.reserve(fields.size());
    for (auto [key, value] : fields) {
        Row name = world.source.add_text(key);
        values.emplace_back(name, value == missing ? world.source.add_null() : value);
    }
    return world.new_dictionary(values);
}

uint64_t record_economic_event(World& world, Row region, const EconomicEvent& event) {
    auto& snapshot = world.source;
    Row id_row = world.attribute(region, "_next_economic_event_id");
    uint64_t id = id_row == missing ? 1 : snapshot.integer(id_row);
    if (id >= INT64_MAX) throw std::runtime_error("Economic event sequence exhausted");
    Row kind = snapshot.add_text(event.kind);
    Row last_turn = world.attribute(region, "_last_turn");
    int64_t turn = event.turn ? static_cast<int64_t>(*event.turn) : turn_of(world, last_turn, 0);
    int64_t active_turn = std::max({turn, turn_of(world, last_turn, turn),
        turn_of(world, world.attribute(region, "_economic_opening_turn"), turn)});
    Row currency = event.currency;
    if (currency == missing || snapshot.is_null(currency) || snapshot.string(currency).empty())
        currency = world.attribute(region, "home_currency");
    auto actor_id = [&](std::optional<uint64_t> actor) {
        return actor ? snapshot.add_integer(*actor) : missing;
    };
    Row row = economic_event_detail(world, {
        {"id", snapshot.add_integer(id)}, {"turn", snapshot.add_integer(turn)},
        {"tile", snapshot.add_text(world.region_name_of(region))}, {"kind", kind},
        {"payer_id", actor_id(event.payer)}, {"recipient_id", actor_id(event.recipient)},
        {"good", event.good}, {"quantity", snapshot.add_number(event.quantity)},
        {"amount", snapshot.add_number(event.amount)}, {"debt_credit", snapshot.add_number(event.debt_credit)},
        {"asset_id", event.asset}, {"source_id", event.source}, {"currency", currency},
        {"detail", event.detail == missing ? world.new_dictionary() : event.detail},
    });
    Row list = world.attribute(region, "economic_events");
    if (list == missing || snapshot.is_null(list)) {
        list = world.new_list({});
        world.set_attribute(region, "economic_events", list);
    }
    Row entries = snapshot.field(world.resolve(list), "items");
    snapshot.append_child(entries, row);
    world.set_attribute(region, "_next_economic_event_id", snapshot.add_integer(id + 1));
    prune(world, entries, active_turn);
    return id;
}

uint64_t record_cash_transfer_event(World& world, Row region, std::string_view kind,
                                    uint64_t turn, uint64_t payer, uint64_t recipient,
                                    double amount, Row detail) {
    EconomicEvent event{};
    event.kind = kind;
    event.turn = turn;
    event.payer = payer;
    event.recipient = recipient;
    event.amount = amount;
    event.detail = detail;
    const std::string source = "public-benefit:" + std::string(world.region_name_of(region))
        + ":" + std::to_string(turn) + ":" + std::string(kind) + ":"
        + std::to_string(payer) + ":" + std::to_string(recipient);
    event.source = world.source.add_text(source);
    return record_economic_event(world, region, event);
}
}
