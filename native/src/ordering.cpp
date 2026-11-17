#include "ordering.hpp"
#include <numeric>

namespace coc {
ActorOrder::ActorOrder(World& world) : rows(world.actors.ids.size()) {
    std::iota(rows.begin(), rows.end(), 0);
    references.reserve(rows.size());
    for (Row object : world.regions.objects) {
        Row items = world.source.field(world.resolve(world.field(object, "agents")), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) references.push_back(world.source.child(items, i));
    }
}
void ActorOrder::shuffle_region(const World& world, Row region, Random& random) {
    auto begin = world.regions.actor_offsets[region];
    auto end = world.regions.actor_offsets[region + 1];
    for (uint32_t count = end - begin; count > 1; --count)
        std::swap(rows[begin + count - 1], rows[begin + random.below(count)]);
}
void ActorOrder::save(World& world) const {
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row items = world.source.field(world.resolve(world.field(world.regions.objects[region], "agents")), "items");
        auto begin = world.regions.actor_offsets[region];
        auto end = world.regions.actor_offsets[region + 1];
        // Reuse the reference nodes rather than introducing new domain objects.
        std::vector<Row> reordered;
        reordered.reserve(end - begin);
        for (auto i = begin; i < end; ++i) reordered.push_back(references[rows[i]]);
        world.source.replace_children(items, reordered);
    }
}
}
