#include "market_sales.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <tuple>
#include <unordered_map>

namespace coc {
MarketSales::MarketSales(const World& world) : regions(world.regions.objects.size()),
    economic_event_counts(regions.size()), native_sale_counts(regions.size()) {
    refresh(world, world.source.integer(world.source.field(world.source.root, "turn")));
}
void MarketSales::refresh(const World& world, uint64_t turn) {
    for (Row region = 0; region < regions.size(); ++region) {
        Row tile = world.regions.objects[region];
        Row economic = world.attribute(tile, "economic_events");
        Row native_sales = world.attribute(tile, "native_market_sales");
        auto row_count = [&](Row list) -> uint32_t {
            if (list == missing || world.source.is_null(list)) return 0;
            Row items = world.source.field(world.resolve(list), "items");
            return world.source.nodes[items].count;
        };
        const uint32_t economic_count = row_count(economic);
        const uint32_t native_count = row_count(native_sales);
        // A replaced or truncated journal invalidates the row cursors.
        if (economic_count < economic_event_counts[region] || native_count < native_sale_counts[region]) {
            regions[region].rows.clear();
            regions[region].by_good_turn.clear();
            economic_event_counts[region] = 0;
            native_sale_counts[region] = 0;
        }
        // Earlier native checkpoints stored purchases in a separate list. Seed
        // from both event formats once, then visit only rows appended since the
        // previous refresh.
        for (auto [field, native, begin, end] : {
                std::tuple{"economic_events", false, economic_event_counts[region], economic_count},
                std::tuple{"native_market_sales", true, native_sale_counts[region], native_count}}) {
            Row list = world.attribute(tile, field);
            if (list == missing || world.source.is_null(list)) continue;
            Row items = world.source.field(world.resolve(list), "items");
            for (uint32_t i = begin; i < end; ++i) {
                Row entry = world.source.child(items, i);
                if (!native) {
                    Row kind = world.dictionary_find(entry, "kind");
                    if (kind == missing || world.source.string(kind) != "spot_sale") continue;
                }
                Row buyer = world.dictionary_find(entry, native ? "buyer" : "payer_id");
                Row good = world.dictionary_find(entry, "good"), at = world.dictionary_find(entry, "turn");
                Row qty = world.dictionary_find(entry, "quantity");
                if (good == missing || world.source.is_null(good) || at == missing || qty == missing ||
                    world.source.numeric(at) < 0) continue;
                uint64_t sale_turn = world.source.integer(at);
                if (sale_turn < turn && turn - sale_turn >= 4) continue;
                std::optional<uint64_t> buyer_id;
                if (buyer != missing && !world.source.is_null(buyer)) buyer_id = world.source.integer(buyer);
                append(region, {sale_turn, buyer_id, std::string(world.source.string(good)),
                                world.source.numeric(qty)});
            }
        }
        economic_event_counts[region] = economic_count;
        native_sale_counts[region] = native_count;
        auto& sales = regions[region].rows;
        const size_t previous_size = sales.size();
        sales.erase(std::remove_if(sales.begin(), sales.end(), [&](const Sale& sale) {
            return sale.turn < turn && turn - sale.turn >= 4;
        }), sales.end());
        if (sales.size() != previous_size) rebuild_index(region);
    }
}
void MarketSales::append(Row region, Sale sale) {
    auto& state = regions.at(region);
    state.rows.push_back(sale);
    auto& buyers = state.by_good_turn[sale.good][sale.turn];
    if (sale.buyer) buyers[*sale.buyer] += sale.quantity;
}
void MarketSales::rebuild_index(Row region) {
    auto& state = regions.at(region);
    state.by_good_turn.clear();
    for (const Sale& sale : state.rows) {
        auto& buyers = state.by_good_turn[sale.good][sale.turn];
        if (sale.buyer) buyers[*sale.buyer] += sale.quantity;
    }
}
FundedSales MarketSales::funded(const World& world, const BankSettlement& banks, Row region,
                                Row seller, std::string_view good, uint64_t turn, double price) const {
    if (turn == 0) return {0, 0};
    const auto& indexed = regions.at(region).by_good_turn;
    auto by_good = indexed.find(std::string(good));
    if (by_good == indexed.end()) return {0, 0};
    auto latest = by_good->second.upper_bound(turn - 1);
    if (latest == by_good->second.begin()) return {0, 0};
    --latest;
    if (turn - latest->first > 4) return {0, 0};
    const auto& quantities = latest->second;
    OrderedArithmetic units, budget;
    Row bank = world.regions.banks[region];
    // IDs are integer keys in Python's order-independent buyer set; the
    // aggregation is deterministic in actor order and uses ordered summation.
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        auto found_buyer = quantities.find(world.actors.ids[actor]);
        if (actor == seller || !world.actors.alive[actor] || found_buyer == quantities.end() || found_buyer->second <= 0) continue;
        double cash = std::max(0.0, world.actors.cash[actor]) + banks.accessible_deposits(bank, world.actors.objects[actor]);
        budget.add(std::max(0.0, cash), true);
        if (price > 0) units.add(std::min(found_buyer->second, std::max(0.0, cash) / price), true);
    }
    return {units.value(), budget.value()};
}
}
