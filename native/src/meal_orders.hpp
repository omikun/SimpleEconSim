#pragma once
#include "bank_settlement.hpp"
#include "farm_market_view.hpp"
#include "households.hpp"
#include "market_clearing.hpp"
#include "market_settlement.hpp"
#include "trace_writer.hpp"
#include "market_results.hpp"
#include "market_sales.hpp"
#include "market_imports.hpp"

namespace coc {
struct MealOrders { std::vector<MarketBuyOrder> buyers; std::vector<MarketSellOrder> sellers; };
MealOrders generate_meal_orders(World& world, const ActorOrder& order,
                                const Households& households, const Nutrition& nutrition,
                                const FarmMarketView& farms, BankSettlement& banks,
                                Row region, double reference, uint32_t food_good = missing);
double public_food_surplus(const World& world, const Households& households,
                           const Nutrition& nutrition, const FarmMarketView& farms, Row actor);
MarketClearResult clear_meal_orders(World& world, MealOrders orders,
                                   WorldMarketSettlement& settlement,
                                   RecordWriter* evidence = nullptr, uint64_t turn = 0,
                                   MarketResults* results = nullptr, MarketSales* sales = nullptr);
}
