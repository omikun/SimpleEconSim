#include "bank_settlement.hpp"
#include "economic_ledger.hpp"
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
                                  double policy_limit, uint64_t turn, Row region) {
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
    Row principal_cell = world.source.add_number(amount);
    Row rate_cell = world.source.add_number(bank.loan_rate);
    Row interest_paid_cell = world.source.add_integer(0);
    Row principal_paid_cell = world.source.add_integer(0);
    Row payments_cell = world.source.add_integer(bank_loan_payments);
    world.source.put(fields, "principle", principal_cell);
    world.source.put(fields, "interest_rate", rate_cell);
    world.source.put(fields, "interest_paid", interest_paid_cell);
    world.source.put(fields, "principle_paid", principal_paid_cell);
    world.source.put(fields, "num_payments", payments_cell);
    Row loan = world.new_instance("econsim_trade_money.Loan", fields);
    Row loan_object = world.resolve(loan);
    Row bank_loans = world.source.field(world.resolve(world.field(bank.object, "loans")), "items");
    Row actor_loans = world.source.field(world.resolve(world.field(borrower, "loans")), "items");
    world.source.append_child(bank_loans, loan);
    world.source.append_child(actor_loans, loan);
    size_t loan_index = loans.size();
    loans.push_back({loan_object, borrower, bank.object, principal_cell, rate_cell,
        interest_paid_cell, principal_paid_cell, payments_cell, amount, bank.loan_rate,
        0, 0, bank_loan_payments});
    loan_by_object.emplace(loan_object, loan_index);
    bank.loans.push_back(loan_index);
    loans_by_borrower[borrower].push_back(loan_index);
    bank.liabilities += amount;
    bank.loans_changed = true;
    funds.change(funds.bind(borrower), amount);
    world.set_attribute(borrower, "credit_last_unprofitable_borrow_turn", world.source.add_integer(turn));
    if (region != missing) {
        Row detail = economic_event_detail(world, {{"loan_principal", world.source.add_number(amount)}});
        record_account_event(world, {region, turn, {}}, world.source.integer(world.field(borrower, "id")),
                             "bank_loan", true, amount, detail);
    }
    return amount;
}
double BankSettlement::loan_due(World& world, Row borrower) const {
    auto found = loans_by_borrower.find(world.resolve(borrower));
    if (found == loans_by_borrower.end()) return 0;
    OrderedArithmetic total;
    for (size_t loan_index : found->second) {
        const auto& loan = loans[loan_index];
        if (!loan.borrower_active) continue;
        double remaining = loan.principal - loan.principal_paid;
        if (remaining <= 0) continue;
        total.add(loan.rate * remaining + std::min(remaining, loan.principal / loan.payments), true);
    }
    return total.value();
}
double BankSettlement::loan_interest_due(World& world, Row borrower) const {
    auto found = loans_by_borrower.find(world.resolve(borrower));
    if (found == loans_by_borrower.end()) return 0;
    OrderedArithmetic total;
    for (size_t loan_index : found->second) {
        const auto& loan = loans[loan_index];
        double remaining = loan.principal - loan.principal_paid;
        if (loan.borrower_active && remaining > 0) total.add(loan.rate * remaining, true);
    }
    return total.value();
}
double BankSettlement::loan_principal(Row borrower) const {
    auto found = loans_by_borrower.find(borrower);
    if (found == loans_by_borrower.end()) return 0;
    double principal = 0;
    for (size_t loan_index : found->second) {
        const auto& loan = loans[loan_index];
        if (loan.borrower_active) principal += loan.principal;
    }
    return principal;
}
void BankSettlement::apply_loan_payment(World& world, Row row, Row loan, double amount) {
    auto& bank = banks.at(row);
    auto found = loan_by_object.find(world.resolve(loan));
    if (found == loan_by_object.end()) throw std::runtime_error("Loan missing from native loan table");
    auto& record = loans[found->second];
    double remaining = record.principal - record.principal_paid;
    double interest = std::min(record.rate * remaining, amount);
    double principal = std::max(0.0, amount - interest);
    record.principal_paid += principal;
    record.interest_paid += interest;
    world.source.set_number(record.principal_paid_cell, record.principal_paid);
    world.source.set_number(record.interest_paid_cell, record.interest_paid);
    bank.liabilities -= principal;
    bank.capital += interest;
    bank.total_interest_earned += interest;
    bank.loans_changed = true;
}
double BankSettlement::repay_loans(World& world, Row row, Row borrower, double* interest_result,
                                 Row region, uint64_t turn) {
    auto& bank = banks.at(row);
    borrower = world.resolve(borrower);
    Row account = funds.bind(borrower);
    double due = loan_due(world, borrower);
    if (funds.cash(account) < due)
        withdraw(world, row, borrower, std::min(deposit_balance(row, borrower), due - funds.cash(account)),
                 {region, turn, "bank_loan_repayment"});
    double remaining_cash = std::max(0.0, funds.cash(account)), total = 0;
    OrderedArithmetic principal_before, interest_before, principal_after, interest_after;
    Row items = world.source.field(world.resolve(world.field(borrower, "loans")), "items");
    std::vector<Row> active;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row ref = world.source.child(items, i), loan = world.resolve(ref);
        auto indexed = loan_by_object.find(loan);
        if (indexed == loan_by_object.end()) throw std::runtime_error("Borrower loan missing from native index");
        auto& state = loans[indexed->second];
        if (state.bank != bank.object)
            throw std::runtime_error("Cross-bank loan repayment requires separate settlement");
        double principle = state.principal;
        double paid = state.principal_paid;
        double accrued = state.interest_paid;
        principal_before.add(paid, true);
        interest_before.add(accrued, true);
        double remaining = principle - paid;
        if (remaining > 0 && remaining_cash > 0) {
            double interest = state.rate * remaining;
            double payment = std::min(remaining_cash, interest + std::min(remaining, principle /
                                      state.payments));
            apply_loan_payment(world, row, loan, payment);
            total += payment;
            remaining_cash -= payment;
            paid = state.principal_paid;
            accrued = state.interest_paid;
        }
        principal_after.add(paid, true);
        interest_after.add(accrued, true);
        if (paid < principle) active.push_back(ref);
        else state.borrower_active = false;
    }
    double interest = interest_after.value() - interest_before.value();
    if (total > 0) {
        funds.change(account, -total);
        if (region != missing) {
            Row detail = economic_event_detail(world, {
                {"principal_repaid", world.source.add_number(principal_after.value() - principal_before.value())},
                {"interest_paid", world.source.add_number(interest)},
            });
            record_account_event(world, {region, turn, {}}, world.source.integer(world.field(borrower, "id")),
                                 "bank_loan_repayment", false, total, detail);
        }
    }
    if (interest_result) *interest_result = interest;
    world.set_attribute(borrower, "loans", world.new_list(active));
    return total;
}

