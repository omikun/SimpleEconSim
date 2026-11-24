#pragma once
#include "bank_settlement.hpp"
#include "households.hpp"

namespace coc {
class HouseholdMigration {
public:
    HouseholdMigration(World& world, BankSettlement& banks, ActorOrder& order, Households& households)
        : world(world), banks(banks), order(order), households(households) {}
    void arrive(uint64_t turn);
private:
    World& world;
    BankSettlement& banks;
    ActorOrder& order;
    Households& households;
};
}
