#pragma once
#include "world.hpp"
#include "trace_writer.hpp"

namespace coc {
// Operating income and costs are separate, as in the Python account reducer.
class MarketResults {
public:
    explicit MarketResults(const World& world);
    void begin();
    void sale(const World& world, Row buyer, Row seller, double buyer_payment, double seller_receipt,
              bool charge_buyer = false, bool imported = false);
    void public_income(Row seller, double receipt);
    void interest(Row actor, double amount);
    std::pair<bool, double> recent(Row actor) const;
    void seal(World& world, Row region, uint64_t turn, RecordWriter* evidence = nullptr);
private:
    std::vector<double> income, costs;
    std::vector<uint8_t> company;
    std::vector<std::vector<std::pair<uint64_t, double>>> history;
};
}
