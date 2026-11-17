#include "market_food.hpp"
#include <iomanip>
#include <iostream>
int main() {
    double gap, target, local, inputs, price, cash;
    std::cout << std::setprecision(17);
    while (std::cin >> gap >> target >> local >> inputs >> price >> cash) {
        coc::HouseholdDemand demand{}; demand.meal_gap = gap; demand.target = target;
        std::cout << coc::production_food_bid(demand, local, inputs, price, cash) << '\n';
    }
}
