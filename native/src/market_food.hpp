#pragma once
#include "households.hpp"

namespace coc {
struct FoodBid { double quantity, unit_budget; };
FoodBid household_food_bid(const HouseholdDemand& demand, double independent_inputs,
                           double price, double cash, bool include_inputs);
double protected_household_food(const HouseholdDemand& demand, double local_food,
                                double independent_inputs);
double food_surplus(double local_food, double protected_units);
double production_food_bid(const HouseholdDemand& meal, double local_food,
                           double independent_inputs, double price, double remaining_cash);
}
