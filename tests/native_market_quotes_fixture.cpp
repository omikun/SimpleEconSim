#include "market_quotes.hpp"
#include <iomanip>
#include <iostream>

int main() {
    double ref, stock, maximum, hungry, lower, upper;
    std::cout << std::setprecision(17);
    while (std::cin >> ref >> stock >> maximum >> hungry >> lower >> upper) {
        auto terms = coc::market_ask_terms(ref, stock, maximum, hungry, lower, upper);
        std::cout << terms.price << ' ' << terms.scarcity << ' ' << terms.urgency << ' ' << terms.multiplier << '\n';
    }
}
