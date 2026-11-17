#include "bank_settlement.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <stdexcept>
#include <unordered_map>

namespace coc {
BankSettlement::BankSettlement(World& world) {
    auto& source = world.source;
    std::unordered_map<Row, Row> actor_rows;
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) actor_rows.emplace(world.actors.objects[actor], actor);
    for (Row object : world.bank_objects) {
        Bank bank;
        bank.object = object;
        bank.capital = source.numeric(world.field(object, "capital"));
        bank.total_deposits = source.numeric(world.field(object, "total_deposits"));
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
            Row cash = world.field(person, "cash");
            auto row = actor_rows.find(person);
            bank.deposits.push_back({cash, row == actor_rows.end() ? missing : row->second,
                source.integer(world.field(person, "id")), balances.at(person), source.numeric(cash)});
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
    for (Row row = 0; row < banks.size(); ++row) {
        auto& bank = banks[row];
        OrderedArithmetic cash;
        for (Row actor : bank.members) {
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
            if (deposit.actor_row != missing) {
                world.actors.cash[deposit.actor_row] += amount;
                world.actors.cash_floating[deposit.actor_row] = 1;
                deposit.cash = world.actors.cash[deposit.actor_row];
            } else deposit.cash += amount;
            bank.capital -= amount;
            bank.earned_interest += amount;
            paid += amount;
            payments.push_back({row, deposit.actor_id, amount});
        }
    }
    return payments;
}
void BankSettlement::save(World& world) const {
    for (const auto& bank : banks) {
        world.source.set_number(world.field(bank.object, "capital"), bank.capital);
        world.source.set_number(world.field(bank.object, "deposit_interest_rate"), bank.rate);
        world.source.set_number(world.field(bank.object, "total_deposit_interest_paid"), bank.earned_interest);
        for (const auto& deposit : bank.deposits) {
            if (world.source.numeric(deposit.cash_cell) != deposit.cash)
                world.source.set_number(deposit.cash_cell, deposit.cash);
        }
    }
}
}
