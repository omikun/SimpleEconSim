#include "bank_settlement.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <stdexcept>
#include <unordered_map>

namespace coc {
BankSettlement::BankSettlement(World& world, Funds& accounts) : funds(accounts) {
    auto& source = world.source;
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
        OrderedArithmetic interest;
        Row loans = source.field(world.resolve(world.field(object, "loans")), "items");
        for (uint32_t i = 0; i < source.nodes[loans].count; ++i) {
            Row loan = world.resolve(source.child(loans, i));
            double remaining = source.numeric(world.field(loan, "principle")) - source.numeric(world.field(loan, "principle_paid"));
            interest.add(source.numeric(world.field(loan, "interest_rate")) * remaining, true);
        }
        bank.loan_interest = interest.value();
        Row deposits = source.field(world.resolve(world.field(object, "deposits")), "items");
        // Canonical snapshots sort dictionary entries and retain the true insertion
        // order separately. Payment caps make the original order consequential.
        Row keys = source.field(world.resolve(world.field(object, "deposits")), "insertion_keys");
        std::unordered_map<Row, double> balances;
        for (uint32_t i = 0; i < source.nodes[deposits].count; ++i) {
            Row pair = source.child(deposits, i);
            balances.emplace(world.resolve(source.child(pair, 0)), source.numeric(source.child(pair, 1)));
        }
        for (uint32_t i = 0; i < source.nodes[keys].count; ++i) {
            Row person = world.resolve(source.child(keys, i));
            bank.deposits.push_back({funds.bind(person), person, source.integer(world.field(person, "id")), balances.at(person)});
        }
        for (Row region = 0; region < world.regions.objects.size(); ++region) {
            if (world.regions.banks[region] != banks.size()) continue;
            for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i)
                bank.members.push_back(i);
        }
        banks.push_back(std::move(bank));
    }
    size_t count = 0;
    for (const auto& bank : banks) count += bank.deposits.size();
    payments.reserve(count);
}
const std::vector<InterestPayment>& BankSettlement::pay_interest(World& world) {
    payments.clear();
    for (Row row = 0; row < banks.size(); ++row) settle_interest(world, row, banks[row].members);
    return payments;
}
const std::vector<InterestPayment>& BankSettlement::pay_interest(World& world, Row row, const std::vector<Row>& members) {
    payments.clear();
    if (row != missing) settle_interest(world, row, members);
    return payments;
}
void BankSettlement::settle_interest(World& world, Row row, const std::vector<Row>& members) {
        auto& bank = banks[row];
        if (bank.loans_changed) {
            OrderedArithmetic interest;
            Row loans = world.source.field(world.resolve(world.field(bank.object, "loans")), "items");
            for (uint32_t i = 0; i < world.source.nodes[loans].count; ++i) {
                Row loan = world.resolve(world.source.child(loans, i));
                interest.add(world.source.numeric(world.field(loan, "interest_rate")) *
                             (world.source.numeric(world.field(loan, "principle")) -
                              world.source.numeric(world.field(loan, "principle_paid"))), true);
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
            double amount = std::min(deposit.balance * bank.rate, std::max(0.0, cap - paid));
            if (amount <= 0) continue;
            funds.change(deposit.account, amount);
            bank.capital -= amount;
            bank.earned_interest += amount;
            paid += amount;
            payments.push_back({row, deposit.actor_id, amount});
        }
}
BankSettlement::Deposit& BankSettlement::account(World& world, Row bank, Row object) {
    object = world.resolve(object);
    for (auto& value : banks.at(bank).deposits) if (value.object == object) return value;
    banks[bank].deposits.push_back({funds.bind(object), object, world.source.integer(world.field(object, "id")), 0});
    return banks[bank].deposits.back();
}
double BankSettlement::deposit_balance(Row bank, Row object) const {
    if (bank == missing) return 0;
    for (const auto& value : banks.at(bank).deposits) if (value.object == object) return value.balance;
    return 0;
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
double BankSettlement::withdraw(World& world, Row bank, Row object, double amount) {
    auto& value = account(world, bank, object);
    double limit = banks[bank].frozen ? std::min(value.balance, banks[bank].withdrawal_cap) : value.balance;
    double settled = std::clamp(amount, 0.0, std::max(0.0, limit));
    value.balance -= settled;
    banks[bank].total_deposits -= settled;
    change_cash(world, bank, object, settled);
    return settled;
}
void BankSettlement::deposit(World& world, Row bank, Row object, double amount) {
    auto& value = account(world, bank, object);
    if (amount <= 0) return;
    if (amount > liquid_cash(world, bank, object)) throw std::runtime_error("Deposit exceeds native cash");
    value.balance += amount;
    banks[bank].total_deposits += amount;
    change_cash(world, bank, object, -amount);
}
void BankSettlement::save(World& world) const {
    for (const auto& bank : banks) {
        world.source.set_number(world.field(bank.object, "capital"), bank.capital);
        world.source.set_number(world.field(bank.object, "total_deposits"), bank.total_deposits);
        world.source.set_number(world.field(bank.object, "deposit_interest_rate"), bank.rate);
        world.source.set_number(world.field(bank.object, "total_deposit_interest_paid"), bank.earned_interest);
        if (bank.loans_changed || world.source.numeric(world.field(bank.object, "total_liabilities")) != bank.liabilities)
            world.source.set_number(world.field(bank.object, "total_liabilities"), bank.liabilities);
        if (world.source.numeric(world.field(bank.object, "total_interest_earned")) != bank.total_interest_earned)
            world.source.set_number(world.field(bank.object, "total_interest_earned"), bank.total_interest_earned);
        Row dictionary = world.field(bank.object, "deposits");
        Row items = world.source.field(world.resolve(dictionary), "items");
        Row keys = world.source.field(world.resolve(dictionary), "insertion_keys");
        for (const auto& deposit : bank.deposits) {
            Row value = missing;
            for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
                Row pair = world.source.child(items, i);
                if (world.resolve(world.source.child(pair, 0)) == deposit.object) { value = world.source.child(pair, 1); break; }
            }
            if (value != missing) world.source.set_number(value, deposit.balance);
            else {
                Row reference = world.source.add_collection('o', {});
                world.source.put(reference, "ref", world.source.field(deposit.object, "id"));
                Row amount = world.source.add_number(deposit.balance);
                world.source.append_child(items, world.source.add_collection('l', {reference, amount}));
                world.source.append_child(keys, reference);
            }
        }
    }
}
double BankSettlement::equity(Row row) const {
    if (row == missing) return 0;
    const auto& bank = banks.at(row);
    return bank.capital + bank.total_deposits - bank.liabilities;
}
}
