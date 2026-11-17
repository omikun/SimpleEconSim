#include "market_clearing.hpp"
#include <iomanip>
#include <iostream>

int main() {
    auto result = coc::clear_discriminatory(
        {{9, 9, 3, 3.0}, {5, 5, 2, 4.0}},
        {{2, 2, 4, 5.0, 16.0}, {4, 4, 3, 4.0, 8.0}}, 7);
    std::cout << std::setprecision(17) << result.units << ' ' << result.paid << '\n';
    for (const auto& fill : result.fills)
        std::cout << fill.buyer_id << ' ' << fill.seller_id << ' '
                  << fill.quantity << ' ' << fill.unit_price << '\n';
}
