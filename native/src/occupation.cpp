#include "occupation.hpp"
#include <algorithm>

namespace coc {
namespace {
Row integer(World& world, uint64_t value) {
    Row node = world.source.add_number(0); world.source.set_integer(node, value); return node;
}
}
OccupationEntry::OccupationEntry(World& world) {
    for (Row row = 0; row < world.actors.objects.size(); ++row) append_actor(world, row);
    events.reserve(eligible.size());
}
void OccupationEntry::append_actor(const World& world, Row row) {
    Row actor = world.actors.objects[row];
    Row output_value = world.resolve(world.field(actor, "output"));
    auto output = std::string(world.source.string(world.source.field(output_value, "name")));
    outputs.push_back(output);
    bool primary_missing = world.source.is_null(world.field(actor, "primary_livelihood"));
    eligible.push_back(world.flag(actor, "alive") && !world.flag(actor, "is_corporation") && !world.flag(actor, "is_government")
                       && !world.flag(actor, "military_unit_id") && primary_missing && output != "none" && output != "gov");
    child.push_back(world.flag(actor, "is_native_child"));
    birth.push_back(world.source.numeric(world.field(actor, "birth_round")));
    Row age = world.attribute(actor, "founding_age_offset");
    offset.push_back(age == missing ? 0 : world.source.numeric(age));
    Row employer = world.actors.employers[row];
    if (employer == missing) prior.emplace_back("none");
    else {
        Row employer_output = world.resolve(world.field(world.actors.objects[employer], "output"));
        prior.emplace_back(world.source.string(world.source.field(employer_output, "name")));
    }
    entered.push_back(0);
}
void OccupationEntry::enter(const World& world, Row actor, uint64_t turn, RecordWriter& evidence) {
    while (eligible.size() <= actor) append_actor(world, eligible.size());
    if (!eligible[actor] || entered[actor]) return;
    double elapsed = std::max(0.0, turn - birth[actor]);
    double age = child[actor] ? elapsed : birth[actor] < 0 ? turn - birth[actor] : (offset[actor] > 0 ? offset[actor] : 22) + elapsed;
    if (age < 14) return;
    entered[actor] = true;
    if (prior[actor] == outputs[actor]) return;
    events.push_back({actor, turn, prior[actor], outputs[actor]});
    evidence << "{\"turn\":" << turn << ",\"kind\":\"youth_livelihood_entry\",\"actor_id\":" << world.actors.ids[actor]
             << ",\"old\":\"" << prior[actor] << "\",\"new\":\"" << outputs[actor] << "\",\"reason\":\"adult_entry\"}\n";
}
void OccupationEntry::save(World& world) {
    for (Row actor = 0; actor < entered.size(); ++actor) if (entered[actor])
        world.set_attribute(world.actors.objects[actor], "primary_livelihood", world.field(world.actors.objects[actor], "output"));
    std::vector<std::vector<Row>> by_region(world.regions.objects.size());
    for (const auto& event : events) {
        Row actor = world.actors.objects[event.actor];
        world.set_attribute(actor, "last_career_switch", integer(world, event.turn));
        world.set_attribute(actor, "livelihood_started_turn", integer(world, event.turn));
        Row values = world.new_dictionary();
        world.dictionary_put(values, "turn", integer(world, event.turn));
        world.dictionary_put(values, "person_id", integer(world, world.actors.ids[event.actor]));
        world.dictionary_put(values, "old", world.source.add_text(event.old_name));
        world.dictionary_put(values, "new", world.source.add_text(event.new_name));
        world.dictionary_put(values, "reason", world.source.add_text("adult_entry"));
        Row no = world.source.nodes.size(); world.source.nodes.push_back({'t', 0, 0, 0});
        world.dictionary_put(values, "voluntary", no);
        by_region[world.actors.regions[event.actor]].push_back(values);
        if (event.old_name != "none" && event.old_name != "gov") {
            Row memory = world.field(actor, "memory");
            Row history = world.dictionary_find(memory, "mem_career_history");
            if (history == missing) world.dictionary_put(memory, "mem_career_history", world.new_list({world.source.add_text(event.old_name)}));
            else {
                Row items = world.source.field(world.resolve(history), "items");
                std::vector<Row> rows;
                auto count = world.source.nodes[items].count;
                for (uint32_t i = count > 31 ? count - 31 : 0; i < count; ++i) rows.push_back(world.source.child(items, i));
                rows.push_back(world.source.add_text(event.old_name));
                world.source.replace_children(items, rows);
            }
        }
    }
    for (Row region = 0; region < by_region.size(); ++region) {
        auto& additions = by_region[region];
        if (additions.empty()) continue;
        Row prior_log = world.attribute(world.regions.objects[region], "career_events");
        std::vector<Row> rows;
        if (prior_log != missing) {
            Row items = world.source.field(world.resolve(prior_log), "items");
            auto count = world.source.nodes[items].count;
            size_t keep = additions.size() >= 500 ? 0 : 500 - additions.size();
            for (uint32_t i = count > keep ? count - keep : 0; i < count; ++i) rows.push_back(world.source.child(items, i));
        }
        auto begin = additions.size() > 500 ? additions.size() - 500 : 0;
        rows.insert(rows.end(), additions.begin() + begin, additions.end());
        world.set_attribute(world.regions.objects[region], "career_events", world.new_list(rows));
    }
    events.clear();
}
}