double BankSettlement::service_public_debt(World& world, Row row, Row borrower, Row region, uint64_t turn) {
    Row items = world.source.field(world.resolve(world.field(borrower, "loans")), "items");
    if (!world.source.nodes[items].count) return 0;
    OrderedArithmetic outstanding;
    Row account = funds.bind(borrower);
    std::vector<Row> active;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row loan = world.source.child(items, i);
        auto indexed = loan_by_object.find(world.resolve(loan));
        if (indexed == loan_by_object.end()) throw std::runtime_error("Public loan missing from native index");
        auto& state = loans[indexed->second];
        double principal = state.principal;
        double remaining = principal - state.principal_paid;
        double interest = state.rate * remaining;
        Row lender_object = state.bank;
        auto lender = std::find(world.bank_objects.begin(), world.bank_objects.end(), lender_object);
        if (lender == world.bank_objects.end()) throw std::runtime_error("Public debt lender outside bank table");
        double cash = funds.cash(account);
        double payment = std::min(remaining + interest, cash + deposit_balance(row, borrower));
        if (remaining > 0 && payment > 0) {
            if (cash < payment) withdraw(world, row, borrower, payment - cash,
                                         {region, turn, "government_debt_service"});
            funds.change(account, -payment);
            apply_loan_payment(world, Row(lender - world.bank_objects.begin()), loan, payment);
            EconomicEvent event{"bank_loan_repayment", turn, world.source.integer(world.field(borrower, "id")),
                                std::nullopt};
            event.amount = payment;
            event.detail = economic_event_detail(world, {{"public_debt_service", world.source.add_boolean(true)},
                {"principal_remaining_before", world.source.add_number(remaining)}});
            record_economic_event(world, world.regions.objects[region], event);
            remaining = principal - state.principal_paid;
        }
        if (remaining > 0) {
            active.push_back(loan);
            outstanding.add(remaining, true);
        } else {
            state.borrower_active = false;
            state.bank_active = false;
            auto& source = world.source;
            Row loans = source.field(world.resolve(world.field(lender_object, "loans")), "items");
            std::vector<Row> unpaid;
            for (uint32_t j = 0; j < source.nodes[loans].count; ++j) {
                Row reference = source.child(loans, j);
                if (world.resolve(reference) != world.resolve(loan)) unpaid.push_back(reference);
            }
            source.replace_children(loans, unpaid);
        }
    }
    if (active.size() != world.source.nodes[items].count) world.source.replace_children(items, active);
    return outstanding.value();
}
}
