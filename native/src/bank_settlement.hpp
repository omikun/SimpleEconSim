#pragma once
#include "world.hpp"
#include "funds.hpp"
#include <unordered_map>
#include <unordered_set>

namespace coc {
struct InterestPayment { uint32_t bank; uint64_t actor_id; double amount; };
struct BankPosting {
    Row region = missing;
    uint64_t turn = 0;
    std::string_view reason;
};
class BankSettlement {
public:
    BankSettlement(World& world, Funds& funds);
    Row register_frontier_bank(World& world, Row bank_object, Row region,
                               const std::vector<Row>& members);
    const std::vector<InterestPayment>& pay_interest(World& world);
    const std::vector<InterestPayment>& pay_interest(World& world, Row bank, const std::vector<Row>& members,
                                                     BankPosting posting = {});
    void save(World& world);
    double deposit_balance(Row bank, Row object) const;
    double migration_available_deposit(Row bank, Row object) const;
    double accessible_deposits(Row bank, Row object) const;
    double liquid_cash(World& world, Row bank, Row object);
    void change_cash(World& world, Row bank, Row object, double delta);
    double withdraw(World& world, Row bank, Row object, double amount, BankPosting posting = {});
    void deposit(World& world, Row bank, Row object, double amount, BankPosting posting = {});
    double transfer_deposit(World& world, Row bank, Row from, Row to, double amount,
                            BankPosting posting = {});
    void relocate_member(Row actor, Row source_bank, Row destination_bank);
    void forget_depositor(World& world, Row object);
    double equity(Row bank) const;
    void subscribe_capital(Row bank, double amount);
    double loan_rate(Row bank) const;
    bool is_frozen(Row bank) const;
    void macro_snapshot(Row bank, double& capital, double& liabilities, double& deposits) const;
    double lending_capacity(Row bank, double withdrawal = 0) const;
    double issue_loan(World& world, Row bank, Row borrower, double requested,
                      double policy_limit, uint64_t turn, Row region = missing);
    double loan_due(World& world, Row borrower) const;
    double loan_interest_due(World& world, Row borrower) const;
    double loan_principal(Row borrower) const;
    double repay_loans(World& world, Row bank, Row borrower, double* interest_paid = nullptr,
                       Row region = missing, uint64_t turn = 0);
    double settle_estate_debt(World& world, Row local_bank, Row borrower,
                              const std::vector<Row>& heirs, Row region, uint64_t turn);
    double service_public_debt(World& world, Row bank, Row borrower, Row region, uint64_t turn);
private:
    struct Deposit { Row account, object, value_cell; uint64_t actor_id; double balance; bool dirty = false; bool active = true; };
    struct Loan {
        Row object, borrower, bank;
        double principal, rate, interest_paid, principal_paid;
        uint64_t payments;
        bool borrower_active = true, bank_active = true;
        bool dirty = false;
    };
    struct Bank {
        Row object;
        bool frozen;
        double withdrawal_cap;
        std::vector<Row> members;
        std::vector<Deposit> deposits;
        std::unordered_map<Row, size_t> deposit_by_object;
        std::vector<size_t> loans;
        double capital, total_deposits, base_rate, rate, earned_interest, loan_interest, liabilities;
        double loan_rate, reserve_fraction, total_interest_earned;
        Row central_bank = missing;
        double cb_reserves = 0.0;
        double total_dividends_paid = 0.0;
        std::string banking_regime = "endogenous_capital";
        double capital_adequacy_ratio = 0.12;
        double ccyb = 0.0;
        double policy_rate = 0.005;
        double base_price_index = 0.0;
        double prev_price_index = 0.0;
        int inflation_streak = 0;
        double turn_loan_interest = 0.0;
        bool endogenous_banking_recommended = false;
        bool anti_inflation_policy_enabled = false;
        bool anti_inflation_policy_recommended = false;
        bool auto_anti_inflation_policy = false;
        bool loans_changed = false;
    };
    Funds& funds;
    std::vector<Bank> banks;
    std::vector<Loan> loans;
    std::unordered_map<Row, std::vector<size_t>> loans_by_borrower;
    std::vector<Row> dirty_borrowers;
    std::unordered_set<Row> dirty_borrower_set;
    std::unordered_map<Row, uint64_t> last_unprofitable_borrow_turn;
    std::vector<Row> dirty_borrow_turn_order;
    Deposit& account(World& world, Row bank, Row object);
    double move_deposit(World& world, Row bank, Row object, double requested, bool withdrawal, BankPosting posting);
    void record_account_event(World& world, BankPosting posting, uint64_t actor, std::string_view kind,
                              bool withdrawal, double amount, Row detail) const;
    void apply_loan_payment(World& world, Row bank, size_t loan, double amount);
    void mark_borrower_loans_dirty(Row borrower);
    std::vector<InterestPayment> payments;
    void settle_interest(World& world, Row bank, const std::vector<Row>& members, BankPosting posting);
};
}
