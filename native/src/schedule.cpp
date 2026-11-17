#include "schedule.hpp"
#include <unordered_map>
#include <unordered_set>
#include <stdexcept>

namespace coc {
TurnSchedule::TurnSchedule(const World& world) {
    const auto& source = world.source;
    std::unordered_map<Row, Row> tile_rows;
    for (Row row = 0; row < world.regions.objects.size(); ++row) tile_rows.emplace(world.regions.objects[row], row);
    Row nations = source.field(world.resolve(world.dictionary(world.graph_root(), "nations")), "items");
    std::unordered_set<Row> scheduled;
    for (uint32_t n = 0; n < source.nodes[nations].count; ++n) {
        Row nation = world.resolve(source.child(nations, n));
        Row provinces = source.field(world.resolve(world.field(nation, "provinces")), "items");
        for (uint32_t p = 0; p < source.nodes[provinces].count; ++p) {
            TurnGroup group;
            group.province = world.resolve(source.child(provinces, p));
            Row tiles = source.field(world.resolve(world.field(group.province, "tiles")), "items");
            for (uint32_t t = 0; t < source.nodes[tiles].count; ++t) {
                Row region = tile_rows.at(world.resolve(source.child(tiles, t)));
                if (!scheduled.insert(region).second) throw std::runtime_error("Region in multiple provinces");
                group.regions.push_back(region);
            }
            groups.push_back(std::move(group));
        }
    }
    for (Row row = 0; row < world.regions.objects.size(); ++row)
        if (!scheduled.count(row)) groups.push_back({{row}, missing});
}
}
