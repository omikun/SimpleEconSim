#include "ordering.hpp"
#include <unordered_set>

namespace coc {
ActorOrder::ActorOrder(World& state) : world(state), rows(world.regions.actor_roster), position_by_actor(rows.size()) {
    for (Row position = 0; position < rows.size(); ++position) position_by_actor[rows[position]] = position;
    births_by_parent.resize(rows.size());
    appended_by_region.resize(world.regions.objects.size());
    traders_by_region.resize(world.regions.objects.size());
    for (Row actor = 0; actor < rows.size(); ++actor) {
        if (is_trader(actor)) traders_by_region[world.actors.regions[actor]].push_back(actor);
    }
    references.resize(world.actors.ids.size(), missing);
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row object = world.regions.objects[region];
        Row items = world.source.field(world.resolve(world.field(object, "agents")), "items");
        for (Row position = world.regions.actor_offsets[region];
             position < world.regions.actor_offsets[region + 1]; ++position)
            references[rows[position]] = world.source.child(items, uint32_t(position - world.regions.actor_offsets[region]));
    }
}
void ActorOrder::record_birth(World& world, Row parent, Row newborn_reference) {
    births_by_parent.at(parent).push_back(newborn_reference);
    world.actor_roster_dirty = true;
}
void ActorOrder::record_appended(World& world, Row region, Row actor_reference) {
    appended_by_region.at(region).push_back(actor_reference);
    world.actor_roster_dirty = true;
}
void ActorOrder::refresh_roster(World& world) {
    rows = world.regions.actor_roster;
    position_by_actor.assign(world.actors.ids.size(), missing);
    references.resize(world.actors.ids.size(), missing);
    births_by_parent.clear();
    births_by_parent.resize(world.actors.ids.size());
    appended_by_region.assign(world.regions.objects.size(), {});
    traders_by_region.assign(world.regions.objects.size(), {});
    for (Row position = 0; position < rows.size(); ++position) {
        const Row actor = rows[position];
        position_by_actor[actor] = position;
        if (is_trader(actor)) traders_by_region[world.actors.regions[actor]].push_back(actor);
    }
    for (Row actor : rows) {
        if (references[actor] == missing) references[actor] = world.reference(world.actors.objects[actor]);
    }
}
std::vector<Row> ActorOrder::rebuild_roster_from_births(World& world) {
    std::vector<Row> roster, appended;
    std::vector<uint32_t> offsets{0};
    roster.reserve(world.regions.actor_roster.size());
    offsets.reserve(world.regions.objects.size() + 1);
    references.resize(world.actors.ids.size(), missing);
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        std::unordered_set<Row> seen;
        const Row begin = world.regions.actor_offsets[region], end = world.regions.actor_offsets[region + 1];
        for (Row position = begin; position < end; ++position) {
            const Row parent = rows[position];
            for (Row newborn : births_by_parent.at(parent)) {
                const Row object = world.resolve(newborn);
                const Row before = world.actor_row(object);
                const Row actor = world.register_actor_runtime(region, object);
                if (before == missing) appended.push_back(actor);
                if (references.size() <= actor) references.resize(actor + 1, missing);
                if (references[actor] == missing) references[actor] = newborn;
                if (!seen.insert(actor).second) continue;
                roster.push_back(actor);
            }
            const Row actor = parent;
            if (world.actors.alive[actor] && seen.insert(actor).second) roster.push_back(actor);
        }
        for (Row actor_reference : appended_by_region[region]) {
            const Row object = world.resolve(actor_reference);
            const Row before = world.actor_row(object);
            const Row actor = world.register_actor_runtime(region, object);
            if (before == missing) appended.push_back(actor);
            if (references.size() <= actor) references.resize(actor + 1, missing);
            if (references[actor] == missing) references[actor] = actor_reference;
            if (world.actors.alive[actor] && seen.insert(actor).second) roster.push_back(actor);
        }
        offsets.push_back(roster.size());
    }
    world.regions.actor_roster.swap(roster);
    world.regions.actor_offsets.swap(offsets);
    world.finalize_actor_appends(appended);
    return appended;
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
        if (is_trader(rows[i])) traders.push_back(rows[i]);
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
