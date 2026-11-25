#include "wage_claims.hpp"
#include <algorithm>
#include <charconv>

namespace coc::wage_claims {
double detail_number(World& world, Row row, std::string_view name, double fallback) {
    Row value = world.dictionary_find(row, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
bool key_matches_id(World& world, Row key, uint64_t id) {
    auto& source = world.source;
    if (source.nodes[key].tag == 'i' || source.nodes[key].tag == 'd')
        return source.numeric(key) == double(id);
    if (source.nodes[key].tag != 's') return false;
    const auto value = source.string(key);
    uint64_t parsed = 0;
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    return error == std::errc{} && end == value.data() + value.size() && parsed == id;
}
Row ensure_map(World& world, Row object, std::string_view field) {
    Row value = world.attribute(object, field);
    if (value == missing || world.source.is_null(value)) {
        value = world.new_dictionary();
        world.set_attribute(object, field, value);
    }
    return world.resolve(value);
}
Row find_value(World& world, Row map, uint64_t id) {
    auto& source = world.source;
    Row items = source.field(world.resolve(map), "items");
    for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
        Row pair = source.child(items, i);
        if (key_matches_id(world, source.child(pair, 0), id)) return source.child(pair, 1);
    }
    return missing;
}
void set_value(World& world, Row map, uint64_t id, Row value, bool erase) {
    auto& source = world.source;
    map = world.resolve(map);
    Row items = source.field(map, "items");
    Row ordered = source.field(map, "insertion_keys");
    std::vector<Row> kept_items, kept_keys;
    bool found = false;
    for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
        Row pair = source.child(items, i);
        Row key = source.child(pair, 0);
        if (key_matches_id(world, key, id)) {
            if (!found && !erase) kept_items.push_back(source.add_collection('l', {key, value}));
            found = true;
        } else kept_items.push_back(pair);
    }
    for (uint32_t i = 0; i < source.nodes[ordered].count; ++i) {
        Row key = source.child(ordered, i);
        if (!key_matches_id(world, key, id)) kept_keys.push_back(key);
    }
    if (!found && !erase) {
        Row key = source.add_integer(int64_t(id));
        kept_items.push_back(source.add_collection('l', {key, value}));
        kept_keys.push_back(key);
    }
    source.replace_children(items, kept_items);
    source.replace_children(ordered, kept_keys);
}
void set_creditor(World& world, Row actor, uint64_t firm_id, Row firm, bool has_claim) {
    Row current = world.attribute(actor, "wage_claim_creditors");
    if (!has_claim && (current == missing || world.source.is_null(current))) return;
    Row creditors = ensure_map(world, actor, "wage_claim_creditors");
    set_value(world, creditors, firm_id, world.reference(firm), !has_claim);
}
void reduce_details(World& world, Row firm, uint64_t worker_id,
                                   double amount, std::string_view detail_field) {
    Row liabilities = world.attribute(firm, "wage_liabilities");
    if (liabilities == missing || world.source.is_null(liabilities)) {
        liabilities = world.new_list({});
        world.set_attribute(firm, "wage_liabilities", liabilities);
    }
    Row items = world.source.field(world.resolve(liabilities), "items");
    std::vector<std::pair<int64_t, Row>> matching;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row row = world.source.child(items, i);
        Row worker = world.dictionary_find(row, "worker_id");
        Row status = world.dictionary_find(row, "status");
        if (worker == missing || world.source.is_null(worker)
                || world.source.integer(worker) != worker_id) continue;
        const std::string_view state = status == missing || world.source.is_null(status)
            ? "unpaid" : world.source.string(status);
        if (state == "paid" || state == "settled" || state == "written_off"
                || state == "forgiven" || state == "cancelled" || state == "inherited") continue;
        Row turn = world.dictionary_find(row, "turn");
        matching.emplace_back(turn == missing || world.source.is_null(turn)
                                  ? 0 : world.source.integer(turn), row);
    }
    std::stable_sort(matching.begin(), matching.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    double remaining = std::max(0.0, amount);
    for (const auto& [_, row] : matching) {
        const double original = std::max(0.0, detail_number(world, row, "amount"));
        const double paid = std::max(0.0, detail_number(world, row, "paid_amount"));
        const double written = std::max(0.0, detail_number(world, row, "written_off_amount"));
        const double inherited = std::max(0.0, detail_number(world, row, "inherited_amount"));
        const double outstanding = std::max(0.0, original - paid - written - inherited);
        const double applied = std::min(remaining, outstanding);
        if (applied <= 0) continue;
        world.dictionary_put(row, detail_field,
            world.source.add_number(std::max(0.0, detail_number(world, row, detail_field)) + applied));
        const double consumed = paid + written + inherited + applied;
        const char* next_status = "partial";
        if (consumed + 1e-9 >= original) {
            const bool inherited_claim = inherited > 0 || detail_field == "inherited_amount";
            const bool written_off = written > 0 || detail_field == "written_off_amount";
            next_status = inherited_claim ? "inherited" : written_off ? "written_off" : "paid";
        }
        world.dictionary_put(row, "status", world.source.add_text(next_status));
        remaining -= applied;
        if (remaining <= 1e-9) break;
    }
    const uint32_t count = world.source.nodes[items].count;
    if (count > 500) {
        std::vector<Row> retained;
        retained.reserve(500);
        for (uint32_t i = count - 500; i < count; ++i) retained.push_back(world.source.child(items, i));
        world.source.replace_children(items, retained);
    }
}
}
