#pragma once
#include "bank_settlement.hpp"
#include "cash_obligations.hpp"
#include "charity.hpp"
#include "consumption.hpp"
#include "institution_food.hpp"
#include "opening.hpp"
#include "occupation.hpp"
#include "farm_opening.hpp"
#include "crop_production.hpp"
#include "households.hpp"
#include "water.hpp"
#include "schedule.hpp"
#include "trace_writer.hpp"
#include "core_histories.hpp"
#include "core_closeout.hpp"
#include "work_allocation.hpp"
#include "actor_turn_trace.hpp"
#include "meal_orders.hpp"
#include "market_sales.hpp"
#include "world_market_price.hpp"
#include "trade_routes.hpp"
#include "trade_market_sales.hpp"
#include "forex_cycle.hpp"
#include "reproduction.hpp"
#include "mortality.hpp"
#include "foraging.hpp"
#include "disease_progression.hpp"
#include "household_migration.hpp"
#include <functional>
#include <memory>

namespace coc {
// Integration loop under validation. Core bookkeeping and event parity are
// tracked separately from the already verified numerical mechanisms.
class CoreLoop {
public:
    explicit CoreLoop(World& world, bool meal_market_preview = false);
    void step(RecordWriter& evidence);
    void save();
    void sync_actor_changes();
    uint64_t random_words() const { return random.words_used; }
private:
    World& world;
    Random random;
    RandomCache cache;
    Opening opening;
    Nutrition nutrition;
    Consumption consumption;
    ActorOrder order;
    TurnSchedule schedule;
    Funds funds;
    BankSettlement banks;
    CashObligations obligations;
    InstitutionFood institutions;
    Water water;
    FarmOpening farms;
    CropProduction crops;
    Households households;
    Wealth wealth;
    Reproduction reproduction;
    Mortality mortality;
    Charity charity;
    OccupationEntry occupation;
    SocialStatus social;
    CoreHistories histories;
    CoreCloseout closeout;
    WorkAllocation work;
    Foraging foraging;
    DiseaseProgression disease;
    HouseholdMigration migration;
    ActorTurnTrace actor_trace;
    MarketResults market_results;
    MarketSales market_sales;
    TradeMarketSales trade_market_sales;
    std::unique_ptr<TradeRoutes> trade_routes;
    std::unique_ptr<ForexCycle> forex_cycle;
    bool meal_market_preview;
    bool household_lifecycle_enabled;
    uint32_t food_good = UINT32_MAX;
    Row food_name = missing;
    std::vector<uint8_t> settled, update_multiplier;
    std::vector<Row> group_members;
    std::vector<std::function<void(Row)>> actor_append_hooks;
    double buy_public_food(Row region, double price, const FarmMarketView& market_farms,
                           const std::vector<int64_t>& seller_asks, RecordWriter& evidence);
    void emit_flows(RecordWriter& evidence);
    void step_opening(uint64_t turn, std::unique_ptr<FarmMarketView>& market_farms);
    void pay_deposit_interest(Row region, uint64_t turn, RecordWriter& evidence);
    void step_wilderness_region(Row region, uint64_t turn, bool rng_audit, RecordWriter& evidence);
    void step_settled_region(Row region, bool provincial, uint64_t turn, bool rng_audit,
                             FarmMarketView* market_farms, RecordWriter& evidence);
    void pay_parental_leave(Row region, uint64_t turn, RecordWriter& evidence);
    void step_agricultural_policy(Row region, uint64_t turn, RecordWriter& evidence);
    size_t step_region_demographics(Row region, uint64_t turn, bool rng_audit, RecordWriter& evidence);
    void step_world_trade_and_fx(uint64_t turn, RecordWriter& evidence);
    void step_world_closeout(uint64_t turn, RecordWriter& evidence);
};
}
