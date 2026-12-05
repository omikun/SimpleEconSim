#include "market_price.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
double update_market_reference(const PriceInputs& input) {
    double ratio = input.demand_ratio;
    double raw = std::clamp(1.0 - input.average_inventory / std::max(.1, input.max_inventory * .5), -.6, 1.0);
    double scarcity = raw > 0 ? raw * std::clamp((ratio - 1.0) / .5, 0.0, 1.0)
                              : raw * std::clamp(1.15 - ratio, 0.0, 1.0);
    double influence = std::clamp(.25 * std::tanh(ratio - 1.0) + .30 * scarcity, -.35, .50);
    double target = input.reference * (1.0 + influence);
    double result = input.reference + (target - input.reference) * .25;
    double half_life = std::max(.01, input.half_life);
    int64_t window = std::max<int64_t>(1, input.window);
    OrderedArithmetic weighted, total_weight;
    double max_weight = 0;
    bool present = false;
    for (const auto& observation : input.observations) {
        int64_t age = input.turn - observation.turn;
        if (age < 0 || age >= window || observation.units <= 0) continue;
        double weight = std::pow(2.0, -double(age) / half_life);
        weighted.add((observation.paid / observation.units) * weight, true);
        total_weight.add(weight, true);
        max_weight = std::max(max_weight, weight);
        present = true;
    }
    if (present) {
        double blend = .3 * max_weight;
        result = (1.0 - blend) * result + blend * (weighted.value() / total_weight.value());
    }
    const double down_clamp = input.low_floor ? 0.88 : 0.9125;
    result = std::max(input.reference * down_clamp, std::min(input.reference * 1.125, result));
    if (input.max_affordable_bid > 0.0 && result > input.max_affordable_bid) {
        const double cap = std::max(input.max_affordable_bid, input.reference * 0.95);
        result = std::min(result, cap);
    }
    double cost_floor = input.low_floor ? 0.01 : 1.0;
    if (input.input_units > 0 && input.output_units > 0)
        cost_floor = std::max(input.low_floor ? 0.01 : 0.1, (input.input_units * input.input_price) / input.output_units);
    if (input.abundance) cost_floor = input.low_floor ? 0.01 : 0.1;
    const double cpi_ratio = input.cpi_scale > 0.0 ? input.cpi_scale : 1.0;
    const double price_cap = 100.0 * std::max(1.0, cpi_ratio);
    const double base_floor = input.low_floor ? 0.01 : 0.1;
    const double price_floor = std::max(1e-4, base_floor * std::min(1.0, cpi_ratio));
    return std::clamp(std::max(cost_floor, result), price_floor, price_cap);
}
double decay_market_price(double price, double input_units, double input_price,
                          double output_units, bool abundance, bool low_floor) {
    double cost = low_floor ? 0.01 : 1.0;
    if (input_units > 0 && output_units > 0) cost = std::max(low_floor ? 0.01 : 0.0, (input_units * input_price) / output_units);
    if (abundance) cost = low_floor ? 0.01 : 0.1;
    if (price > cost * 1.05) price = std::max(cost, price * .95);
    return std::max(cost, price);
}
void record_paid_price(std::vector<PaidPrice>& observations, int64_t turn,
                       double quantity, double paid, int64_t window) {
    if (quantity <= 0) return;
    window = std::max<int64_t>(1, window);
    observations.erase(std::remove_if(observations.begin(), observations.end(), [&](const auto& row) {
        return turn - row.turn < 0 || turn - row.turn >= window;
    }), observations.end());
    if (!observations.empty() && observations.back().turn == turn) {
        observations.back().units += quantity;
        observations.back().paid += paid;
    } else observations.push_back({turn, quantity, paid});
}
}
