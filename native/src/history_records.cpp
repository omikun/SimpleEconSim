#include "core_histories.hpp"
#include <algorithm>

namespace coc {
void CoreHistories::neutral_records(World& world, const ActorOrder& order, Region& region, Row row, uint64_t turn) {
    Row unrest = world.new_dictionary();
    world.dictionary_put(unrest, "stage", world.source.add_text("calm"));
    world.dictionary_put(unrest, "looted", world.source.add_number(0));
    if (region.active) world.dictionary_put(unrest, "takeover", world.source.add_boolean(false));
    else world.dictionary_put(unrest, "t", world.source.add_integer(turn));
    world.source.append_child(region.unrest, unrest);
    // Fiscal-seat settlement records a tax sample before history sampling.
    // Non-seat regions need the quiet sample here, but appending unconditionally
    // duplicates the fiscal-seat sample for the same turn.
    if (world.source.nodes[region.tax].count < world.source.nodes[region.population].count) {
        Row tax = world.new_dictionary();
        for (auto name : {"total", "municipal", "provincial", "national"})
            world.dictionary_put(tax, name, world.source.add_number(0));
        world.source.append_child(region.tax, tax);
    }
    Row disease = world.new_dictionary();
    {
        std::vector<std::pair<std::string, uint64_t>> counts;
        if (region.disease_summary_set) {
            constexpr std::array<std::string_view, 5> names = {
                "malnutrition", "waterborne", "respiratory", "chemical", "pestilence"};
            for (size_t i = 0; i < names.size(); ++i)
                counts.emplace_back(names[i], region.disease_cases[i]);
        } else if (region.active || world.regions.wilderness[row]) {
            for (auto i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
                Row actor = order.rows[i];
                if (!world.actors.alive[actor]) continue;
                Row disease_cell = world.field(world.actors.objects[actor], "diseases");
                if (disease_cell == missing || world.source.is_null(disease_cell)) continue;
                Row disease_items = world.source.field(world.resolve(disease_cell), "items");
                for (uint32_t disease_index = 0; disease_index < world.source.nodes[disease_items].count; ++disease_index) {
                    std::string name(world.source.string(world.source.child(disease_items, disease_index)));
                    auto found = std::find_if(counts.begin(), counts.end(), [&](const auto& entry) { return entry.first == name; });
                    if (found == counts.end()) counts.emplace_back(name, 1);
                    else ++found->second;
                }
            }
        }
        uint64_t pestilence = 0, total_cases = 0;
        for (const auto& entry : counts)
            if (entry.first == "pestilence") pestilence = entry.second;
        if (region.active && !region.disease_summary_set) {
            // With disease progression disabled Python records a Counter of
            // existing cases: absent disease names stay absent and there is
            // no synthetic `total` key.
            for (const auto& entry : counts)
                world.dictionary_put(disease, entry.first,
                                     world.source.add_integer(int64_t(entry.second)));
            world.set_attribute(region.object, "active_pestilence_count",
                                world.source.add_integer(int64_t(pestilence)));
        } else if (!region.active && !region.disease_summary_set) {
            for (auto name : {"malnutrition", "waterborne", "respiratory", "chemical"})
                world.dictionary_put(disease, name, world.source.add_integer(0));
            world.dictionary_put(disease, "total", world.source.add_integer(0));
        } else {
        for (auto name : {"malnutrition", "waterborne", "respiratory", "chemical", "pestilence"}) {
            auto found = std::find_if(counts.begin(), counts.end(),
                [&](const auto& entry) { return entry.first == name; });
            const uint64_t count = found == counts.end() ? 0 : found->second;
            world.dictionary_put(disease, name, world.source.add_integer(int64_t(count)));
            total_cases += count;
        }
        for (const auto& entry : counts) {
            if (entry.first == "malnutrition" || entry.first == "waterborne"
                    || entry.first == "respiratory" || entry.first == "chemical"
                    || entry.first == "pestilence") continue;
            world.dictionary_put(disease, entry.first, world.source.add_integer(int64_t(entry.second)));
            total_cases += entry.second;
        }
        world.dictionary_put(disease, "total", world.source.add_integer(int64_t(total_cases)));
        world.set_attribute(region.object, "active_pestilence_count", world.source.add_integer(pestilence));
        }
    }
    if (region.active) {
        for (auto pair : {std::make_pair(region.faction_support, &region.supports), {region.faction_grievance, &region.grievances}}) {
            Row values = world.new_dictionary();
            for (const auto& entry : *pair.second) world.dictionary_put(values, entry.first, world.source.add_number(entry.second));
            world.source.append_child(pair.first, values);
        }
    }
    world.source.append_child(region.disease, disease);
    // Disabled wilderness writes its own quiet census and forage sample.
    if (!region.active) {
        Row tuple = world.source.add_collection('o', {});
        world.source.put(tuple, "tuple", world.source.add_collection('l', {world.source.add_integer(turn), world.source.add_integer(0),
            world.source.add_integer(world.regions.actor_offsets[row + 1] - world.regions.actor_offsets[row])}));
        world.source.append_child(region.forage, tuple);
        world.source.append_child(region.faction_support, world.new_dictionary());
        world.source.append_child(region.faction_grievance, world.new_dictionary());
    }
}
}
