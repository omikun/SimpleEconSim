#include "bank_settlement.hpp"
#include "gameplay_schema.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace coc {
double BankSettlement::lending_capacity(Row row, double withdrawal) const {
    const auto& bank = banks.at(row);
    if (bank.frozen) return 0;
    return std::max(0.0, (bank.capital + bank.total_deposits - withdrawal) *
                    (1.0 - bank.reserve_fraction) - bank.liabilities);
}
double BankSettlement::issue_loan(World& world, Row row, Row borrower, double requested,
                                  double policy_limit, uint64_t turn) {
    if (!std::isfinite(requested) || !std::isfinite(policy_limit))
        throw std::runtime_error("Invalid native loan request");
    auto& bank = banks.at(row);
    borrower = world.resolve(borrower);
    if (!world.flag(borrower, "alive") || world.flag(borrower, "business_closed")) return 0;
    double amount = std::min({std::max(0.0, requested), std::max(0.0, policy_limit), lending_capacity(row)});
    if (amount <= 0) return 0;
    Row fields = world.source.add_collection('o', {});
    world.source.put(fields, "bank", world.reference(bank.object));
    world.source.put(fields, "agent", world.reference(borrower));
    world.source.put(fields, "principle", world.source.add_number(amount));
    world.source.put(fields, "interest_rate", world.source.add_number(bank.loan_rate));
    world.source.put(fields, "interest_paid", world.source.add_integer(0));
    world.source.put(fields, "principle_paid", world.source.add_integer(0));
    world.source.put(fields, "num_payments", world.source.add_integer(bank_loan_payments));
    Row loan = world.new_instance("econsim_trade_money.Loan", fields);
    Row bank_loans = world.source.field(world.resolve(world.field(bank.object, "loans")), "items");
    Row actor_loans = world.source.field(world.resolve(world.field(borrower, "loans")), "items");
    world.source.append_child(bank_loans, loan);
    world.source.append_child(actor_loans, loan);
    bank.liabilities += amount;
    bank.loans_changed = true;
    funds.change(funds.bind(borrower), amount);
    world.set_attribute(borrower, "credit_last_unprofitable_borrow_turn", world.source.add_integer(turn));
    return amount;
}
double BankSettlement::loan_due(World& world, Row borrower) const {
    Row items = world.source.field(world.resolve(world.field(borrower, "loans")), "items");
    OrderedArithmetic total;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row loan = world.resolve(world.source.child(items, i));
        double principle = world.source.numeric(world.field(loan, "principle"));
        double remaining = principle - world.source.numeric(world.field(loan, "principle_paid"));
        if (remaining <= 0) continue;
        total.add(world.source.numeric(world.field(loan, "interest_rate")) * remaining +
                  std::min(remaining, principle / world.source.numeric(world.field(loan, "num_payments"))), true);
    }
    return total.value();
}
double BankSettlement::loan_interest_due(World& world, Row borrower) const {
    Row items = world.source.field(world.resolve(world.field(borrower, "loans")), "items");
    OrderedArithmetic total;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row loan = world.resolve(world.source.child(items, i));
        double remaining = world.source.numeric(world.field(loan, "principle")) -
                           world.source.numeric(world.field(loan, "principle_paid"));
        if (remaining > 0) total.add(world.source.numeric(world.field(loan, "interest_rate")) * remaining, true);
    }
    return total.value();
}
double BankSettlement::repay_loans(World& world, Row row, Row borrower, double* interest_result) {
    auto& bank = banks.at(row);
    borrower = world.resolve(borrower);
    Row account = funds.bind(borrower);
    double due = loan_due(world, borrower);
    if (funds.cash(account) < due) withdraw(world, row, borrower, due - funds.cash(account));
    double remaining_cash = std::max(0.0, funds.cash(account)), total = 0, interest_total = 0;
    Row items = world.source.field(world.resolve(world.field(borrower, "loans")), "items");
    std::vector<Row> active;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row ref = world.source.child(items, i), loan = world.resolve(ref);
        if (world.resolve(world.field(loan, "bank")) != bank.object)
            throw std::runtime_error("Cross-bank loan repayment requires separate settlement");
        double principle = world.source.numeric(world.field(loan, "principle"));
        double paid = world.source.numeric(world.field(loan, "principle_paid"));
        double remaining = principle - paid;
        if (remaining > 0 && remaining_cash > 0) {
            double interest = world.source.numeric(world.field(loan, "interest_rate")) * remaining;
            double payment = std::min(remaining_cash, interest + std::min(remaining, principle /
                                      world.source.numeric(world.field(loan, "num_payments"))));
            double interest_paid = std::min(interest, payment);
            double principal_paid = std::max(0.0, payment - interest_paid);
            world.source.set_number(world.field(loan, "principle_paid"), paid + principal_paid);
            world.source.set_number(world.field(loan, "interest_paid"),
                world.source.numeric(world.field(loan, "interest_paid")) + interest_paid);
            bank.liabilities -= principal_paid;
            bank.capital += interest_paid;
            bank.total_interest_earned += interest_paid;
            interest_total += interest_paid;
            bank.loans_changed = true;
            total += payment; remaining_cash -= payment; paid += principal_paid;
        }
        if (paid < principle) active.push_back(ref);
    }
    if (total > 0) funds.change(account, -total);
    if (interest_result) *interest_result = interest_total;
    world.set_attribute(borrower, "loans", world.new_list(active));
    return total;
}
}
