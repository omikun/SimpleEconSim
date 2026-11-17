#include "market_food.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
namespace {
double positive_floor_divide(double value, double divisor) {
    // Python's float // first computes the remainder and then corrects the
    // quotient; floor(value / divisor) differs at some binary boundaries.
    double remainder = std::fmod(value, divisor);
    double quotient = (value - remainder) / divisor;
    double result = std::floor(quotient);
    return quotient - result > 0.5 ? result + 1 : result;
}
}
FoodBid household_food_bid(const HouseholdDemand& demand, double independent_inputs,
                           double price, double cash, bool include_inputs) {
    double desired = demand.desired;
    if (include_inputs && !demand.dependent_order) desired += independent_inputs;
    double budget = std::min(std::max(0.0, cash), std::max(0.0, price) * 1.75);
    return {budget ? std::min(std::ceil(desired), std::max(0.0, std::floor(cash / budget))) : 0.0, budget};
}
double protected_household_food(const HouseholdDemand& demand, double local_food,
                                double independent_inputs) {
    double other_food = demand.available - std::max(0.0, local_food);
    return std::max(0.0, demand.target + independent_inputs - other_food);
}
double food_surplus(double local_food, double protected_units) {
    return std::max(0.0, std::floor(local_food - protected_units));
}
double production_food_bid(const HouseholdDemand& meal, double local_food,
                           double independent_inputs, double price, double remaining_cash) {
    double usable = std::max(0.0, local_food - meal.target);
    double missing = std::max(0.0, independent_inputs - usable);
    double spendable = std::max(0.0, remaining_cash - meal.meal_gap * price * 1.75);
    return std::min(std::ceil(missing), positive_floor_divide(spendable, std::max(.001, price * 1.75)));
}
}
