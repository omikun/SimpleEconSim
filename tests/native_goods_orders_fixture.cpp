#include "market_goods_orders.hpp"
#include <iomanip>
#include <iostream>
int main() {
    coc::GoodsOrderInputs v{};
    int kind, corp, gov, employee, lord, output, output_gov, input, setup, closed;
    std::cout << std::setprecision(17);
    while (std::cin >> kind >> v.price >> v.food_price >> v.stock >> v.remaining_cash >> v.multiplier >> v.desired
           >> v.input_units >> v.production_units >> v.input_cost >> v.setup_units >> v.wage >> v.employees
           >> corp >> gov >> employee >> lord >> output >> output_gov >> input >> setup >> closed) {
        v.kind = static_cast<coc::MarketGoodKind>(kind);
        v.corporate = corp; v.government = gov; v.employee = employee; v.lord = lord;
        v.output_good = output; v.output_government = output_gov; v.input_good = input;
        v.setup_good = setup; v.closed = closed;
        std::cout << coc::goods_bid(v) << ' ' << coc::goods_offer(v) << '\n';
    }
}
