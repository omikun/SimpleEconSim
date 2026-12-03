#pragma once

namespace coc {
enum class MarketGoodKind { Wood, Furniture, IndustrialInput, Other };
struct GoodsOrderInputs {
    MarketGoodKind kind;
    double price, food_price, stock, remaining_cash, multiplier, desired;
    double input_units, production_units, input_cost, setup_units, wage;
    int employees;
    bool corporate, government, employee, lord, output_good, output_government, input_good, setup_good, closed;
};
// Local non-trader, non-food orders with abundance and planning disabled.
double goods_bid(const GoodsOrderInputs& input);
double goods_offer(const GoodsOrderInputs& input);
}
