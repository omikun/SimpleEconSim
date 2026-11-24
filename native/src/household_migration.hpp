#pragma once
#include "bank_settlement.hpp"
#include "households.hpp"
#include "foraging.hpp"
#include "market_results.hpp"
#include "trace_writer.hpp"

namespace coc {
class HouseholdMigration {
public:
    HouseholdMigration(World& world, BankSettlement& banks, ActorOrder& order, Households& households)
        : world(world), banks(banks), order(order), households(households) {}
    void arrive(uint64_t turn);
    void plan(uint64_t turn, const Nutrition& nutrition, const Foraging& foraging,
              const FarmOpening& farms, const MarketResults& market_results,
              RecordWriter& evidence);
private:
    World& world;
    BankSettlement& banks;
    ActorOrder& order;
    Households& households;
};
}
