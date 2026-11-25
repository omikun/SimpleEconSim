#pragma once
#include "opening.hpp"
#include "nutrition.hpp"
#include "schedule.hpp"
#include "social_status.hpp"
#include "bank_settlement.hpp"
#include <array>

namespace coc {
// Bind history destinations once, then write through row handles. Graph-name
// lookups stay outside the population and inventory reductions.
class CoreHistories {
public:
    CoreHistories(World& world, const TurnSchedule& schedule);
    void append_actor(const World& world, Row actor);
    void begin_population_sample(const World& world, const ActorOrder& order, Row region);
    void begin_region(World& world, const BankSettlement& banks, const ActorOrder& order, Row region);
    void capture_deltas(World& world, const BankSettlement& banks, Row region);
    double net_income(Row actor) const { return delta_cash.at(actor) + delta_deposits.at(actor); }
    void save(World& world) const;
    void sample(World& world, Nutrition& nutrition, BankSettlement& banks,
                const ActorOrder& order, const Opening& opening, SocialStatus& social, Row region, uint64_t turn);
    void close_world(World& world);
    void record_trade_pair(World& world, Row source, Row destination, std::string_view good,
                           int64_t quantity, double value);
    void set_trade_values(Row region, double exports, double imports);
    void set_food_purchased(World& world, Row region, int64_t units);
    void set_food_foraged(World& world, Row region, double units);
    void set_production(Row region, uint32_t good, double units);
    void add_firm_surplus(Row region, double surplus, double variable_capital);
    void record_death(Row region, bool starved, bool disease_attributed);
    void record_infant_fatality(World& world, Row region);
    void set_disease_summary(World& world, Row region, const std::array<uint64_t, 5>& cases,
                             double private_spending, double public_spending, uint64_t untreated);
private:
    struct Constant { Row items; double value; bool floating; };
    struct Good {
        uint32_t id;
        Row population, hungry, cash, inventory, per_capita, gini, price, production, gdp;
        Row recipe;
        double production_this_turn = 0;
    };
    struct Region {
        bool active;
        Row object, bank, charity_account;
        Row population, living_cost, gdp, total_cash, bank_cash, trader_cash, population_rate;
        Row surplus_value, exploitation_rate;
        Row social, unrest, disease, disease_fatalities, tax, forage, faction_support, faction_grievance, tenure, shifts, infants;
        Row source_counters[2], pending_trade[3], trade_flow;
        Row dead_population, dead_starved_population;
        double trade_values[3]{};
        double initial_cost, average_shift = 8, gdp_this_turn = 0;
        double surplus_this_turn = 0, variable_capital_this_turn = 0;
        bool opened = false;
        uint64_t pending_infants = 0;
        uint64_t deaths_this_turn = 0, starved_deaths_this_turn = 0, cumulative_starved_deaths = 0;
        uint64_t disease_fatalities_this_turn = 0;
        std::array<uint64_t, 5> disease_cases{};
        bool disease_summary_set = false;
        std::vector<Good> goods;
        std::vector<Constant> constants;
        std::vector<std::pair<std::string, double>> supports, grievances;
        std::vector<Row> bought;
        std::vector<Row> population_sample_rows;
    };
    std::vector<Region> regions;
    std::vector<double> start_cash, start_deposits, delta_cash, delta_deposits;
    std::vector<uint32_t> employees;
    uint32_t food, wood, furniture, gov;
    std::vector<Row> scratch;
    Row list(World& world, Row object, std::string_view name);
    static Row good_list(World& world, Row object, std::string_view name, std::string_view good);
    static void append(World& world, Row list, double value, bool floating = true);
    static double last(const World& world, Row list, double fallback = 0);
    double gini(World& world, std::vector<Row>& actors,
                const std::vector<std::pair<double, bool>>& extra_cash = {}) const;
    void sample_goods(World& world, Nutrition& nutrition, const ActorOrder& order, Region& region, Row row, uint64_t turn);
    void neutral_records(World& world, const ActorOrder& order, Region& region, Row row, uint64_t turn);
};
}
