#pragma once
#include "bank_settlement.hpp"
#include "households.hpp"
#include "market_sales.hpp"

namespace coc {
class CashObligations;
class WorkAllocation;
struct MarketOutlook { bool available, known; double value; };
// Native assessment of people with no working eligibility or a cash employer.
// Other productive forecasts return available=false until those systems port.
MarketOutlook household_credit_outlook(World& world, const BankSettlement& banks,
                                       const CashObligations& obligations,
                                       const Households& households, const Nutrition& nutrition,
                                       const WorkAllocation& work,
                                       Row actor, uint64_t turn, double food_price,
                                       const MarketSales* sales = nullptr);
MarketOutlook corporate_credit_outlook(World& world, const BankSettlement& banks,
                                       const WorkAllocation& work, const MarketSales& sales,
                                       Row actor, uint64_t turn);
}
