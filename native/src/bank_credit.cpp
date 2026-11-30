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
    if (bank.banking_regime == "endogenous_capital") {
        const double car = std::max(0.02, bank.capital_adequacy_ratio + bank.ccyb);
        const double max_loans = std::max(0.0, bank.capital) / car;
        return std::max(0.0, max_loans - bank.liabilities);
    }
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
    size_t loan_index = loans.size();
    const uint64_t term_payments = world.flag(borrower, "is_trader") ? uint64_t{15} : uint64_t{bank_loan_payments};
    loans.push_back({missing, borrower, row, amount, bank.loan_rate, 0, 0, term_payments,
                     true, true, false});
    bank.loans.push_back(loan_index);
    loans_by_borrower[borrower].push_back(loan_index);
    mark_borrower_loans_dirty(borrower);
    bank.liabilities += amount;
    bank.loans_changed = true;
    funds.change(funds.bind(borrower), amount);
    auto [it, inserted] = last_unprofitable_borrow_turn.emplace(borrower, turn);
    if (inserted) dirty_borrow_turn_order.push_back(borrower);
    else it->second = turn;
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
void BankSettlement::apply_loan_payment(World&, Row row, size_t loan_index, double amount) {
    auto& bank = banks.at(row);
    auto& record = loans.at(loan_index);
    double remaining = record.principal - record.principal_paid;
    double interest = std::min(record.rate * remaining, amount);
    double principal = std::max(0.0, amount - interest);
    record.principal_paid += principal;
    record.interest_paid += interest;
    record.dirty = true;
    bank.liabilities -= principal;
    bank.capital += interest;
    bank.total_interest_earned += interest;
    bank.turn_loan_interest += interest;
    bank.loans_changed = true;
}
double BankSettlement::repay_loans(World& world, Row row, Row borrower, double* interest_result,
                                 Row region, uint64_t turn) {
    borrower = world.resolve(borrower);
    mark_borrower_loans_dirty(borrower);
    Row account = funds.bind(borrower);
    double due = loan_due(world, borrower);
    if (funds.cash(account) < due)
        withdraw(world, row, borrower, std::min(deposit_balance(row, borrower), due - funds.cash(account)),
                 {region, turn, "bank_loan_repayment"});
    double remaining_cash = std::max(0.0, funds.cash(account)), total = 0;
    OrderedArithmetic principal_before, interest_before, principal_after, interest_after;
    auto& borrower_loans = loans_by_borrower[borrower];
    std::vector<size_t> active;
    active.reserve(borrower_loans.size());
    for (size_t loan_index : borrower_loans) {
        auto& state = loans[loan_index];
        if (!state.borrower_active) continue;
        const Row loan_bank = state.bank < banks.size() ? state.bank : row;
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
            apply_loan_payment(world, loan_bank, loan_index, payment);
            total += payment;
            remaining_cash -= payment;
            paid = state.principal_paid;
            accrued = state.interest_paid;
        }
        principal_after.add(paid, true);
        interest_after.add(accrued, true);
        if (paid < principle) active.push_back(loan_index);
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
    borrower_loans = std::move(active);
    return total;
}

