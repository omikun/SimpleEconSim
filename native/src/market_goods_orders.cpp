#include "market_goods_orders.hpp"
#include "python_floor_divide.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
double goods_bid(const GoodsOrderInputs& v) {
    if (v.closed || v.government) return 0;
    if (v.corporate && v.setup_good) {
        double missing = std::max(0.0, v.setup_units - v.stock);
        double payroll = std::max(0.0, v.wage) * v.employees;
        double available = std::max(0.0, v.remaining_cash - payroll);
        return std::min(missing, std::trunc(python_floor_divide(available, v.price * 1.5)));
    }
    if (!v.employee && v.input_good) {
        double desired = std::max(0.0, v.input_units * 2 * (1 + (v.corporate ? v.employees : 0)) - v.stock);
        if (v.multiplier > 1) desired = std::trunc(desired * v.multiplier);
        double affordable = v.price > 0 ? python_floor_divide(v.remaining_cash, v.price) : desired;
        return std::trunc(std::min(desired, affordable));
    }
    if (v.corporate) return 0;
    if ((v.employee || !v.output_good) && v.remaining_cash > v.price) {
        double spendable = std::max(0.0, v.remaining_cash - 2 * v.food_price);
        if (spendable < v.price) return 0;
        double maximum;
        if (v.kind == MarketGoodKind::IndustrialInput) return 0;
        if (v.kind == MarketGoodKind::Wood) maximum = v.multiplier <= 1.5 ? 2 : std::trunc(2 * std::min(v.multiplier, 2.0));
        else if (v.kind == MarketGoodKind::Furniture) maximum = std::max(2.0, std::trunc(3 * std::min(v.multiplier, 3.0)));
        else {
            if (v.multiplier <= 1.05 && !v.lord) return 0;
            maximum = std::max(2.0, std::trunc(2 * std::min(v.multiplier, 3.0)));
        }
        double space = std::max(0.0, maximum - v.stock);
        if (space <= 0) return 0;
        double desired = (v.kind == MarketGoodKind::Wood && v.multiplier <= 1.5) ? 1.0 : std::min(v.desired, 2.0);
        double base = v.price > 0 ? std::min(desired, std::trunc(python_floor_divide(spendable, v.price))) : desired;
        return std::max(0.0, std::min(std::trunc(std::max(base, base * v.multiplier)), space));
    }
    return 0;
}
double goods_offer(const GoodsOrderInputs& v) {
    if (v.employee) return 0;
    if (!v.output_good && !v.output_government) {
        if (v.government || v.input_good) return 0;
        double stock = std::trunc(v.stock);
        double reserve = v.kind == MarketGoodKind::Wood ? 2 : v.kind == MarketGoodKind::Furniture ? 2 : 0;
        return std::max(0.0, stock - reserve);
    }
    double cost = v.output_good && v.input_units > 0 && v.production_units > 0
                ? v.input_units * v.input_cost / v.production_units : 0;
    return v.price >= cost ? std::max(0.0, v.stock) : 0;
}
}
