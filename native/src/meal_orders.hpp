#pragma once
#include "bank_settlement.hpp"
#include "farm_market_view.hpp"
#include "households.hpp"
#include "market_clearing.hpp"
#include "market_settlement.hpp"
#include "trace_writer.hpp"
#include "market_results.hpp"
#include "market_imports.hpp"

namespace coc {
enum class FoodAuction { BeforePayroll, AfterPayroll };
struct MealOrders {
    std::vector<MarketBuyOrder> buyers;
    std::vector<MarketSellOrder> sellers;
    std::vector<double> trader_food_targets;
    Row first_actor = missing;
    uint32_t food_good = missing;
};
MealOrders generate_meal_orders(World& world, const ActorOrder& order,
                                const Households& households, const Nutrition& nutrition,
                                const FarmMarketView& farms, BankSettlement& banks,
                                Row region, double reference, uint32_t food_good = missing,
                                FoodAuction phase = FoodAuction::AfterPayroll, uint64_t turn = 0);
void quote_meal_bids(const World& world, const Nutrition& nutrition, MealOrders& orders,
                     double reference, FoodAuction phase);
double public_food_surplus(const World& world, const Households& households,
                           const Nutrition& nutrition, const FarmMarketView& farms, Row actor,
                           bool emergency = false);
double protected_food_target(const World& world, const Households& households,
                             const Nutrition& nutrition, const FarmMarketView& farms, Row actor,
                             bool emergency = false);
MarketClearResult clear_meal_orders(World& world, MealOrders orders,
                                   WorldMarketSettlement& settlement,
                                   RecordWriter* evidence = nullptr, uint64_t turn = 0,
                                   MarketResults* results = nullptr);
}
