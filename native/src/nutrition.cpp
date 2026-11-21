#include "nutrition.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace coc {
namespace {
constexpr std::array<std::string_view, NutritionCount> names = {
    "calorie_need_kcal", "energy_reserve_kcal", "calorie_deficit_kcal",
    "calorie_surplus_kcal", "last_calories_eaten", "hungry_steps"};
Row inventory_cell(World& world, Row actor, std::string_view wallet, uint32_t good) {
    Row cells = world.source.field(world.resolve(world.field(actor, wallet)), "items");
    return world.source.child(cells, good);
}
double rounded_appetite(double value) {
    // Both CPython round(x, 3) and the default C locale round the represented
    // binary double to the nearest decimal value, with ties to even.
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.3f", value);
    return std::strtod(buffer, nullptr);
}
uint32_t good_id(World& world, std::string_view name) {
    Row id = world.commodity_id(name);
    if (id == missing) throw std::runtime_error("Missing nutrition commodity");
    return id;
}
}
Nutrition::Nutrition(World& world) : food(good_id(world, "food")), prepared(good_id(world, "prepared_food")) {
    size_t count = world.actors.ids.size();
    for (size_t f = 0; f < NutritionCount; ++f) {
        columns[f].reserve(count);
        cells[f].reserve(count);
    }
    records.reserve(count);
    for (Row actor = 0; actor < count; ++actor) append_actor(world, actor);
}
void Nutrition::append_actor(World& world, Row actor) {
    if (actor != columns[BaselineNeed].size()) throw std::runtime_error("Nutrition actor rows must append in slot order");
    Row object = world.actors.objects.at(actor);
    for (size_t f = 0; f < NutritionCount; ++f) {
        Row cell = world.attribute(object, names[f]);
        if (cell == missing) throw std::runtime_error("Missing nutrition field");
        cells[f].push_back(cell);
        double value = world.source.numeric(cell);
        if (std::abs(value) > 1e12) throw std::runtime_error("Nutrition input outside supported range");
        columns[f].push_back(value);
    }
    consumers.push_back(world.actors.alive[actor] && !world.flag(object, "is_corporation")
                        && !world.flag(object, "is_government"));
    if (world.flag(object, "military_unit_id")) consumers.back() = 0;
    traders.push_back(world.flag(object, "is_trader"));
    const auto begin = world.actors.inventory_offsets[actor];
    if (begin + std::max(food, prepared) >= world.actors.inventory_offsets[actor + 1])
        throw std::runtime_error("Inventory shorter than goods schema");
    foreign_cells.push_back(inventory_cell(world, object, "inventory_foreign", food));
    export_cells.push_back(inventory_cell(world, object, "inventory_export", food));
    foreign_food.push_back(world.source.numeric(foreign_cells.back()));
    export_food.push_back(world.source.numeric(export_cells.back()));
    last_turn.push_back(UINT64_MAX);
    eaten_units.push_back(0);
    hunger_memory.push_back({});
    memory_sizes.push_back(0);
    memory_cursors.push_back(0);
    Row memory = world.dictionary_find(world.field(object, "memory"), "mem_hunger");
    if (memory != missing) {
        Row items = world.source.field(world.resolve(memory), "items");
        auto size = world.source.nodes[items].count;
        if (size > 32) throw std::runtime_error("Oversized hunger memory");
        for (size_t i = 0; i < size; ++i) hunger_memory[actor][i] = world.source.numeric(world.source.child(items, i));
        memory_sizes[actor] = size;
        memory_cursors[actor] = size % 32;
    }
    Row previous = world.attribute(object, "food_consumed_turn");
    if (previous != missing && !world.source.is_null(previous)) last_turn[actor] = world.source.integer(previous);
}
double Nutrition::appetite(Row actor) const {
    double reserve = std::max(0.0, columns[EnergyReserve][actor]);
    return rounded_appetite(std::max(1.0, std::ceil(columns[BaselineNeed][actor] / 500.0))
           * (1 + 0.25 * std::max(0.0, 1 - reserve / 40000.0)));
}
double Nutrition::basic(Row actor) const { return std::max(1.0, std::ceil(columns[BaselineNeed][actor] / 500)); }
void Nutrition::set_trader(const World& world, Row actor, bool value) {
    traders.at(actor) = value;
    const Row begin = world.actors.inventory_offsets.at(actor);
    foreign_food.at(actor) = world.actors.inventory_foreign.at(begin + food);
    export_food.at(actor) = world.actors.inventory_export.at(begin + food);
}
const std::vector<Meal>& Nutrition::consume(World& world, uint64_t turn) {
    begin_records();
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) consume_person(world, actor, turn);
    return records;
}
const Meal* Nutrition::consume_person(World& world, Row actor, uint64_t turn) {
    if (!consumers[actor] || last_turn[actor] == turn) return nullptr;
    double baseline = columns[BaselineNeed][actor];
    double reserve_before = columns[EnergyReserve][actor];
    double reserve = std::max(0.0, reserve_before);
    double factor = 0.65 + 0.35 * std::min(1.0, reserve / 40000.0);
    double need = std::max(1.0, baseline) * factor;
    double desired = appetite(actor);
    auto begin = world.actors.inventory_offsets[actor];
    double prepared_take = std::min(desired, std::max(0.0, world.actors.inventory[begin + prepared]));
    // Physical edible accounts are quantized to thousandths before settlement.
    prepared_take = rounded_appetite(prepared_take);
    world.actors.inventory[begin + prepared] = rounded_appetite(world.actors.inventory[begin + prepared] - prepared_take);
    double local_take = std::min(std::max(0.0, desired - prepared_take), std::max(0.0, world.actors.inventory[begin + food]));
    local_take = rounded_appetite(local_take);
    world.actors.inventory[begin + food] = rounded_appetite(world.actors.inventory[begin + food] - local_take);
    double eaten = prepared_take + local_take;
    double foreign = 0, exported = 0;
    if (traders[actor] && eaten < desired) {
        foreign = std::min(desired - eaten, std::max(0.0, foreign_food[actor]));
        foreign_food[actor] = rounded_appetite(foreign_food[actor] - foreign);
        world.actors.inventory_foreign[begin + food] = foreign_food[actor];
        eaten += foreign;
        exported = std::min(desired - eaten, std::max(0.0, export_food[actor]));
        export_food[actor] = rounded_appetite(export_food[actor] - exported);
        world.actors.inventory_export[begin + food] = export_food[actor];
        eaten += exported;
    }
    eaten_units[actor] = eaten;
    double balance = std::max(0.0, eaten) * 500.0 - need;
    double before_deficit = columns[Deficit][actor];
    columns[CaloriesEaten][actor] = std::max(0.0, eaten) * 500.0;
    columns[Deficit][actor] = std::max(0.0, -balance);
    columns[Surplus][actor] = std::max(0.0, balance);
    columns[EnergyReserve][actor] = std::min(160000.0, std::max(0.0, reserve_before + balance));
    columns[Hunger][actor] = balance < 0 ? std::max(0.0, columns[Hunger][actor]) + (-balance) / need : 0.0;
    hunger_memory[actor][memory_cursors[actor]] = columns[Deficit][actor] / need;
    memory_cursors[actor] = (memory_cursors[actor] + 1) % 32;
    memory_sizes[actor] = std::min(32U, memory_sizes[actor] + 1);
    last_turn[actor] = turn;
    records.push_back({world.actors.ids[actor], world.actors.regions[actor], desired, eaten,
                       local_take, prepared_take, foreign, exported, need,
                       reserve_before, columns[EnergyReserve][actor], before_deficit, columns[Deficit][actor]});
    return &records.back();
}
void Nutrition::save(World& world) const {
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        if (!consumers[actor] || last_turn[actor] == UINT64_MAX) continue;
        for (size_t f = 1; f < NutritionCount; ++f) world.source.set_number(cells[f][actor], columns[f][actor]);
        if (world.source.numeric(foreign_cells[actor]) != foreign_food[actor])
            world.source.set_number(foreign_cells[actor], foreign_food[actor]);
        if (world.source.numeric(export_cells[actor]) != export_food[actor])
            world.source.set_number(export_cells[actor], export_food[actor]);
        Row turn = world.source.add_number(last_turn[actor]);
        world.source.set_integer(turn, last_turn[actor]);
        world.set_attribute(world.actors.objects[actor], "food_consumed_turn", turn);
        Row stock = world.source.field(world.resolve(world.field(world.actors.objects[actor], "inventory")), "items");
        auto start = world.actors.inventory_offsets[actor];
        for (auto good : {food, prepared}) {
            Row cell = world.source.child(stock, good);
            if (world.source.numeric(cell) != world.actors.inventory[start + good])
                world.source.set_number(cell, world.actors.inventory[start + good]);
        }
        std::vector<Row> history;
        for (uint32_t i = 0; i < memory_sizes[actor]; ++i) {
            auto cursor = memory_sizes[actor] == 32 ? (memory_cursors[actor] + i) % 32 : i;
            history.push_back(world.source.add_number(hunger_memory[actor][cursor]));
        }
        Row memory = world.field(world.actors.objects[actor], "memory");
        Row entry = world.dictionary_find(memory, "mem_hunger");
        if (entry == missing) world.dictionary_put(memory, "mem_hunger", world.new_list(history));
        else world.source.replace_children(world.source.field(world.resolve(entry), "items"), history);
    }
}
}
