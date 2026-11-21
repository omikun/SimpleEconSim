#pragma once
#include "bank_settlement.hpp"
#include <map>
#include <optional>
#include <string>
#include <unordered_map>

namespace coc {
struct FundedSales { double units, budget; };
// Recent local spot purchases retained for market demand and credit outlooks.
class MarketSales {
public:
    explicit MarketSales(const World& world);
    void refresh(const World& world, uint64_t turn);
    FundedSales funded(const World& world, const BankSettlement& banks, Row region,
                       Row seller, std::string_view good, uint64_t turn, double price) const;
private:
    struct Sale { uint64_t turn; std::optional<uint64_t> buyer; std::string good; double quantity; };
    using BuyerSales = std::unordered_map<uint64_t, double>;
    struct RegionSales {
        std::vector<Sale> rows;
        std::unordered_map<std::string, std::map<uint64_t, BuyerSales>> by_good_turn;
    };
    std::vector<RegionSales> regions;
    std::vector<uint32_t> economic_event_counts, native_sale_counts;
    void append(Row region, Sale sale);
    void rebuild_index(Row region);
};
}
