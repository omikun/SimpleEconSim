#include "bank_settlement.hpp"
#include "economic_ledger.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <stdexcept>
#include <unordered_map>

namespace coc {
BankSettlement::BankSettlement(World& world, Funds& accounts) : funds(accounts) {
    auto& source = world.source;
    std::unordered_map<Row, size_t> loan_by_object;
    for (Row object : world.bank_objects) {
        Bank bank;
        bank.object = object;
        bank.frozen = world.flag(object, "is_frozen");
        Row cap = world.attribute(object, "subsistence_withdrawal_cap");
        bank.withdrawal_cap = cap == missing ? 5 : source.numeric(cap);
        bank.capital = source.numeric(world.field(object, "capital"));
        bank.total_deposits = source.numeric(world.field(object, "total_deposits"));
        bank.liabilities = source.numeric(world.field(object, "total_liabilities"));
        bank.loan_rate = source.numeric(world.field(object, "interest_rate"));
        bank.reserve_fraction = source.numeric(world.field(object, "reserve_fraction"));
        bank.total_interest_earned = source.numeric(world.field(object, "total_interest_earned"));
        bank.base_rate = source.numeric(world.field(object, "base_deposit_interest_rate"));
        bank.rate = source.numeric(world.field(object, "deposit_interest_rate"));
        bank.earned_interest = source.numeric(world.field(object, "total_deposit_interest_paid"));
        Row loan_items = source.field(world.resolve(world.field(object, "loans")), "items");
        for (uint32_t i = 0; i < source.nodes[loan_items].count; ++i) {
            Row loan_object = world.resolve(source.child(loan_items, i));
            Row borrower = world.resolve(world.field(loan_object, "agent"));
            size_t loan_index = loans.size();
            if (!loan_by_object.emplace(loan_object, loan_index).second)
                throw std::runtime_error("Duplicate bank loan object");
            Loan loan{loan_object, borrower, Row(banks.size()),
                source.numeric(world.field(loan_object, "principle")),
                source.numeric(world.field(loan_object, "interest_rate")),
                source.numeric(world.field(loan_object, "interest_paid")),
                source.numeric(world.field(loan_object, "principle_paid")),
                source.integer(world.field(loan_object, "num_payments")), true, true, false};
            loans.push_back(loan);
            bank.loans.push_back(loan_index);
        }
        OrderedArithmetic interest;
        for (size_t loan_index : bank.loans) {
            const auto& loan = loans[loan_index];
            interest.add(loan.rate * (loan.principal - loan.principal_paid), true);
        }
        bank.loan_interest = interest.value();
        Row deposits = source.field(world.resolve(world.field(object, "deposits")), "items");
        // Canonical snapshots sort dictionary entries and retain the true insertion
        // order separately. Payment caps make the original order consequential.
        Row keys = source.field(world.resolve(world.field(object, "deposits")), "insertion_keys");
        std::unordered_map<Row, Row> balance_cells;
        for (uint32_t i = 0; i < source.nodes[deposits].count; ++i) {
            Row pair = source.child(deposits, i);
            balance_cells.emplace(world.resolve(source.child(pair, 0)), source.child(pair, 1));
        }
        bank.deposit_by_object.reserve(source.nodes[keys].count);
        for (uint32_t i = 0; i < source.nodes[keys].count; ++i) {
            Row person = world.resolve(source.child(keys, i));
            size_t index = bank.deposits.size();
            if (!bank.deposit_by_object.emplace(person, index).second)
                throw std::runtime_error("Duplicate bank deposit account");
            Row value_cell = balance_cells.at(person);
            bank.deposits.push_back({funds.bind(person), person, value_cell,
                source.integer(world.field(person, "id")), source.numeric(value_cell), false});
        }
        for (Row region = 0; region < world.regions.objects.size(); ++region) {
            if (world.regions.banks[region] != banks.size()) continue;
            for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i)
                bank.members.push_back(world.regions.actor_roster[i]);
        }
        banks.push_back(std::move(bank));
    }
    std::unordered_set<Row> borrowers;
    for (const auto& loan : loans) borrowers.insert(loan.borrower);
    for (Row borrower : borrowers) {
        Row items = source.field(world.resolve(world.field(borrower, "loans")), "items");
        auto& ordered_loans = loans_by_borrower[borrower];
        ordered_loans.reserve(source.nodes[items].count);
        for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
            Row loan_object = world.resolve(source.child(items, i));
            auto found = loan_by_object.find(loan_object);
            if (found == loan_by_object.end()) throw std::runtime_error("Borrower loan missing from bank index");
            const auto& loan = loans[found->second];
            if (loan.borrower != borrower) throw std::runtime_error("Loan borrower index mismatch");
            ordered_loans.push_back(found->second);
        }
    }
    loan_by_object.clear();
    loan_by_object.rehash(0);
    size_t count = 0;
    for (const auto& bank : banks) count += bank.deposits.size();
    payments.reserve(count);
}
Row BankSettlement::register_frontier_bank(World& world, Row object, Row region,
                                           const std::vector<Row>& members) {
    auto& source = world.source;
    Bank bank;
    bank.object = object;
    bank.frozen = world.flag(object, "is_frozen");
    Row cap = world.attribute(object, "subsistence_withdrawal_cap");
    bank.withdrawal_cap = cap == missing ? 5 : source.numeric(cap);
    bank.capital = source.numeric(world.field(object, "capital"));
    bank.total_deposits = source.numeric(world.field(object, "total_deposits"));
    bank.liabilities = source.numeric(world.field(object, "total_liabilities"));
    bank.loan_rate = source.numeric(world.field(object, "interest_rate"));
    bank.reserve_fraction = source.numeric(world.field(object, "reserve_fraction"));
    bank.total_interest_earned = source.numeric(world.field(object, "total_interest_earned"));
    bank.base_rate = source.numeric(world.field(object, "base_deposit_interest_rate"));
    bank.rate = source.numeric(world.field(object, "deposit_interest_rate"));
    bank.earned_interest = source.numeric(world.field(object, "total_deposit_interest_paid"));
    bank.loan_interest = 0;
    bank.members = members;
    const Row row = banks.size();
    banks.push_back(std::move(bank));
    world.bank_objects.push_back(object);
    world.regions.banks[region] = row;
    return row;
}
const std::vector<InterestPayment>& BankSettlement::pay_interest(World& world) {
    payments.clear();
    for (Row row = 0; row < banks.size(); ++row) settle_interest(world, row, banks[row].members, {});
    return payments;
}
const std::vector<InterestPayment>& BankSettlement::pay_interest(World& world, Row row,
                                                                const std::vector<Row>& members, BankPosting posting) {
    payments.clear();
    if (row != missing) settle_interest(world, row, members, posting);
    return payments;
}
void BankSettlement::settle_interest(World& world, Row row, const std::vector<Row>& members, BankPosting posting) {
        auto& bank = banks[row];
        if (bank.loans_changed) {
            OrderedArithmetic interest;
            for (size_t loan_index : bank.loans) {
                const auto& loan = loans[loan_index];
                if (loan.bank_active)
                    interest.add(loan.rate * (loan.principal - loan.principal_paid), true);
            }
            bank.loan_interest = interest.value();
            bank.loans_changed = false;
        }
        OrderedArithmetic cash;
        for (Row actor : members) {
            double amount = world.actors.cash[actor];
            if (std::abs(amount) > 1e12) throw std::runtime_error("Cash outside supported settlement range");
            cash.add(amount, world.actors.cash_floating[actor]);
        }
        double ratio = bank.total_deposits / std::max(1.0, cash.value());
        bank.rate = bank.base_rate * (ratio < 5 ? 1 : ratio < 10 ? 0.4 : 0.1);
        double cap = std::min(bank.loan_interest * 0.6, std::max(0.0, bank.capital));
        double paid = 0;
        for (auto& deposit : bank.deposits) {
            if (!deposit.active) continue;
            double amount = std::min(deposit.balance * bank.rate, std::max(0.0, cap - paid));
            if (amount <= 0) continue;
            funds.change(deposit.account, amount);
            bank.capital -= amount;
            bank.earned_interest += amount;
            paid += amount;
            payments.push_back({row, deposit.actor_id, amount});
            if (posting.region != missing) {
                Row detail = economic_event_detail(world, {{"funded_from_bank_capital", world.source.add_boolean(true)}});
                record_account_event(world, posting, deposit.actor_id, "bank_deposit_interest", true, amount, detail);
            }
        }
}
BankSettlement::Deposit& BankSettlement::account(World& world, Row bank, Row object) {
    object = world.resolve(object);
    auto& accounts = banks.at(bank);
    auto found = accounts.deposit_by_object.find(object);
    if (found != accounts.deposit_by_object.end()) return accounts.deposits[found->second];
    size_t index = accounts.deposits.size();
    accounts.deposit_by_object.emplace(object, index);
    accounts.deposits.push_back({funds.bind(object), object, missing,
        world.source.integer(world.field(object, "id")), 0, false});
    return accounts.deposits[index];
}
double BankSettlement::deposit_balance(Row bank, Row object) const {
    if (bank == missing) return 0;
    const auto& accounts = banks.at(bank);
    auto found = accounts.deposit_by_object.find(object);
    if (found != accounts.deposit_by_object.end()) return accounts.deposits[found->second].balance;
    return 0;
}
double BankSettlement::migration_available_deposit(Row bank, Row object) const {
    return bank == missing || banks.at(bank).frozen ? 0 : deposit_balance(bank, object);
}
void BankSettlement::relocate_member(Row actor, Row source_bank, Row destination_bank) {
    if (source_bank != missing && source_bank < banks.size()) {
        auto& members = banks[source_bank].members;
        members.erase(std::remove(members.begin(), members.end(), actor), members.end());
    }
    if (destination_bank != missing && destination_bank < banks.size()) {
        auto& members = banks[destination_bank].members;
        if (std::find(members.begin(), members.end(), actor) == members.end()) members.push_back(actor);
    }
}
void BankSettlement::forget_depositor(World&, Row object) {
    for (auto& bank : banks) {
        const auto found = bank.deposit_by_object.find(object);
        if (found == bank.deposit_by_object.end()) continue;
        auto& deposit = bank.deposits[found->second];
        if (std::abs(deposit.balance) > 1e-9) continue;
        deposit.active = false;
        bank.deposit_by_object.erase(found);
    }
}
double BankSettlement::accessible_deposits(Row bank, Row object) const {
    if (bank == missing) return 0;
    double balance = std::max(0.0, deposit_balance(bank, object));
    return banks.at(bank).frozen ? std::min(balance, banks.at(bank).withdrawal_cap) : balance;
}
double BankSettlement::liquid_cash(World&, Row, Row object) {
    return funds.cash(funds.bind(object));
}
void BankSettlement::change_cash(World&, Row, Row object, double delta) {
    funds.change(funds.bind(object), delta);
}
void BankSettlement::record_account_event(World& world, BankPosting posting, uint64_t actor, std::string_view kind,
                                         bool credit, double amount, Row detail) const {
    Row tile = world.regions.objects[posting.region];
    EconomicEvent event{kind, posting.turn, std::nullopt, std::nullopt};
    if (credit) event.recipient = actor;
    else event.payer = actor;
    event.amount = amount;
    event.asset = world.source.add_text("bank:" + std::string(world.region_name(posting.region)));
    event.detail = detail;
    record_economic_event(world, tile, event);
}
double BankSettlement::move_deposit(World& world, Row row, Row object, double requested, bool withdrawal,
                                   BankPosting posting) {
    auto& value = account(world, row, object);
    auto& bank = banks[row];
    double cash = funds.cash(value.account);
    double balance = value.balance;
    double total = bank.total_deposits;
    double limit = bank.frozen ? std::min(balance, bank.withdrawal_cap) : balance;
    double settled = withdrawal ? std::clamp(requested, 0.0, std::max(0.0, limit)) : requested;
    if (settled <= 0) return 0;
    if (!withdrawal && settled > cash) throw std::runtime_error("Deposit exceeds native cash");
    double cash_change = withdrawal ? settled : -settled;
    funds.change(value.account, cash_change);
    value.balance -= cash_change;
    value.dirty = true;
    bank.total_deposits -= cash_change;
    if (posting.region != missing) {
        auto& source = world.source;
        Row detail = economic_event_detail(world, {
            {"requested_amount", source.add_number(requested)}, {"settled_amount", source.add_number(settled)},
            {"reason", source.add_text(posting.reason)},
            {"cash_before", source.add_number(cash)}, {"cash_after", source.add_number(funds.cash(value.account))},
            {"deposit_before", source.add_number(balance)}, {"deposit_after", source.add_number(value.balance)},
            {"bank_deposits_before", source.add_number(total)}, {"bank_deposits_after", source.add_number(bank.total_deposits)},
        });
        if (withdrawal) {
            world.dictionary_put(detail, "bank_frozen", source.add_boolean(bank.frozen));
            world.dictionary_put(detail, "frozen_withdrawal_cap",
                bank.frozen ? source.add_number(bank.withdrawal_cap) : source.add_null());
        }
        record_account_event(world, posting, value.actor_id, withdrawal ? "bank_withdrawal" : "bank_deposit",
                             withdrawal, settled, detail);
    }
    return settled;
}
double BankSettlement::withdraw(World& world, Row bank, Row object, double amount, BankPosting posting) {
    return move_deposit(world, bank, object, amount, true, posting);
}
void BankSettlement::deposit(World& world, Row bank, Row object, double amount, BankPosting posting) {
    move_deposit(world, bank, object, amount, false, posting);
}
double BankSettlement::transfer_deposit(World& world, Row row, Row from, Row to, double amount,
                                        BankPosting posting) {
    if (row == missing || from == missing || to == missing || amount <= 0) return 0;
    from = world.resolve(from);
    to = world.resolve(to);
    if (from == to) return 0;
    auto& bank = banks.at(row);
    const auto source = bank.deposit_by_object.find(from);
    if (source == bank.deposit_by_object.end()) return 0;
    const size_t source_index = source->second;
    size_t destination_index;
    const auto destination = bank.deposit_by_object.find(to);
    if (destination == bank.deposit_by_object.end()) {
        account(world, row, to);
        destination_index = bank.deposit_by_object.at(to);
    } else destination_index = destination->second;
    const double moved = std::min(std::max(0.0, amount),
                                  std::max(0.0, bank.deposits[source_index].balance));
    if (moved <= 0) return 0;
    bank.deposits[source_index].balance -= moved;
    bank.deposits[destination_index].balance += moved;
    bank.deposits[source_index].dirty = true;
    bank.deposits[destination_index].dirty = true;
    if (posting.region != missing) {
        const Row source_id = world.field(from, "id");
        const Row destination_id = world.field(to, "id");
        Row debit = economic_event_detail(world, {
            {"deposit_transfer", world.source.add_boolean(true)},
            {"counterparty_id", world.source.add_integer(int64_t(world.source.integer(destination_id)))},
        });
        Row credit = economic_event_detail(world, {
            {"deposit_transfer", world.source.add_boolean(true)},
            {"counterparty_id", world.source.add_integer(int64_t(world.source.integer(source_id)))},
        });
        const uint64_t source_actor = world.source.integer(source_id);
        const uint64_t destination_actor = world.source.integer(destination_id);
        record_account_event(world, posting, source_actor, "estate_deposit_transfer", false, moved, debit);
        record_account_event(world, posting, destination_actor, "estate_deposit_transfer", true, moved, credit);
    }
    return moved;
}
void BankSettlement::mark_borrower_loans_dirty(Row borrower) {
    if (dirty_borrower_set.insert(borrower).second) dirty_borrowers.push_back(borrower);
}
void BankSettlement::save(World& world) {
    auto& source = world.source;
    for (Row bank_row = 0; bank_row < banks.size(); ++bank_row) {
        auto& bank = banks[bank_row];
        world.source.set_number(world.field(bank.object, "capital"), bank.capital);
        world.source.set_number(world.field(bank.object, "total_deposits"), bank.total_deposits);
        world.source.set_number(world.field(bank.object, "deposit_interest_rate"), bank.rate);
        world.source.set_number(world.field(bank.object, "total_deposit_interest_paid"), bank.earned_interest);
        if (bank.loans_changed || world.source.numeric(world.field(bank.object, "total_liabilities")) != bank.liabilities)
            world.source.set_number(world.field(bank.object, "total_liabilities"), bank.liabilities);
        if (world.source.numeric(world.field(bank.object, "total_interest_earned")) != bank.total_interest_earned)
            world.source.set_number(world.field(bank.object, "total_interest_earned"), bank.total_interest_earned);
        std::vector<Row> loan_references;
        loan_references.reserve(bank.loans.size());
        for (size_t loan_index : bank.loans) {
            auto& loan = loans[loan_index];
            if (!loan.bank_active) continue;
            if (loan.object == missing) {
                Row fields = source.add_collection('o', {});
                source.put(fields, "bank", world.reference(world.bank_objects[bank_row]));
                source.put(fields, "agent", world.reference(loan.borrower));
                source.put(fields, "principle", source.add_number(loan.principal));
                source.put(fields, "interest_rate", source.add_number(loan.rate));
                source.put(fields, "interest_paid", loan.dirty ? source.add_number(loan.interest_paid) : source.add_integer(0));
                source.put(fields, "principle_paid", loan.dirty ? source.add_number(loan.principal_paid) : source.add_integer(0));
                source.put(fields, "num_payments", source.add_integer(int64_t(loan.payments)));
                loan.object = world.resolve(world.new_instance("econsim_trade_money.Loan", fields));
                loan.dirty = false;
            } else if (loan.dirty) {
                source.set_number(world.field(loan.object, "interest_paid"), loan.interest_paid);
                source.set_number(world.field(loan.object, "principle_paid"), loan.principal_paid);
                loan.dirty = false;
            }
            loan_references.push_back(world.reference(loan.object));
        }
        Row bank_loans = source.field(world.resolve(world.field(bank.object, "loans")), "items");
        source.replace_children(bank_loans, loan_references);
        Row items = missing, keys = missing;
        bool has_removed_accounts = false;
        for (const auto& deposit : bank.deposits) has_removed_accounts |= !deposit.active;
        if (has_removed_accounts) {
            Row dictionary = world.field(bank.object, "deposits");
            items = source.field(world.resolve(dictionary), "items");
            keys = source.field(world.resolve(dictionary), "insertion_keys");
            std::vector<Row> pairs, ordered;
            pairs.reserve(bank.deposits.size());
            ordered.reserve(bank.deposits.size());
            for (auto& deposit : bank.deposits) {
                if (!deposit.active) continue;
                Row key = world.reference(deposit.object);
                Row value = deposit.value_cell;
                if (value == missing || deposit.dirty) value = source.add_number(deposit.balance);
                pairs.push_back(source.add_collection('l', {key, value}));
                ordered.push_back(key);
                deposit.value_cell = value;
                deposit.dirty = false;
            }
            source.replace_children(items, pairs);
            source.replace_children(keys, ordered);
            continue;
        }
        for (auto& deposit : bank.deposits) {
            if (!deposit.active) continue;
            if (deposit.value_cell != missing) {
                if (deposit.dirty) source.set_number(deposit.value_cell, deposit.balance);
            } else {
                if (items == missing) {
                    Row dictionary = world.field(bank.object, "deposits");
                    items = source.field(world.resolve(dictionary), "items");
                    keys = source.field(world.resolve(dictionary), "insertion_keys");
                }
                Row reference = world.source.add_collection('o', {});
                world.source.put(reference, "ref", world.source.field(deposit.object, "id"));
                Row amount = world.source.add_number(deposit.balance);
                world.source.append_child(items, world.source.add_collection('l', {reference, amount}));
                world.source.append_child(keys, reference);
                deposit.value_cell = amount;
            }
            deposit.dirty = false;
        }
    }
    for (Row borrower : dirty_borrowers) {
        std::vector<Row> active;
        const auto found = loans_by_borrower.find(borrower);
        if (found != loans_by_borrower.end()) {
            active.reserve(found->second.size());
            for (size_t loan_index : found->second) {
                const auto& loan = loans[loan_index];
                if (loan.borrower_active) {
                    if (loan.object == missing) throw std::runtime_error("Active loan missing save-boundary object");
                    active.push_back(world.reference(loan.object));
                }
            }
        }
        world.set_attribute(borrower, "loans", world.new_list(active));
    }
    dirty_borrowers.clear();
    dirty_borrower_set.clear();
    for (Row borrower : dirty_borrow_turn_order) {
        world.set_attribute(borrower, "credit_last_unprofitable_borrow_turn",
                            world.source.add_integer(last_unprofitable_borrow_turn[borrower]));
    }
    dirty_borrow_turn_order.clear();
    last_unprofitable_borrow_turn.clear();
}
double BankSettlement::equity(Row row) const {
    if (row == missing) return 0;
    const auto& bank = banks.at(row);
    return bank.capital + bank.total_deposits - bank.liabilities;
}
void BankSettlement::subscribe_capital(Row row, double amount) {
    if (row == missing || amount <= 0) return;
    banks.at(row).capital += amount;
}
double BankSettlement::loan_rate(Row row) const {
    return banks.at(row).loan_rate;
}
bool BankSettlement::is_frozen(Row row) const {
    return banks.at(row).frozen;
}
}
