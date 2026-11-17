#include "market_price.hpp"
#include <iomanip>
#include <iostream>

int main() {
    coc::PriceInputs input;
    int abundance, count;
    std::cout << std::setprecision(17);
    while (std::cin >> input.reference >> input.demand_ratio >> input.max_inventory >> input.average_inventory
           >> input.input_units >> input.input_price >> input.output_units >> input.half_life >> input.turn
           >> input.window >> abundance >> count) {
        input.abundance = abundance; input.observations.clear();
        for (int i = 0; i < count; ++i) {
            coc::PaidPrice row{}; std::cin >> row.turn >> row.units >> row.paid;
            input.observations.push_back(row);
        }
        std::cout << coc::update_market_reference(input) << ' '
                  << coc::decay_market_price(input.reference, input.input_units, input.input_price,
                                             input.output_units, input.abundance) << '\n';
    }
}
