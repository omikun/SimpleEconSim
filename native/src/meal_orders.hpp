#pragma once
#include "bank_settlement.hpp"
#include "farm_market_view.hpp"
#include "households.hpp"
#include "market_clearing.hpp"

namespace coc {
struct MealOrders { std::vector<MarketBuyOrder> buyers; std::vector<MarketSellOrder> sellers; };
MealOrders generate_meal_orders(World& world, const ActorOrder& order,
                                const Households& households, const Nutrition& nutrition,
                                const FarmMarketView& farms, BankSettlement& banks,
                                Row region, double reference);
}
