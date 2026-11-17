#pragma once
#include "world.hpp"
#include "funds.hpp"

namespace coc {
struct InterestPayment { uint32_t bank; uint64_t actor_id; double amount; };
class BankSettlement {
public:
    BankSettlement(World& world, Funds& funds);
    const std::vector<InterestPayment>& pay_interest(World& world);
    const std::vector<InterestPayment>& pay_interest(World& world, Row bank, const std::vector<Row>& members);
    void save(World& world) const;
    double deposit_balance(Row bank, Row object) const;
    double liquid_cash(World& world, Row bank, Row object);
    void change_cash(World& world, Row bank, Row object, double delta);
    double withdraw(World& world, Row bank, Row object, double amount);
    void deposit(World& world, Row bank, Row object, double amount);
    double equity(Row bank) const;
private:
    struct Deposit { Row account, object; uint64_t actor_id; double balance; };
    struct Bank {
        Row object;
        bool frozen;
        double withdrawal_cap;
        std::vector<Row> members;
        std::vector<Deposit> deposits;
        double capital, total_deposits, base_rate, rate, earned_interest, loan_interest, liabilities;
    };
    Funds& funds;
    std::vector<Bank> banks;
    Deposit& account(World& world, Row bank, Row object);
    std::vector<InterestPayment> payments;
    void settle_interest(World& world, Row bank, const std::vector<Row>& members);
};
}
