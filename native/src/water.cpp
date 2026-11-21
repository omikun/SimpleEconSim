#include "water.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <unordered_map>

namespace coc {
namespace {
double scalar(const World& world, Row object, std::string_view name, double fallback) {
    Row value = world.attribute(object, name);
    return value == missing ? fallback : world.source.numeric(value);
}
Row integer(World& world, uint64_t value) {
    Row node = world.source.add_number(0);
    world.source.set_integer(node, value);
    return node;
}
}
Water::Water(World& world) {
    const auto& source = world.source;
    for (Row object : world.regions.objects) {
        Row allocation_turn = world.attribute(object, "water_allocation_turn");
        if (allocation_turn != missing && !source.is_null(allocation_turn))
            turn = std::max(turn, uint64_t(std::max<int64_t>(0, source.integer(allocation_turn))));
        Region region{};
        region.object = object;
        region.seeded = world.flag(object, "water_rights_initialized");
        region.capacity = std::max(0.0, scalar(world, object, "water_source_capacity", 0));
        double rain = scalar(world, object, "scenario_food_yield_modifier", 1);
        region.rainfall = std::clamp(scalar(world, object, "seasonal_rainfall", rain), 0.0, 1.5);
        region.maintenance = std::clamp(scalar(world, object, "canal_condition", 1), 0.0, 1.0);
        std::unordered_map<std::string, size_t> plots;
        auto plot_row = [&](std::string id) {
            auto found = plots.emplace(id, region.plots.size());
            if (found.second) region.plots.push_back({id, 0});
            return found.first->second;
        };
        if (region.seeded) {
            Row list = source.field(world.resolve(world.field(object, "water_rights")), "items");
            for (uint32_t i = 0; i < source.nodes[list].count; ++i) {
                Row right = source.child(list, i);
                region.rights.push_back({source.integer(world.field(right, "id")), source.integer(world.field(right, "holder_id")),
                    source.numeric(world.field(right, "units")), plot_row(std::string(source.string(world.field(right, "plot_id"))))});
            }
        } else {
            Row list = source.field(world.resolve(world.field(world.field(object, "tenure"), "plots")), "items");
            for (uint32_t i = 0; i < source.nodes[list].count; ++i) {
                Row plot = source.child(list, i);
                region.rights.push_back({i + 1, source.integer(world.field(plot, "lord_id")), 1,
                    plot_row(std::string(source.string(world.field(plot, "plot_id"))))});
            }
            region.capacity = std::max(1.0, double(region.rights.size()));
        }
        OrderedArithmetic total;
        for (const auto& right : region.rights) total.add(std::max(0.0, right.units), true);
        region.total_rights = total.value();
        for (size_t i = 0; i < region.rights.size(); ++i) region.allocation_order.push_back(i);
        std::stable_sort(region.allocation_order.begin(), region.allocation_order.end(), [&](size_t x, size_t y) {
            const auto& a = region.rights[x];
            const auto& b = region.rights[y];
            if (a.id != b.id) return a.id < b.id;
            return region.plots[a.plot].id < region.plots[b.plot].id;
        });
        // Allocation dictionaries follow sorted rights, while ownership rows
        // and the entitlement sum retain the original rights list order.
        std::vector<Plot> ordered_plots;
        std::vector<size_t> remap(region.plots.size(), SIZE_MAX);
        for (size_t index : region.allocation_order) {
            auto& right = region.rights[index];
            if (remap[right.plot] == SIZE_MAX) {
                remap[right.plot] = ordered_plots.size();
                ordered_plots.push_back(region.plots[right.plot]);
            }
        }
        for (auto& right : region.rights) right.plot = remap[right.plot];
        region.plots = std::move(ordered_plots);
        // CoreLoop is rebuilt after population changes. Preserve the latest
        // saved allocations until the next turn recalculates them; otherwise
        // the final save after a rebuild overwrites valid water with zeros.
        Row saved_allocations = world.attribute(object, "water_allocations");
        if (saved_allocations != missing && !source.is_null(saved_allocations)) {
            Row entries = source.field(world.resolve(saved_allocations), "items");
            for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
                Row entry = source.child(entries, i);
                std::string_view id = source.string(source.child(entry, 0));
                auto plot = std::find_if(region.plots.begin(), region.plots.end(),
                    [&](const Plot& candidate) { return candidate.id == id; });
                if (plot != region.plots.end())
                    plot->units = source.numeric(source.child(entry, 1));
            }
        }
        regions.push_back(std::move(region));
    }
}
void Water::allocate(uint64_t current) {
    turn = current;
    if (recorded_turns.size() == 500) recorded_turns.pop_front();
    recorded_turns.push_back(current);
    for (auto& region : regions) {
        region.available = region.capacity * region.rainfall * region.maintenance;
        double scale = region.total_rights ? std::min(1.0, region.available / region.total_rights) : 0;
        for (auto& plot : region.plots) plot.units = 0;
        for (size_t index : region.allocation_order) {
            const auto& right = region.rights[index];
            region.plots[right.plot].units += right.units * scale;
        }
    }
}
double Water::allocation(Row region, std::string_view id) const {
    for (const auto& plot : regions.at(region).plots) if (plot.id == id) return plot.units;
    return 0;
}
void Water::save(World& world) {
    for (const auto& region : regions) {
        std::vector<Row> rights;
        for (const auto& right : region.rights) {
            Row fields = world.source.add_collection('o', {});
            world.source.put(fields, "id", integer(world, right.id));
            world.source.put(fields, "plot_id", world.source.add_text(region.plots[right.plot].id));
            world.source.put(fields, "holder_id", integer(world, right.holder));
            world.source.put(fields, "units", world.source.add_number(right.units));
            rights.push_back(world.new_instance("supply_rights.WaterRight", fields));
        }
        world.set_attribute(region.object, "water_rights", world.new_list(rights));
        world.set_attribute(region.object, "water_source_capacity", world.source.add_number(region.capacity));
        Row yes = world.source.nodes.size(); world.source.nodes.push_back({'t', 0, 0, 0});
        world.set_attribute(region.object, "water_rights_initialized", yes);
        if (!region.seeded) world.set_attribute(region.object, "_next_water_right_id", integer(world, region.rights.size() + 1));
        Row allocations = world.new_dictionary();
        for (const auto& plot : region.plots) world.dictionary_put(allocations, plot.id, world.source.add_number(plot.units));
        world.set_attribute(region.object, "water_allocations", allocations);
        world.set_attribute(region.object, "water_allocation_turn", integer(world, turn));
        std::vector<Row> history;
        Row previous = world.attribute(region.object, "water_allocation_events");
        if (previous != missing) {
            Row items = world.source.field(world.resolve(previous), "items");
            auto count = world.source.nodes[items].count;
            auto keep = 500 - recorded_turns.size();
            for (size_t i = count > keep ? count - keep : 0; i < count; ++i) history.push_back(world.source.child(items, i));
        }
        OrderedArithmetic allocated;
        for (const auto& plot : region.plots) allocated.add(plot.units, true);
        for (auto event_turn : recorded_turns) {
            Row event = world.new_dictionary();
            world.dictionary_put(event, "turn", integer(world, event_turn));
            world.dictionary_put(event, "capacity", world.source.add_number(region.capacity));
            world.dictionary_put(event, "rainfall", world.source.add_number(region.rainfall));
            world.dictionary_put(event, "canal_condition", world.source.add_number(region.maintenance));
            world.dictionary_put(event, "available", world.source.add_number(region.available));
            world.dictionary_put(event, "allocated", world.source.add_number(allocated.value()));
            world.dictionary_put(event, "rights_total", world.source.add_number(region.total_rights));
            Row plots = world.new_dictionary();
            for (const auto& plot : region.plots) world.dictionary_put(plots, plot.id, world.source.add_number(plot.units));
            world.dictionary_put(event, "plot_allocations", plots);
            history.push_back(event);
        }
        world.set_attribute(region.object, "water_allocation_events", world.new_list(history));
    }
    recorded_turns.clear();
}
}
