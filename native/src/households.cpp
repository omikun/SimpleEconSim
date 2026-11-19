#include "households.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace coc {
Households::Households(const World& world) {
    auto& source = world.source;
    size_t count = world.actors.ids.size();
    families.resize(world.regions.objects.size());
    newborns.resize(families.size());
    sorted_people.resize(families.size());
    group_by_person.resize(count, missing);
    leader_to_group.resize(count, missing);
    created_by_leader.resize(count, UINT64_MAX);
    std::unordered_map<Row, Row> by_object;
    std::unordered_map<uint64_t, Row> by_id;
    for (Row actor = 0; actor < count; ++actor) {
        by_object.emplace(world.actors.objects[actor], actor);
        by_id.emplace(world.actors.ids[actor], actor);
    }
    for (Row actor = 0; actor < count; ++actor) {
        Row object = world.actors.objects[actor];
        human.push_back(world.actors.alive[actor] && !world.flag(object, "is_government") && !world.flag(object, "is_corporation"));
        native_child.push_back(world.flag(object, "is_native_child"));
        birth.push_back(source.numeric(world.field(object, "birth_round")));
        Row parent = world.field(object, "parent");
        Row parent_object = source.is_null(parent) ? missing : world.resolve(parent);
        parent_objects.push_back(parent_object);
        auto found = by_object.find(parent_object);
        parents.push_back(found == by_object.end() ? missing : found->second);
        Row grandparent = parent_object == missing ? missing : world.field(parent_object, "parent");
        grandparents.push_back(grandparent == missing || source.is_null(grandparent) ? missing : world.resolve(grandparent));
        if (human.back()) sorted_people[world.actors.regions[actor]].push_back(actor);
    }
    for (Row region = 0; region < families.size(); ++region) {
        Row version = world.attribute(world.regions.objects[region], "food_economy_version");
        needs_initialization.push_back(version == missing || source.numeric(version) != 2);
        auto& people = sorted_people[region];
        std::sort(people.begin(), people.end(), [&](Row a, Row b) { return world.actors.ids[a] < world.actors.ids[b]; });
        Row old = world.attribute(world.regions.objects[region], "households");
        if (old == missing) continue;
        Row items = source.field(world.resolve(old), "items");
        for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
            Row value = source.child(source.child(items, i), 1);
            auto leader = by_id.find(source.integer(world.dictionary(value, "buyer_id")));
            if (leader == by_id.end()) continue;
            Family family{leader->second, source.integer(world.dictionary(value, "created_turn")), {}};
            Row members = source.field(world.resolve(world.dictionary(value, "members")), "items");
            for (uint32_t j = 0; j < source.nodes[members].count; ++j) {
                auto person = by_id.find(source.integer(source.child(members, j)));
                if (person == by_id.end() || world.actors.regions[person->second] != region) continue;
                group_by_person[person->second] = families[region].size();
                family.members.push_back(person->second);
            }
            families[region].push_back(std::move(family));
        }
    }
}
bool Households::child(Row actor, uint64_t turn) const { return native_child[actor] && turn - birth[actor] < 14; }
HouseholdDemand Households::demand(const World& world, const Nutrition& nutrition,
                                   Row person, double reserve_turns) const {
    if (person >= human.size() || !human[person] || !std::isfinite(reserve_turns))
        throw std::runtime_error("Invalid household demand request");
    Row region = world.actors.regions[person], group = group_by_person[person];
    if (group == missing || group >= families[region].size())
        throw std::runtime_error("Household must be prepared before requesting food demand");
    const auto& family = families[region][group];
    OrderedArithmetic ordinary_sum, meal_sum, available_sum;
    for (Row member : family.members) {
        ordinary_sum.add(nutrition.basic(member), false);
        meal_sum.add(nutrition.appetite(member), true);
        Row emergency = world.attribute(world.actors.objects[member], "emergency_food_units");
        available_sum.add(std::max(0.0, nutrition.food_units(world, member)) +
                          std::max(0.0, nutrition.prepared_units(world, member)) +
                          (emergency == missing ? 0.0 : std::max(0.0, world.source.numeric(emergency))), true);
    }
    double ordinary = ordinary_sum.value(), meal = meal_sum.value(), available = available_sum.value();
    reserve_turns = std::max(0.0, reserve_turns);
    double target = meal + ordinary * reserve_turns;
    bool dependent = family.leader != person;
    return {std::max(0.0, meal - available), target, reserve_turns,
            dependent ? 0.0 : std::max(0.0, target - available), ordinary, available, dependent};
}
void Households::prepare(const World& world, uint64_t turn) {
    for (Row region = 0; region < families.size(); ++region) if (needs_initialization[region]) {
        rebuild(world, region, turn);
        needs_initialization[region] = false;
    }
}
void Households::record_birth(Row region, Row parent, Row newborn_reference) {
    newborns.at(region).push_back({parent, newborn_reference});
}
void Households::rebuild(const World& world, Row region, uint64_t turn) {
    const auto& previous = families[region];
    const auto& people = sorted_people[region];
    std::vector<Family> next;
    next.reserve(previous.size());
    for (const auto& family : previous) created_by_leader[family.leader] = family.created;
    auto valid_guardian = [&](Row actor) {
        return actor != missing && human[actor] && world.actors.regions[actor] == region && !child(actor, turn);
    };
    for (Row person : people) {
        Row guardian = missing;
        if (child(person, turn)) {
            Row parent = parents[person];
            // The direct parent check permits a young living parent too.
            if (parent != missing && human[parent] && world.actors.regions[parent] == region) guardian = parent;
            Row old = group_by_person[person];
            if (guardian == missing && old != missing)
                for (Row member : previous.at(old).members) if (valid_guardian(member)) { guardian = member; break; }
            if (guardian == missing && parent_objects[person] != missing)
                for (Row kin : people) {
                    if (kin != person && valid_guardian(kin) && (parent_objects[kin] == parent_objects[person]
                            || world.actors.objects[kin] == grandparents[person])) { guardian = kin; break; }
                }
        }
        Row leader = guardian == missing ? person : guardian;
        Row& index = leader_to_group[leader];
        if (index == missing) {
            uint64_t created = created_by_leader[leader] == UINT64_MAX ? turn : created_by_leader[leader];
            index = next.size();
            next.push_back({leader, created, {}});
        }
        next[index].members.push_back(person);
    }
    for (Row person : people) group_by_person[person] = missing;
    for (Row index = 0; index < next.size(); ++index) {
        for (Row person : next[index].members) group_by_person[person] = index;
        leader_to_group[next[index].leader] = missing;
    }
    for (const auto& family : previous) created_by_leader[family.leader] = UINT64_MAX;
    families[region] = std::move(next);
}
void Households::save(World& world, const ActorOrder& order) const {
    for (Row region = 0; region < families.size(); ++region) {
        Row book = world.new_dictionary();
        for (const auto& family : families[region]) {
            std::string id = std::to_string(world.actors.ids[family.leader]);
            Row values = world.new_dictionary();
            world.dictionary_put(values, "id", world.source.add_text(id));
            world.dictionary_put(values, "buyer_id", world.source.add_integer(world.actors.ids[family.leader]));
            std::vector<Row> members;
            for (Row person : family.members) {
                members.push_back(world.source.add_integer(world.actors.ids[person]));
                world.set_attribute(world.actors.objects[person], "household_id", world.source.add_text(id));
            }
            for (const auto& newborn : newborns[region]) {
                if (std::find(family.members.begin(), family.members.end(), newborn.parent) == family.members.end()) continue;
                Row child = world.resolve(newborn.reference);
                members.push_back(world.source.add_integer(world.source.integer(world.field(child, "id"))));
                world.set_attribute(child, "household_id", world.source.add_text(id));
            }
            world.dictionary_put(values, "members", world.new_list(members));
            world.dictionary_put(values, "created_turn", world.source.add_integer(family.created));
            world.dictionary_put(book, id, values);
        }
        world.set_attribute(world.regions.objects[region], "households", book);
        std::vector<std::pair<Row, Row>> people;
        for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
            Row person = order.rows[i];
            if (human[person]) people.emplace_back(world.source.add_integer(world.actors.ids[person]), world.reference(world.actors.objects[person]));
        }
        for (const auto& newborn : newborns[region]) {
            Row child = world.resolve(newborn.reference);
            auto id = world.source.integer(world.field(child, "id"));
            people.emplace_back(world.source.add_integer(id), world.reference(child));
        }
        world.set_attribute(world.regions.objects[region], "household_people", world.new_dictionary(people));
    }
}
}
