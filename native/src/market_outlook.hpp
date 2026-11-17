#pragma once
#include "bank_settlement.hpp"
#include "households.hpp"
#include "market_sales.hpp"

namespace coc {
struct MarketOutlook { bool available, known; double value; };
// Native assessment of people with no working eligibility or a cash employer.
// Other productive forecasts return available=false until those systems port.
MarketOutlook household_credit_outlook(World& world, const BankSettlement& banks,
                                       const Households& households, const Nutrition& nutrition,
                                       Row actor, uint64_t turn, double food_price,
                                       const MarketSales* sales = nullptr);
}
