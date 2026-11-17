#pragma once
#include "bank_settlement.hpp"
#include <string>

namespace coc {
struct FundedSales { double units, budget; };
// Recent local spot purchases retained for market demand and credit outlooks.
class MarketSales {
public:
    explicit MarketSales(const World& world);
    void record(Row region, uint64_t turn, std::string_view good, uint64_t buyer, double quantity);
    FundedSales funded(const World& world, const BankSettlement& banks, Row region,
                       Row seller, std::string_view good, uint64_t turn, double price) const;
    void save(World& world, uint64_t turn);
private:
    struct Sale { uint64_t turn, buyer; std::string good; double quantity; bool native; };
    std::vector<std::vector<Sale>> regions;
};
}
