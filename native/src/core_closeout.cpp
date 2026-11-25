#include "core_closeout.hpp"
#include <unordered_map>

namespace coc {
CoreCloseout::CoreCloseout(World& world, const TurnSchedule& schedule) {
    refresh(world, schedule);
}
void CoreCloseout::refresh(World& world, const TurnSchedule& schedule) {
    governments.clear();
    government_by_object.clear();
    region_governments.clear();
    desks.clear();
    auto& source = world.source;
    region_governments.resize(world.regions.objects.size(), missing);
    std::unordered_map<Row, Row> by_government;
    for (const auto& group : schedule.groups) {
        Row object = missing;
        if (!group.regions.empty()) {
            Row region = world.regions.objects[group.regions.front()];
            Row value = world.field(world.field(region, "_institutions"), "gov");
            if (!source.is_null(value) && (group.provincial || !world.regions.wilderness[group.regions.front()])) object = world.resolve(value);
        }
        if (object == missing) continue;
        auto inserted = by_government.emplace(object, governments.size());
        if (inserted.second) {
            Government government{};
            government.object = object;
            government.history = source.field(world.resolve(world.field(object, "income_log")), "items");
            Row pending = world.field(object, "_income_pending");
            size_t index = 0;
            for (auto name : {"tax", "tariff", "inheritance"}) {
                Row value = world.dictionary_find(pending, name);
                government.pending[index++] = value == missing ? 0 : source.numeric(value);
            }
            government_by_object.emplace(object, governments.size());
            governments.push_back(government);
        }
        for (Row region : group.regions) region_governments[region] = inserted.first->second;
    }
    Row graph = source.field(source.field(source.root, "state"), "graph");
    Row objects = source.field(graph, "objects");
    for (uint32_t object_index = 0; object_index < source.nodes[objects].count; ++object_index) {
        Row object = world.resolve(source.child(objects, object_index));
        if (government_by_object.find(object) != government_by_object.end()) continue;
        Row fields = source.find(object, "fields");
        if (fields == missing) continue;
        Row income_log = source.find(fields, "income_log");
        Row pending = source.find(fields, "_income_pending");
        if (income_log == missing || pending == missing) continue;
        Government government{};
        government.object = object;
        government.history = source.field(world.resolve(income_log), "items");
        size_t index = 0;
        for (auto name : {"tax", "tariff", "inheritance"}) {
            Row value = world.dictionary_find(pending, name);
            government.pending[index++] = value == missing ? 0 : source.numeric(value);
        }
        government_by_object.emplace(object, governments.size());
        governments.push_back(government);
    }
    // Server pair_orders use global tile order on both axes. The core profile
    // never changes territorial adjacency or dispatches new cargo.
    for (Row region_row = 0; region_row < world.regions.objects.size(); ++region_row) {
        Row region = world.regions.objects[region_row];
        if (world.regions.wilderness[region_row]) continue;
        Row neighbors = world.field(region, "neighbors");
        Row exchanges = world.field(region, "forex_desks");
        for (Row other_row = 0; other_row < world.regions.objects.size(); ++other_row) {
            Row other = world.regions.objects[other_row];
            if (other == region || world.regions.wilderness[other_row]) continue;
            const std::string& name = world.regions.names[other_row];
            if (world.dictionary_find(neighbors, name) == missing) continue;
            Row desk = world.dictionary_find(exchanges, name);
            if (desk == missing || source.is_null(desk)) continue;
            Row bank = world.field(world.field(region, "_institutions"), "bank");
            desks.push_back({source.field(world.resolve(world.field(desk, "log")), "items"),
                             desk, source.is_null(bank) ? missing : world.resolve(bank),
                             world.field(desk, "other")});
        }
    }
}
void CoreCloseout::record_inheritance(Row region, double amount) {
    if (amount <= 0 || region >= region_governments.size()) return;
    Row government = region_governments[region];
    if (government != missing) {
        governments.at(government).pending[2] += amount;
    }
}
void CoreCloseout::record_tax(Row government, double amount) {
    if (amount <= 0) return;
    auto found = government_by_object.find(government);
    if (found != government_by_object.end()) {
        governments.at(found->second).pending[0] += amount;
    }
}
void CoreCloseout::seal_unassigned(World& world, uint64_t turn) {
    for (auto& government : governments) {
        Row snapshot = world.new_dictionary();
        world.dictionary_put(snapshot, "turn", world.source.add_integer(turn));
        size_t column = 0;
        for (auto name : {"tax", "tariff", "inheritance"})
            world.dictionary_put(snapshot, name, world.source.add_number(government.pending[column++]));
        world.source.append_child(government.history, snapshot);
        government.pending.fill(0);
        world.set_attribute(government.object, "_income_pending", world.new_dictionary());
    }
}
void CoreCloseout::advance_world(World& world, uint64_t turn) {
    for (const auto& desk : desks) {
        const double mid = world.source.numeric(world.field(desk.desk, "mid"));
        double reserves = 0;
        if (desk.bank != missing) {
            Row book = world.field(desk.bank, "foreign_reserves");
            Row balance = world.dictionary_find(book, world.source.string(desk.other_currency));
            if (balance != missing) reserves = world.source.numeric(balance);
        }
        Row sample = world.source.add_collection('o', {});
        world.source.put(sample, "tuple", world.source.add_collection('l', {world.source.add_integer(turn),
            world.source.add_number(mid), world.source.add_number(reserves)}));
        world.source.append_child(desk.history, sample);
    }
}
}
