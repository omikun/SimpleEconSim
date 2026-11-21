#pragma once
#include "world.hpp"
#include <array>
#include <algorithm>

namespace coc {
enum NutritionField { BaselineNeed, EnergyReserve, Deficit, Surplus, CaloriesEaten, Hunger, NutritionCount };
struct Meal {
    uint64_t actor_id;
    uint32_t region;
    double desired, eaten, from_local, from_prepared, from_foreign, from_export;
    double need, reserve_before, reserve_after, deficit_before, deficit_after;
};

// Persistent columns. Lookup of serialized Python fields happens during binding.
class Nutrition {
public:
    explicit Nutrition(World& world);
    void append_actor(World& world, Row actor);
    const std::vector<Meal>& consume(World& world, uint64_t turn);
    void save(World& world) const;
    void set_trader(const World& world, Row actor, bool value);
    double hunger(Row actor) const { return columns[Hunger][actor]; }
    double reserve(Row actor) const { return columns[EnergyReserve][actor]; }
    double deficit(Row actor) const { return columns[Deficit][actor]; }
    double baseline_need(Row actor) const { return columns[BaselineNeed][actor]; }
    double deficit_fraction(Row actor) const {
        const double reserve_value = std::max(0.0, columns[EnergyReserve][actor]);
        const double effective_need = std::max(1.0, columns[BaselineNeed][actor])
            * (0.65 + 0.35 * std::min(1.0, reserve_value / 40000.0));
        return std::clamp(columns[Deficit][actor] / effective_need, 0.0, 1.0);
    }
    double appetite(Row actor) const;
    double basic(Row actor) const;
    double food_units(const World& world, Row actor) const { return world.actors.inventory[world.actors.inventory_offsets[actor] + food]; }
    void consume_food(World& world, Row actor, double amount) {
        auto cell = world.actors.inventory_offsets[actor] + food;
        world.actors.inventory[cell] = std::max(0.0, world.actors.inventory[cell] - amount);
    }
    double prepared_units(const World& world, Row actor) const { return world.actors.inventory[world.actors.inventory_offsets[actor] + prepared]; }
    double calories_eaten(Row actor) const { return eaten_units[actor] * 500.0; }
    void set_need(Row actor, double value) { columns[BaselineNeed][actor] = value; }
    void begin_records() { records.clear(); std::fill(eaten_units.begin(), eaten_units.end(), 0.0); }
    const Meal* consume_person(World& world, Row actor, uint64_t turn);
private:
    std::array<std::vector<double>, NutritionCount> columns;
    std::array<std::vector<Row>, NutritionCount> cells;
    std::vector<Meal> records;
    std::vector<uint8_t> consumers, traders;
    std::vector<uint64_t> last_turn;
    std::vector<Row> foreign_cells, export_cells;
    std::vector<double> foreign_food, export_food;
    std::vector<double> eaten_units;
    std::vector<std::array<double, 32>> hunger_memory;
    std::vector<uint32_t> memory_sizes, memory_cursors;
    uint32_t food, prepared;
};
}
