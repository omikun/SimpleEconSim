#pragma once
#include "nutrition.hpp"
#include "random.hpp"
#include "institution_food.hpp"
#include "wealth.hpp"
#include "trace_writer.hpp"

namespace coc {
class TradeRoutes;
class Mortality {
public:
    Mortality(World& world, RandomCache& random, Nutrition& nutrition,
              BankSettlement& banks, Wealth& wealth, InstitutionFood& institutions);
    bool attempt(Row region, Row actor_row, uint64_t turn,
                 double cost_of_living, size_t current_population,
                 double carrying_capacity, bool* died_of_starvation = nullptr,
                 double* government_inheritance = nullptr,
                 TradeRoutes* trade_routes = nullptr,
                 bool rng_audit = false, RecordWriter* evidence = nullptr);
    bool last_death_was_disease() const { return last_death_disease; }
    void save(World& world);
private:
    struct DeathRecord {
        Row object;
        std::string cause;
        uint64_t turn;
        std::string region_name;
    };
    World& world;
    RandomCache& random;
    Nutrition& nutrition;
    BankSettlement& banks;
    Wealth& wealth;
    InstitutionFood& institutions;
    bool last_death_disease = false;
    std::vector<DeathRecord> pending_deaths;
};
}
