#include "bank_settlement.hpp"
#include "economic_ledger.hpp"
#include "gameplay_schema.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace coc {
namespace {
Row bank_asset(World& world, Row tile) {
    return world.source.add_text("bank:" + std::string(world.source.string(world.field(tile, "name"))));
}
}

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
    if (region != missing) {
        Row tile = world.regions.objects[region];
        EconomicEvent event{"bank_loan", turn, std::nullopt,
            world.source.integer(world.field(borrower, "id"))};
        event.amount = amount;
        event.asset = bank_asset(world, tile);
        event.detail = economic_event_detail(world, {{"loan_principal", world.source.add_number(amount)}});
        record_economic_event(world, tile, event);
    }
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
void BankSettlement::apply_loan_payment(World& world, Row row, Row loan, double amount) {
    auto& bank = banks.at(row);
    auto& source = world.source;
    Row principal_paid_cell = world.field(loan, "principle_paid");
    Row interest_paid_cell = world.field(loan, "interest_paid");
    double paid = source.numeric(principal_paid_cell);
    double remaining = source.numeric(world.field(loan, "principle")) - paid;
    double interest = std::min(source.numeric(world.field(loan, "interest_rate")) * remaining, amount);
    double principal = std::max(0.0, amount - interest);
    source.set_number(principal_paid_cell, paid + principal);
    source.set_number(interest_paid_cell, source.numeric(interest_paid_cell) + interest);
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
    if (funds.cash(account) < due) withdraw(world, row, borrower, due - funds.cash(account));
    double remaining_cash = std::max(0.0, funds.cash(account)), total = 0;
    OrderedArithmetic principal_before, interest_before, principal_after, interest_after;
    Row items = world.source.field(world.resolve(world.field(borrower, "loans")), "items");
    std::vector<Row> active;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row ref = world.source.child(items, i), loan = world.resolve(ref);
        if (world.resolve(world.field(loan, "bank")) != bank.object)
            throw std::runtime_error("Cross-bank loan repayment requires separate settlement");
        double principle = world.source.numeric(world.field(loan, "principle"));
        double paid = world.source.numeric(world.field(loan, "principle_paid"));
        Row interest_cell = world.field(loan, "interest_paid");
        double accrued = world.source.numeric(interest_cell);
        principal_before.add(paid, true);
        interest_before.add(accrued, true);
        double remaining = principle - paid;
        if (remaining > 0 && remaining_cash > 0) {
            double interest = world.source.numeric(world.field(loan, "interest_rate")) * remaining;
            double payment = std::min(remaining_cash, interest + std::min(remaining, principle /
                                      world.source.numeric(world.field(loan, "num_payments"))));
            apply_loan_payment(world, row, loan, payment);
            total += payment;
            remaining_cash -= payment;
            paid = world.source.numeric(world.field(loan, "principle_paid"));
            accrued = world.source.numeric(interest_cell);
        }
        principal_after.add(paid, true);
        interest_after.add(accrued, true);
        if (paid < principle) active.push_back(ref);
    }
    double interest = interest_after.value() - interest_before.value();
    if (total > 0) {
        funds.change(account, -total);
        if (region != missing) {
            Row tile = world.regions.objects[region];
            EconomicEvent event{"bank_loan_repayment", turn, world.source.integer(world.field(borrower, "id")),
                                std::nullopt};
            event.amount = total;
            event.asset = bank_asset(world, tile);
            event.detail = economic_event_detail(world, {
                {"principal_repaid", world.source.add_number(principal_after.value() - principal_before.value())},
                {"interest_paid", world.source.add_number(interest)},
            });
            record_economic_event(world, tile, event);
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
        double principal = world.source.numeric(world.field(loan, "principle"));
        double remaining = principal - world.source.numeric(world.field(loan, "principle_paid"));
        double interest = world.source.numeric(world.field(loan, "interest_rate")) * remaining;
        Row lender_object = world.resolve(world.field(loan, "bank"));
        auto lender = std::find(world.bank_objects.begin(), world.bank_objects.end(), lender_object);
        if (lender == world.bank_objects.end()) throw std::runtime_error("Public debt lender outside bank table");
        double cash = funds.cash(account);
        double payment = std::min(remaining + interest, cash + deposit_balance(row, borrower));
        if (remaining > 0 && payment > 0) {
            if (cash < payment) withdraw(world, row, borrower, payment - cash);
            funds.change(account, -payment);
            apply_loan_payment(world, Row(lender - world.bank_objects.begin()), loan, payment);
            EconomicEvent event{"bank_loan_repayment", turn, world.source.integer(world.field(borrower, "id")),
                                std::nullopt};
            event.amount = payment;
            event.detail = economic_event_detail(world, {{"public_debt_service", world.source.add_boolean(true)},
                {"principal_remaining_before", world.source.add_number(remaining)}});
            record_economic_event(world, world.regions.objects[region], event);
            remaining = principal - world.source.numeric(world.field(loan, "principle_paid"));
        }
        if (remaining > 0) {
            active.push_back(loan);
            outstanding.add(remaining, true);
        } else {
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
