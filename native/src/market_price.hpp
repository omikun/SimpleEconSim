#pragma once
#include <cstdint>
#include <vector>

namespace coc {
struct PaidPrice { int64_t turn; double units, paid; };
struct PriceInputs {
    double reference, demand_ratio, max_inventory, average_inventory;
    double input_units, input_price, output_units;
    double half_life = 3;
    int64_t turn = 0, window = 12;
    bool abundance = false;
    bool low_floor = false;
    double cpi_scale = 1.0;
    double max_affordable_bid = 0.0;
    std::vector<PaidPrice> observations;
};
double update_market_reference(const PriceInputs& input);
double decay_market_price(double price, double input_units, double input_price,
                          double output_units, bool abundance, bool low_floor = false);
void record_paid_price(std::vector<PaidPrice>& observations, int64_t turn,
                       double quantity, double paid, int64_t window);
}
