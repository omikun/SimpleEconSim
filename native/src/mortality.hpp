#pragma once
#include "nutrition.hpp"
#include "random.hpp"
#include "institution_food.hpp"
#include "wealth.hpp"

namespace coc {
class TradeRoutes;
class Funds;
void liquidate_firm_wage_arrears(World& world, Funds& funds, Row region, Row firm_row);
class Mortality {
public:
    Mortality(World& world, RandomCache& random, Nutrition& nutrition,
              BankSettlement& banks, Wealth& wealth, InstitutionFood& institutions);
    bool attempt(Row region, Row actor_row, uint64_t turn,
                 double cost_of_living, size_t current_population,
                 double carrying_capacity, bool* died_of_starvation = nullptr,
                 double* government_inheritance = nullptr,
                 TradeRoutes* trade_routes = nullptr);
private:
    World& world;
    RandomCache& random;
    Nutrition& nutrition;
    BankSettlement& banks;
    Wealth& wealth;
    InstitutionFood& institutions;
};
}
