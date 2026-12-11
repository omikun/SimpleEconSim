#pragma once
#include "nutrition.hpp"
#include "ordering.hpp"
#include "funds.hpp"
#include "bank_settlement.hpp"
#include "households.hpp"
#include "farm_market_view.hpp"
#include "schedule.hpp"
#include "core_histories.hpp"
#include "core_closeout.hpp"
#include "wealth.hpp"
#include <optional>
#include <unordered_map>

namespace coc {
class RecordWriter;
struct PublicFlow { const char* kind; Row region, actor; double units; };
struct PublicFoodOrder { Row account; Row object; uint64_t buyer_id; double quantity; bool charity; };
class InstitutionFood {
public:
    InstitutionFood(World& world, Funds& funds);
    void refresh(World& world);
    void release_granary(World& world, Nutrition& nutrition, Row region, uint64_t turn);
    void release_emergency_food(World& world, Nutrition& nutrition, Row region, uint64_t turn);
    void enforce_storage(World& world, const Households& households, const Nutrition& nutrition,
                         Row region, uint64_t turn);
    void retain_export_food(Row region, int64_t quantity);
    void provide_aid(World& world, Nutrition& nutrition, const ActorOrder& order,
                     Random& random, const Households& households,
                     const FarmMarketView* market_farms, Row region, uint64_t turn);
    bool any_emergency_policy() const;
    void distribute_welfare(World& world, Nutrition& nutrition, const ActorOrder& order, Row region, uint64_t turn,
                            BankSettlement* banks = nullptr);
    std::optional<PublicFoodOrder> food_market_order(World& world, BankSettlement& banks, Row region,
                                                     double desired, double price, bool charity, uint64_t turn);
    bool emergency_policy(Row region) const { return regions.at(region).emergency; }
    double prepare_emergency_meal_target(World& world, const Nutrition& nutrition, Row region);
    void settle_food_purchase(World& world, size_t region, const PublicFoodOrder& order,
                              Row seller, double quantity, double price);
    void receive_charity_food(World& world, Row region, double quantity);
    void receive_government_food(World& world, Row region, double quantity);
    void deposit_market_cash(World& world, BankSettlement& banks, Row region, bool charity, uint64_t turn);
    double settle_fiscal_reserve(World& world, BankSettlement& banks, Row region, uint64_t turn,
                                 CoreHistories& histories, Wealth& wealth, CoreCloseout& closeout,
                                 RecordWriter& evidence);
    void save(World& world);
    void begin_turn() { for (auto& region : regions) region.emergency_grain_levy_units = 0; }
    double charitable_stock(const RegionRange& regions) const;
    std::vector<PublicFlow> flows;
private:
    struct Region {
        Row government, treasury, treasury_object, charity, charity_account, charity_object;
        uint64_t treasury_id = 0, charity_id = 0;
        std::string name;
        double food = 0, charitable_food = 0, granary = 0;
        double reserve_target = 0, min_coverage = 0, max_coverage = 0;
        double granary_capacity = 120;
        double emergency_granary_capacity = 0, emergency_granary_reserve = 0;
        double granary_released_units = 0, emergency_grain_levy_units = 0;
        double food_levy_last_turn = 0, food_aid_last_turn = 0;
        uint64_t granary_released_turn = UINT64_MAX, granary_emergency_turn = UINT64_MAX;
        uint64_t food_aid_turn = UINT64_MAX;
        uint32_t child_age = 0;
        bool emergency = false;
        bool emergency_granary_capacity_present = false, emergency_granary_reserve_present = false;
        bool food_levy_last_turn_present = false, food_aid_last_turn_present = false;
        double emergency_meal_target = 0;
        bool fiscal_seat = false;
        bool food_site_present = false, charity_site_present = false;
        uint64_t charity_distributed = 0;
    };
    Funds& funds;
    std::vector<Region> regions;
    std::unordered_map<Row, std::pair<uint64_t, uint64_t>> charity_log_opening;
    std::unordered_map<Row, int64_t> charity_unmapped_milli;
    std::unordered_map<Row, int64_t> government_unmapped_milli;
    std::vector<Row> selected, young;
    uint32_t food_good, prepared_good;
    double& stock(World& world, Row actor) const;
    void levy_emergency_food(World& world, Nutrition& nutrition, const Households& households,
                             const FarmMarketView& market_farms, Row region, uint64_t turn);
};
}
