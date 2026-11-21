#pragma once
#include "bank_settlement.hpp"
#include <limits>

namespace coc {
class Wealth {
public:
    Wealth(World& world, const BankSettlement& banks);
    void append_actor(const World& world, Row actor);
    double value(World& world, const BankSettlement& banks, Row actor);
    void clear_region(const World& world, Row region);
    void refresh_loan_principles(const World& world, Row region);
    std::vector<double> cached;
private:
    std::vector<double> prices, loan_principles;
    const BankSettlement& banks;
};
}
