#include "ordering.hpp"
#include <unordered_set>

namespace coc {
ActorOrder::ActorOrder(World& world) : rows(world.regions.actor_roster), position_by_actor(rows.size()) {
    for (Row position = 0; position < rows.size(); ++position) position_by_actor[rows[position]] = position;
    births_by_parent.resize(rows.size());
    trader_slot.resize(rows.size());
    traders_by_region.resize(world.regions.objects.size());
    for (Row actor = 0; actor < rows.size(); ++actor) {
        trader_slot[actor] = world.flag(world.actors.objects[actor], "is_trader");
        if (trader_slot[actor]) traders_by_region[world.actors.regions[actor]].push_back(actor);
    }
    references.reserve(rows.size());
    for (Row object : world.regions.objects) {
        Row items = world.source.field(world.resolve(world.field(object, "agents")), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) references.push_back(world.source.child(items, i));
    }
}
void ActorOrder::record_birth(World& world, Row parent, Row newborn_reference) {
    births_by_parent.at(parent).push_back(newborn_reference);
    world.actor_table_dirty = true;
}
void ActorOrder::refresh_roster(World& world) {
    rows = world.regions.actor_roster;
    position_by_actor.assign(world.actors.ids.size(), missing);
    references.assign(world.actors.ids.size(), missing);
    births_by_parent.clear();
    births_by_parent.resize(world.actors.ids.size());
    trader_slot.assign(world.actors.ids.size(), 0);
    traders_by_region.assign(world.regions.objects.size(), {});
    for (Row position = 0; position < rows.size(); ++position) {
        const Row actor = rows[position];
        position_by_actor[actor] = position;
        trader_slot[actor] = world.flag(world.actors.objects[actor], "is_trader");
        if (trader_slot[actor]) traders_by_region[world.actors.regions[actor]].push_back(actor);
    }
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        const Row items = world.source.field(world.resolve(world.field(world.regions.objects[region], "agents")), "items");
        const Row begin = world.regions.actor_offsets[region], end = world.regions.actor_offsets[region + 1];
        for (Row position = begin; position < end; ++position)
            references[rows[position]] = world.source.child(items, uint32_t(position - begin));
    }
}
std::vector<Row> ActorOrder::pending_births(const World& world, Row region) const {
    std::vector<Row> result;
    const Row begin = world.regions.actor_offsets.at(region);
    const Row end = world.regions.actor_offsets.at(region + 1);
    for (Row position = begin; position < end; ++position) {
        Row parent = world.regions.actor_roster.at(position);
        result.insert(result.end(), births_by_parent.at(parent).begin(), births_by_parent.at(parent).end());
    }
    return result;
}
void ActorOrder::shuffle_region(const World& world, Row region, Random& random) {
    auto begin = world.regions.actor_offsets[region];
    auto end = world.regions.actor_offsets[region + 1];
    for (uint32_t count = end - begin; count > 1; --count) {
        const Row last = begin + count - 1;
        const Row other = begin + random.below(count);
        std::swap(rows[last], rows[other]);
        position_by_actor[rows[last]] = last;
        position_by_actor[rows[other]] = other;
    }
    auto& traders = traders_by_region[region];
    traders.clear();
    for (auto i = begin; i < end; ++i)
        if (trader_slot[rows[i]]) traders.push_back(rows[i]);
}
void ActorOrder::save(World& world) const {
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row items = world.source.field(world.resolve(world.field(world.regions.objects[region], "agents")), "items");
        auto begin = world.regions.actor_offsets[region];
        auto end = world.regions.actor_offsets[region + 1];
        // Reuse the reference nodes rather than introducing new domain objects.
        std::vector<Row> reordered;
        const auto original_count = end - begin;
        const auto current_count = world.source.nodes[items].count;
        const auto appended_count = current_count > original_count ? current_count - original_count : 0;
        reordered.reserve(original_count + appended_count);
        std::unordered_set<Row> included;
        auto append_once = [&](Row reference) {
            if (included.insert(world.resolve(reference)).second) reordered.push_back(reference);
        };
        for (auto i = begin; i < end; ++i) {
            for (Row newborn : births_by_parent.at(rows[i])) append_once(newborn);
            if (world.actors.alive[rows[i]]) append_once(references[rows[i]]);
        }
        // Population growth may append new actor references after this order
        // cache was built. Preserve new actors until World rebuilds its actor rows.
        // Some integrated lifecycle paths also leave an already-indexed actor in
        // this tail, so keep each object exactly once.
        for (uint32_t i = uint32_t(original_count); i < current_count; ++i) {
            append_once(world.source.child(items, i));
        }
        world.source.replace_children(items, reordered);
    }
}
}
