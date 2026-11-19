#pragma once
#include "nutrition.hpp"
#include "random.hpp"
#include "wealth.hpp"

namespace coc {
class Mortality {
public:
    Mortality(World& world, RandomCache& random, Nutrition& nutrition,
              BankSettlement& banks, Wealth& wealth);
    bool attempt(Row region, Row actor_row, uint64_t turn,
                 double cost_of_living, size_t current_population,
                 double carrying_capacity, bool* died_of_starvation = nullptr,
                 double* government_inheritance = nullptr);
private:
    World& world;
    RandomCache& random;
    Nutrition& nutrition;
    BankSettlement& banks;
    Wealth& wealth;
};
}
