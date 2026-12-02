#pragma once
#include "bank_settlement.hpp"
#include "farm_opening.hpp"
#include "farm_rules.hpp"
#include "funds.hpp"
#include "work_allocation.hpp"
#include "core_histories.hpp"
#include "trace_writer.hpp"
#include <string_view>
#include <unordered_map>

namespace coc {
class CropProduction {
public:
    explicit CropProduction(World& world);
    void append_actor(const World& world, Row actor);
    void spoil_region(World& world, Row region, uint64_t turn);
    double create_commons_food(World& world, Row region, uint64_t turn, Row actor,
                               double quantity, double work, double capacity);
    static void record_actor_food_loss(World& world, Row region, uint64_t turn, Row actor,
                                       double quantity, std::string_view kind,
                                       std::string_view reason);
    void begin_region(World& world, const FarmOpening& farms, const Water& water,
                      Funds& funds, Row region, uint64_t turn, BankSettlement* banks = nullptr);
    void produce_region(World& world, const Water& water,
                        const WorkAllocation& work, CoreHistories& histories,
                        Row region, uint64_t turn, RecordWriter& evidence);
private:
    uint32_t food = UINT32_MAX;
    uint32_t prepared_food = UINT32_MAX;
    Row food_name = missing;
    std::unordered_map<uint64_t, Row> actor_rows;
};
}
