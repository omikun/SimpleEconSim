#pragma once
#include "bank_settlement.hpp"
#include <optional>
#include <string>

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
    std::vector<std::vector<Sale>> regions;
    std::vector<uint32_t> economic_event_counts, native_sale_counts;
};
}
