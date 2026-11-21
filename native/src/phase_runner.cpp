#include "phase_runner.hpp"
#include "nutrition.hpp"
#include "consumption.hpp"
#include "ordering.hpp"
#include "bank_settlement.hpp"
#include "schedule.hpp"
#include "opening.hpp"
#include "trace_writer.hpp"
#include "core_loop.hpp"
#include "random.hpp"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <memory>
#include <stdexcept>

namespace coc {
PhaseResult run_phase(World& world, std::string_view name, uint32_t iterations,
                      const std::string& records_path, uint32_t save_interval) {
    if (name != "meals" && name != "rng" && name != "nonfood" && name != "civilian-consumption" && name != "bank-interest" && name != "opening" && name != "core-preview" && name != "meal-market-preview") throw std::runtime_error("Unknown native phase");
    RecordWriter output(records_path, name);
    if (!output) throw std::runtime_error("Cannot open native phase evidence");
    PhaseResult result;
    result.iterations = iterations;
    if (name == "core-preview" || name == "meal-market-preview") {
        if (name == "core-preview" && world.local_market_enabled)
            throw std::runtime_error("The local-market profile is import-only until native market settlement is integrated");
        if (name == "meal-market-preview" && !world.local_market_enabled)
            throw std::runtime_error("Meal market preview requires the local-market profile");
        auto rebuild_start = std::chrono::steady_clock::now();
        auto engine = std::make_unique<CoreLoop>(world, name == "meal-market-preview");
        result.engine_rebuild_seconds += std::chrono::duration<double>(
            std::chrono::steady_clock::now() - rebuild_start).count();
        result.engine_rebuilds = 1;
        uint64_t completed_random_words = 0;
        auto start = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < iterations; ++i) {
            engine->step(output);
            if (world.actor_table_dirty) {
                engine->save();
                completed_random_words += engine->random_words();
                world.rebuild_index();
                rebuild_start = std::chrono::steady_clock::now();
                engine = std::make_unique<CoreLoop>(world, name == "meal-market-preview");
                result.engine_rebuild_seconds += std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - rebuild_start).count();
                ++result.engine_rebuilds;
            }
            if (save_interval && (i + 1) % save_interval == 0) engine->save();
        }
        engine->save();
        result.random_words = completed_random_words + engine->random_words();
        output.close();
        result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    } else if (name == "meals") {
        Nutrition nutrition(world);
        auto start = std::chrono::steady_clock::now();
        for (uint32_t turn = 1; turn <= iterations; ++turn) {
            for (const auto& meal : nutrition.consume(world, turn)) {
                output << "{\"turn\":" << turn << ",\"actor_id\":" << meal.actor_id
                       << ",\"desired\":" << meal.desired << ",\"eaten\":" << meal.eaten
                       << ",\"from_local\":" << meal.from_local << ",\"from_prepared\":" << meal.from_prepared
                       << ",\"from_foreign\":" << meal.from_foreign << ",\"from_export\":" << meal.from_export
                       << ",\"need\":" << meal.need << ",\"reserve_before\":" << meal.reserve_before
                       << ",\"reserve_after\":" << meal.reserve_after << ",\"deficit_before\":" << meal.deficit_before
                       << ",\"deficit_after\":" << meal.deficit_after << "}\n";
                ++result.records;
            }
        }
        nutrition.save(world);
        output.close();
        result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    } else if (name == "nonfood" || name == "civilian-consumption") {
        Random random(world);
        RandomCache cache(world, random);
        Consumption consumption(world);
        Nutrition nutrition(world);
        ActorOrder order(world);
        TurnSchedule schedule(world);
        std::vector<Row> region_order;
        if (name == "civilian-consumption") {
            for (const auto& group : schedule.groups)
                for (Row region : group.regions) region_order.push_back(region);
        } else {
            for (Row region = 0; region < world.regions.objects.size(); ++region) region_order.push_back(region);
        }
        auto start = std::chrono::steady_clock::now();
        for (uint32_t turn = 1; turn <= iterations; ++turn) {
            nutrition.begin_records();
            for (Row region : region_order) {
                if (name == "civilian-consumption") {
                    order.shuffle_region(world, region, random);
                    cache.reset();
                }
                auto begin = world.regions.actor_offsets[region];
                auto end = world.regions.actor_offsets[region + 1];
                for (auto i = begin; i < end; ++i) {
                    Row actor = order.rows[i];
                    for (const auto& use : consumption.consume_nonfood(world, actor, cache)) {
                        output << "{\"turn\":" << turn << ",\"actor_id\":" << use.actor
                               << ",\"good\":" << use.good << ",\"before\":" << use.before
                               << ",\"after\":" << use.after << "}\n";
                        ++result.records;
                    }
                    if (name == "civilian-consumption") {
                        if (const Meal* meal = nutrition.consume_person(world, actor, turn)) {
                            output << "{\"turn\":" << turn << ",\"actor_id\":" << meal->actor_id
                                   << ",\"eaten\":" << meal->eaten << ",\"deficit_after\":" << meal->deficit_after << "}\n";
                            ++result.records;
                        }
                    }
                }
            }
        }
        if (name == "civilian-consumption") {
            nutrition.save(world);
            order.save(world);
        }
        consumption.save(world);
        cache.save(world);
        random.save(world);
        result.random_words = random.words_used;
        output.close();
        result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    } else if (name == "opening") {
        Opening opening(world);
        auto start = std::chrono::steady_clock::now();
        for (uint32_t turn = 1; turn <= iterations; ++turn) {
            opening.advance(world, turn);
            output << "{\"turn\":" << turn << ",\"costs\":[";
            for (size_t i = 0; i < opening.costs.size(); ++i) {
                if (i) output << ',';
                output << opening.costs[i];
            }
            output << "],\"dependent_needs\":[";
            for (size_t i = 0; i < opening.dependent_needs.size(); ++i) {
                if (i) output << ',';
                const auto& need = opening.dependent_needs[i];
                output << '[' << world.actors.ids[need.first] << ',' << need.second << ']';
            }
            output << "]}\n";
            ++result.records;
        }
        opening.save(world);
        output.close();
        result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    } else if (name == "bank-interest") {
        Funds funds(world);
        BankSettlement settlement(world, funds);
        auto start = std::chrono::steady_clock::now();
        for (uint32_t turn = 1; turn <= iterations; ++turn) {
            for (const auto& payment : settlement.pay_interest(world)) {
                output << "{\"turn\":" << turn << ",\"bank\":" << payment.bank
                       << ",\"actor_id\":" << payment.actor_id << ",\"amount\":" << payment.amount << "}\n";
                ++result.records;
            }
        }
        settlement.save(world);
        funds.save();
        output.close();
        result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    } else {
        Random random(world);
        auto start = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < iterations; ++i) {
            auto word = random.word();
            auto uniform = random.uniform();
            auto below = random.below(i % 997 + 1);
            output << "{\"word\":" << word << ",\"uniform\":" << uniform << ",\"below\":" << below << "}\n";
            ++result.records;
        }
        random.save(world);
        result.random_words = random.words_used;
        output.close();
        result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }
    if (!output) throw std::runtime_error("Native phase evidence write failed");
    result.records = output.records();
    return result;
}
}
