#pragma once
#include "world.hpp"

namespace coc {
struct InterestPayment { uint32_t bank; uint64_t actor_id; double amount; };
class BankSettlement {
public:
    explicit BankSettlement(World& world);
    const std::vector<InterestPayment>& pay_interest(World& world);
    void save(World& world) const;
private:
    struct Deposit { Row cash_cell, actor_row; uint64_t actor_id; double balance, cash; };
    struct Bank {
        Row object;
        std::vector<Row> members;
        std::vector<Deposit> deposits;
        double capital, total_deposits, base_rate, rate, earned_interest, loan_interest;
    };
    std::vector<Bank> banks;
    std::vector<InterestPayment> payments;
};
}
