#pragma once
#include "world.hpp"
#include "bank_settlement.hpp"
#include "reproduction.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace coc {
struct FrontierClaimEvent {
    Row region = missing;
    std::string tile, nation;
    uint64_t origin_count = 0, population = 0;
    bool joined = false, repelled = false;
};

class FrontierClaims {
public:
    std::vector<FrontierClaimEvent> apply(World& world, BankSettlement& banks,
                                          Reproduction& reproduction, ActorOrder& order, uint64_t turn);
private:
    static void append(World& world, Row list, Row value);
    static void connect_desks(World& world, Row region, Row neighbor, uint64_t turn);
    static void update_membership(World& world, Row region, Row nation, Row province);
};
}
