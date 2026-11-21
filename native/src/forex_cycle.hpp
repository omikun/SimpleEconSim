#pragma once
#include "world.hpp"
#include <string>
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
    std::vector<Row> actor_row_by_object, region_row_by_object;
    std::unordered_map<std::string, Row> region_by_name;
    std::vector<std::string> currency_names;
    std::unordered_map<std::string, Row> currency_rows;
    std::vector<std::vector<double>> wallet_balances;
    Row actor_row(Row object) const;
    Row region_row(Row object) const;
    Row ensure_currency_row(std::string_view currency);
    void load_wallets();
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