double BankSettlement::settle_estate_debt(World& world, Row local_bank, Row borrower,
                                          const std::vector<Row>& heirs, Row region, uint64_t turn) {
    borrower = world.resolve(borrower);
    auto found = loans_by_borrower.find(borrower);
    if (found == loans_by_borrower.end() || found->second.empty()) return 0;
    mark_borrower_loans_dirty(borrower);

    std::string local_currency;
    if (region < world.regions.objects.size()) {
        Row currency = world.attribute(world.regions.objects[region], "home_currency");
        if (currency != missing && !world.source.is_null(currency))
            local_currency = std::string(world.source.string(currency));
    }
    for (size_t loan_index : found->second) {
        auto& loan = loans[loan_index];
        if (!loan.borrower_active || loan.bank >= world.bank_objects.size()) continue;
        Row bank_government = world.attribute(world.bank_objects[loan.bank], "gov");
        if (bank_government == missing || world.source.is_null(bank_government)) continue;
        Row government_agent = world.field(world.resolve(bank_government), "agent");
        if (government_agent == missing || world.source.is_null(government_agent)) continue;
        Row currency = world.attribute(world.resolve(government_agent), "home_currency");
        if (currency == missing || world.source.is_null(currency)) continue;
        const std::string bank_currency(world.source.string(currency));
        if (bank_currency.empty() || bank_currency == local_currency) continue;

        const double principal_left = std::max(0.0, loan.principal - loan.principal_paid);
        if (principal_left <= 0) continue;
        const double balance = world.wallet_balance(borrower, bank_currency);
        const double due = principal_left + std::max(0.0, loan.rate * principal_left);
        const double payment = std::min(std::max(0.0, balance), due);
        if (payment <= 0) continue;
        const double interest_paid = std::min(std::max(0.0, loan.rate * principal_left), payment);
        const double principal_paid = std::max(0.0, payment - interest_paid);
        world.set_wallet_balance(borrower, bank_currency, balance - payment);
        apply_loan_payment(world, loan.bank, loan_index, payment);
        Row detail = economic_event_detail(world, {
            {"settlement", world.source.add_text("death_estate_wallet")},
            {"bank_currency", world.source.add_text(bank_currency)},
            {"principal_paid", world.source.add_number(principal_paid)},
            {"interest_paid", world.source.add_number(interest_paid)},
            {"wallet_balance_after", world.source.add_number(world.wallet_balance(borrower, bank_currency))},
        });
        record_account_event(world, {region, turn, {}},
            world.source.integer(world.field(borrower, "id")),
            "foreign_wallet_debt_payment", false, payment, detail);
    }

    Row account = funds.bind(borrower);
    double cash = std::max(0.0, funds.cash(account));
    double total_paid = 0;

    std::vector<size_t> remaining_loans;
    std::vector<size_t> borrower_loans;
    // Match Python's estate order: settle the source region's bank first,
    // then use any remaining cash against loans at other banks. Loan-list
    // insertion order can put a remote loan first and send the same cash to a
    // different lender, shifting both banks' liabilities.
    for (int bank_stage = 0; bank_stage < 2; ++bank_stage) {
        for (size_t loan_index : found->second) {
            auto& loan = loans[loan_index];
            if (!loan.borrower_active) continue;
            const bool is_local_bank = loan.bank == local_bank;
            if (is_local_bank != (bank_stage == 0)) continue;
            const double principal_left = std::max(0.0, loan.principal - loan.principal_paid);
            if (principal_left <= 0) {
                loan.borrower_active = false;
                continue;
            }
            if (loan.bank < banks.size()) {
                const double interest_due = std::max(0.0, loan.rate * principal_left);
                const double due = principal_left + interest_due;
                if (cash < due) {
                    const double withdrawn = withdraw(world, loan.bank, borrower,
                        std::min(deposit_balance(loan.bank, borrower), due - cash),
                        {region, turn, is_local_bank ? "estate_bank_debt_service"
                                                      : "estate_cross_bank_debt_service"});
                    cash += withdrawn;
                }
                const double payment = std::min(cash, due);
                if (payment > 0) {
                    apply_loan_payment(world, loan.bank, loan_index, payment);
                    cash -= payment;
                    total_paid += payment;
                }
            }
            if (loan.principal_paid < loan.principal) remaining_loans.push_back(loan_index);
            else loan.borrower_active = false;
        }
    }
    if (total_paid > 0) {
        funds.change(account, -total_paid);
        if (region != missing) {
            Row detail = economic_event_detail(world, {
                {"estate_settlement", world.source.add_boolean(true)},
                {"principal_repaid", world.source.add_number(total_paid)},
            });
            record_account_event(world, {region, turn, {}}, world.source.integer(world.field(borrower, "id")),
                                 "estate_bank_loan_repayment", false, total_paid, detail);
        }
    }

    std::vector<Row> unique_banks;
    for (size_t loan_index : remaining_loans) {
        const Row bank = loans[loan_index].bank;
        if (std::find(unique_banks.begin(), unique_banks.end(), bank) == unique_banks.end())
            unique_banks.push_back(bank);
    }
    for (Row bank_row : unique_banks) {
        auto& bank = banks.at(bank_row);
        double outstanding_principal = 0;
        for (size_t loan_index : remaining_loans) {
            auto& loan = loans[loan_index];
            if (loan.bank != bank_row) continue;
            const double principal_left = std::max(0.0, loan.principal - loan.principal_paid);
            if (principal_left <= 0) continue;
            outstanding_principal += principal_left;
            loan.borrower_active = false;
            loan.bank_active = false;
        }
        bank.liabilities = std::max(0.0, bank.liabilities - outstanding_principal);
        bank.loans_changed = true;
        if (!heirs.empty() && outstanding_principal > 0) {
            const double share = outstanding_principal / heirs.size();
            for (Row heir_ref : heirs) {
                Row heir = world.resolve(heir_ref);
                const size_t loan_index = loans.size();
                loans.push_back({missing, heir, bank_row, share, bank.loan_rate, 0, 0,
                                 bank_loan_payments, true, true, false});
                bank.loans.push_back(loan_index);
                loans_by_borrower[heir].push_back(loan_index);
                mark_borrower_loans_dirty(heir);
                bank.liabilities += share;
            }
            bank.loans_changed = true;
        } else if (outstanding_principal > 0) {
            // Python forgives heirless principal through a seniority waterfall:
            // bank capital, pro-rata depositor bail-in, treasury recapitalization,
            // then any remaining loss as negative equity.
            double remaining = outstanding_principal;
            const double shareholder_loss = std::min(remaining, std::max(0.0, bank.capital));
            bank.capital -= shareholder_loss;
            remaining -= shareholder_loss;

            if (remaining > 0) {
                double deposit_pool = 0;
                for (const auto& deposit : bank.deposits)
                    if (deposit.active && deposit.balance > 0) deposit_pool += deposit.balance;
                const double deposit_loss = std::min(remaining, deposit_pool);
                if (deposit_loss > 0 && deposit_pool > 0) {
                    const double ratio = deposit_loss / deposit_pool;
                    for (auto& deposit : bank.deposits) {
                        if (!deposit.active || deposit.balance <= 0) continue;
                        deposit.balance = std::max(0.0, deposit.balance - deposit.balance * ratio);
                        deposit.dirty = true;
                    }
                    bank.total_deposits = std::max(0.0, bank.total_deposits - deposit_loss);
                    remaining -= deposit_loss;
                }
            }

            if (remaining > 0) {
                Row government = world.attribute(bank.object, "gov");
                if (government != missing && !world.source.is_null(government)) {
                    Row government_agent = world.field(world.resolve(government), "agent");
                    if (government_agent != missing && !world.source.is_null(government_agent)) {
                        Row treasury = funds.bind(world.resolve(government_agent));
                        const double recapitalization = std::min(remaining, std::max(0.0, funds.cash(treasury)));
                        if (recapitalization > 0) {
                            funds.change(treasury, -recapitalization);
                            bank.capital += recapitalization;
                            remaining -= recapitalization;
                        }
                    }
                }
            }

            if (remaining > 1e-9) bank.capital -= remaining;
        }
    }
    found = loans_by_borrower.find(borrower);
    if (found != loans_by_borrower.end()) {
        borrower_loans.reserve(found->second.size());
        for (size_t loan_index : found->second)
            if (loans[loan_index].borrower_active) borrower_loans.push_back(loan_index);
        found->second = std::move(borrower_loans);
    }
    return total_paid;
}

