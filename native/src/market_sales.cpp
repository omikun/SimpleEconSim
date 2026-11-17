#include "market_sales.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <unordered_map>

namespace coc {
MarketSales::MarketSales(const World& world) : regions(world.regions.objects.size()) {
    for (Row region = 0; region < regions.size(); ++region) {
        Row tile = world.regions.objects[region];
        for (auto field : {"economic_events", "native_market_sales"}) {
            bool native = std::string_view(field) == "native_market_sales";
            Row list = world.attribute(tile, field);
            if (list == missing || world.source.is_null(list)) continue;
            Row items = world.source.field(world.resolve(list), "items");
            for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
                Row entry = world.source.child(items, i);
                if (!native) {
                    Row kind = world.dictionary_find(entry, "kind");
                    if (kind == missing || world.source.string(kind) != "spot_sale") continue;
                }
                Row buyer = world.dictionary_find(entry, native ? "buyer" : "payer_id");
                Row good = world.dictionary_find(entry, "good"), at = world.dictionary_find(entry, "turn");
                Row qty = world.dictionary_find(entry, "quantity");
                if (buyer == missing || world.source.is_null(buyer) || good == missing || world.source.is_null(good) ||
                    at == missing || qty == missing || world.source.numeric(at) < 0) continue;
                regions[region].push_back({world.source.integer(at), world.source.integer(buyer),
                    std::string(world.source.string(good)), world.source.numeric(qty), native});
            }
        }
    }
}
void MarketSales::record(Row region, uint64_t turn, std::string_view good, uint64_t buyer, double quantity) {
    regions.at(region).push_back({turn, buyer, std::string(good), quantity, true});
}
FundedSales MarketSales::funded(const World& world, const BankSettlement& banks, Row region,
                                Row seller, std::string_view good, uint64_t turn, double price) const {
    const auto& sales = regions.at(region);
    uint64_t latest = 0;
    bool found = false;
    for (const auto& sale : sales) if (sale.good == good && sale.turn < turn && turn - sale.turn <= 4 &&
                                      (!found || sale.turn > latest)) { latest = sale.turn; found = true; }
    if (!found) return {0, 0};
    std::unordered_map<uint64_t, double> quantities;
    for (const auto& sale : sales)
        if (sale.good == good && sale.turn == latest) quantities[sale.buyer] += sale.quantity;
    OrderedArithmetic units, budget;
    Row bank = world.regions.banks[region];
    // IDs are integer keys in Python's order-independent buyer set; the
    // aggregation is deterministic in actor order and uses ordered summation.
    for (Row actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
        auto found_buyer = quantities.find(world.actors.ids[actor]);
        if (actor == seller || !world.actors.alive[actor] || found_buyer == quantities.end() || found_buyer->second <= 0) continue;
        double cash = std::max(0.0, world.actors.cash[actor]) + banks.accessible_deposits(bank, world.actors.objects[actor]);
        budget.add(std::max(0.0, cash), true);
        if (price > 0) units.add(std::min(found_buyer->second, std::max(0.0, cash) / price), true);
    }
    return {units.value(), budget.value()};
}
void MarketSales::save(World& world, uint64_t turn) {
    for (Row region = 0; region < regions.size(); ++region) {
        auto& sales = regions[region];
        sales.erase(std::remove_if(sales.begin(), sales.end(), [&](const auto& row) {
            return row.turn < turn && turn - row.turn > 4;
        }), sales.end());
        std::vector<Row> rows;
        for (const auto& sale : sales) if (sale.native) {
            Row item = world.new_dictionary();
            world.dictionary_put(item, "turn", world.source.add_integer(sale.turn));
            world.dictionary_put(item, "buyer", world.source.add_integer(sale.buyer));
            world.dictionary_put(item, "good", world.source.add_text(sale.good));
            world.dictionary_put(item, "quantity", world.source.add_number(sale.quantity));
            rows.push_back(item);
        }
        if (!rows.empty() || world.attribute(world.regions.objects[region], "native_market_sales") != missing)
            world.set_attribute(world.regions.objects[region], "native_market_sales", world.new_list(rows));
    }
}
}
