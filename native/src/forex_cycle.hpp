#pragma once
#include "world.hpp"
#include <unordered_map>

namespace coc {
class ActorOrder;
// Executes the bank-backed FX desk leg after regional goods markets.
class ForexCycle {
public:
    ForexCycle(World& world, const ActorOrder& order);
    void settle(uint64_t turn);
    void update_quotes(const std::vector<double>& living_costs);
private:
    World& world;
    const ActorOrder& actor_order;
    std::unordered_map<Row, Row> actor_rows;
    Row get(Row object, std::string_view key) const;
    double number(Row object, std::string_view key, double fallback = 0) const;
    void set(Row object, std::string_view key, Row value);
    void write_number(Row object, std::string_view key, double value);
    double wallet(Row actor, std::string_view currency) const;
    void wallet_set(Row actor, std::string_view currency, double amount);
    double sell_fx(Row region, Row bank, Row actor, std::string_view currency, double amount, double rate, uint64_t turn,
                   bool trader_revenue = false);
    double buy_fx(Row region, Row bank, Row actor, std::string_view currency, double amount, double rate, uint64_t turn);
    void cycle_desk(Row region, Row desk, std::string other, uint64_t turn);
    void convert_resident_wallets(Row region, Row bank, uint64_t turn);
};
}