double BankSettlement::service_public_debt(World& world, Row row, Row borrower, Row region, uint64_t turn) {
    borrower = world.resolve(borrower);
    auto found = loans_by_borrower.find(borrower);
    if (found == loans_by_borrower.end() || found->second.empty()) return 0;
    mark_borrower_loans_dirty(borrower);
    OrderedArithmetic outstanding;
    Row account = funds.bind(borrower);
    std::vector<size_t> active;
    active.reserve(found->second.size());
    for (size_t loan_index : found->second) {
        auto& state = loans[loan_index];
        if (!state.borrower_active) continue;
        double principal = state.principal;
        double remaining = principal - state.principal_paid;
        double interest = state.rate * remaining;
        Row lender = state.bank;
        double cash = funds.cash(account);
        double payment = std::min(remaining + interest, cash + deposit_balance(row, borrower));
        if (remaining > 0 && payment > 0) {
            if (cash < payment) withdraw(world, row, borrower, payment - cash,
                                         {region, turn, "government_debt_service"});
            funds.change(account, -payment);
            apply_loan_payment(world, lender, loan_index, payment);
            EconomicEvent event{"bank_loan_repayment", turn, world.source.integer(world.field(borrower, "id")),
                                std::nullopt};
            event.amount = payment;
            event.detail = economic_event_detail(world, {{"public_debt_service", world.source.add_boolean(true)},
                {"principal_remaining_before", world.source.add_number(remaining)}});
            record_economic_event(world, world.regions.objects[region], event);
            remaining = principal - state.principal_paid;
        }
        if (remaining > 0) {
            active.push_back(loan_index);
            outstanding.add(remaining, true);
        } else {
            state.borrower_active = false;
            state.bank_active = false;
        }
    }
    found->second = std::move(active);
    return outstanding.value();
}
}
