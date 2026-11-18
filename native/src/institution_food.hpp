#pragma once
#include "nutrition.hpp"
#include "ordering.hpp"
#include "funds.hpp"
#include "bank_settlement.hpp"
#include <unordered_map>

namespace coc {
struct PublicFlow { const char* kind; Row region, actor; double units; };
struct PublicFoodOrder { Row account; Row object; uint64_t buyer_id; int64_t quantity; bool charity; };
class InstitutionFood {
public:
    InstitutionFood(World& world, Funds& funds);
    void release_granary(World& world, Nutrition& nutrition, Row region, uint64_t turn);
    void retain_export_food(Row region, int64_t quantity);
    void provide_aid(World& world, Nutrition& nutrition, const ActorOrder& order,
                     Random& random, Row region, uint64_t turn);
    void distribute_welfare(World& world, Nutrition& nutrition, const ActorOrder& order, Row region);
    std::vector<PublicFoodOrder> food_market_orders(World& world, BankSettlement& banks, Row region,
                                                     int64_t desired, double price, uint64_t turn);
    void settle_food_purchase(World& world, size_t region, const PublicFoodOrder& order,
                              Row seller, int64_t quantity, double price);
    void deposit_market_cash(World& world, BankSettlement& banks, Row region);
    void save(World& world);
    double charitable_stock(const std::vector<Row>& regions) const;
    std::vector<PublicFlow> flows;
private:
    struct Region {
        Row government, treasury, treasury_object, charity, charity_account, charity_object;
        std::string name;
        double food = 0, charitable_food = 0, granary = 0;
        double reserve_target = 0, min_coverage = 0, max_coverage = 0;
        Row price_cell = missing;
        uint32_t child_age = 0, phase_offset = 0;
        bool emergency = false;
        bool food_site_present = false, charity_site_present = false;
        uint64_t charity_distributed = 0, charity_purchased = 0;
    };
    Funds& funds;
    std::vector<Region> regions;
    std::vector<uint8_t> candidates, children, military, corporations;
    std::vector<double> birth_turns;
    std::unordered_map<Row, std::pair<uint64_t, uint64_t>> charity_log_opening;
    std::unordered_map<Row, int64_t> charity_unmapped_milli;
    std::vector<Row> selected, young;
    uint32_t food_good;
    double& stock(World& world, Row actor) const;
};
}
