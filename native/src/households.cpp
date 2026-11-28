#include "households.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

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
    last_household_id.resize(count, UINT64_MAX);
    std::unordered_map<uint64_t, Row> by_id;
    for (Row actor = 0; actor < count; ++actor) {
        by_id.emplace(world.actors.ids[actor], actor);
    }
    for (Row actor = 0; actor < count; ++actor) {
        human.push_back(world.actors.alive[actor] && !world.has_actor_role(actor, GovernmentRole)
                        && !world.has_actor_role(actor, CorporationRole));
        if (human.back()) sorted_people[world.actors.regions[actor]].push_back(actor);
    }
    for (Row region = 0; region < families.size(); ++region) {
        needs_initialization.push_back(!world.regions.food_economy_v2[region]);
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
void Households::append_actor(const World& world, Row actor) {
    if (actor != human.size()) throw std::runtime_error("Household actors must append in slot order");
    const Row region = world.actors.regions.at(actor);
    const Row object = world.actors.objects.at(actor);
    human.push_back(world.actors.alive[actor] && !world.has_actor_role(actor, GovernmentRole)
                    && !world.has_actor_role(actor, CorporationRole));
    group_by_person.push_back(missing);
    leader_to_group.push_back(missing);
    created_by_leader.push_back(UINT64_MAX);
    last_household_id.push_back(UINT64_MAX);
    if (!human.back()) return;

    auto& people = sorted_people.at(region);
    auto insertion = std::lower_bound(people.begin(), people.end(), actor,
        [&](Row left, Row right) { return world.actors.ids[left] < world.actors.ids[right]; });
    people.insert(insertion, actor);
    auto& pending = newborns.at(region);
    auto newborn = std::find_if(pending.begin(), pending.end(), [&](const Newborn& item) {
        return world.resolve(item.reference) == object;
    });
    if (newborn == pending.end()) {
        needs_initialization[region] = true;
        return;
    }
    const Row guardian = newborn->guardian;
    auto family = guardian == missing ? families[region].end()
        : std::find_if(families[region].begin(), families[region].end(),
            [&](const Family& item) { return item.leader == guardian; });
    if (family == families[region].end()) {
        families[region].push_back({actor, uint64_t(std::max(0.0, world.actors.birth_round[actor])), {actor}});
        group_by_person[actor] = families[region].size() - 1;
        last_household_id[actor] = world.actors.ids[actor];
    } else {
        last_household_id[actor] = world.actors.ids[family->leader];
        family->members.push_back(actor);
        group_by_person[actor] = size_t(family - families[region].begin());
    }
    pending.erase(newborn);
}
void Households::relocate_actor(const World& world, Row actor, Row source, Row destination) {
    auto& residents = sorted_people.at(source);
    residents.erase(std::remove(residents.begin(), residents.end(), actor), residents.end());
    if (actor >= human.size() || !human[actor]) return;
    group_by_person[actor] = missing;
    auto& arrivals = sorted_people.at(destination);
    auto insertion = std::lower_bound(arrivals.begin(), arrivals.end(), actor,
        [&](Row left, Row right) { return world.actors.ids[left] < world.actors.ids[right]; });
    arrivals.insert(insertion, actor);
}
bool Households::child(const World& world, Row actor, uint64_t turn) const {
    return world.has_actor_role(actor, NativeChildRole) && turn - world.actors.birth_round[actor] < 14;
}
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
        if (!world.actors.alive[member]) continue;
        ordinary_sum.add(nutrition.basic(member), false);
        meal_sum.add(nutrition.appetite(member), true);
        available_sum.add(std::max(0.0, nutrition.food_units(world, member)) +
                          std::max(0.0, nutrition.prepared_units(world, member)) +
                          std::max(0.0, world.actors.emergency_food_units[member]), true);
    }
    double ordinary = ordinary_sum.value(), meal = meal_sum.value(), available = available_sum.value();
    reserve_turns = std::max(0.0, reserve_turns);
    double target = meal + ordinary * reserve_turns;
    bool dependent = family.leader != person;
    return {std::max(0.0, meal - available), target, reserve_turns,
            dependent ? 0.0 : std::max(0.0, target - available), ordinary, available, dependent};
}
bool Households::buyer(const World& world, Row person) const {
    if (person >= group_by_person.size()) return false;
    Row group = group_by_person[person];
    Row region = world.actors.regions.at(person);
    return group != missing && group < families.at(region).size()
        && families[region][group].leader == person;
}
std::vector<Row> Households::buyers(Row region) const {
    std::vector<Row> result;
    result.reserve(families.at(region).size());
    for (const auto& family : families.at(region)) result.push_back(family.leader);
    return result;
}
const std::vector<Row>& Households::family_members(const World& world, Row person) const {
    static const std::vector<Row> empty;
    if (person >= group_by_person.size()) return empty;
    const Row region = world.actors.regions.at(person), group = group_by_person[person];
    if (group == missing || group >= families.at(region).size()) return empty;
    return families[region][group].members;
}
double Households::storage_food_need(const World& world, const Nutrition& nutrition, Row person, uint64_t turn) const {
    double need = demand(world, nutrition, person, 0).ordinary;
    Row region = world.actors.regions.at(person);
    Row group = group_by_person.at(person);
    if (group == missing || group >= families.at(region).size()) return need;
    for (const auto& newborn : newborns.at(region)) {
        if (newborn.guardian != families[region][group].leader) continue;
        uint64_t age = turn - newborn.birth_round;
        need += !newborn.calorie_need_present
            ? (age < 5 ? 2 : age < 14 ? 3 : 4)
            : std::max(1.0, newborn.calorie_need_kcal) / 500.0;
    }
    return need;
}
void Households::prepare(const World& world, uint64_t turn) {
    for (Row region = 0; region < families.size(); ++region) if (needs_initialization[region]) {
        rebuild(world, region, turn);
        needs_initialization[region] = false;
    }
}
void Households::allocate(World& world, const Nutrition& nutrition, Row region) const {
    const uint32_t prepared = world.commodity_id("prepared_food");
    const uint32_t food = world.commodity_id("food");
    if (prepared == missing || food == missing) return;
    for (const auto& family : families.at(region)) {
        std::vector<Row> members;
        for (Row person : family.members)
            if (world.actors.alive[person]) members.push_back(person);
        for (uint32_t good : {prepared, food}) {
            std::vector<double> held(members.size()), targets(members.size()), donors(members.size());
            double total = 0, need = 0;
            for (size_t i = 0; i < members.size(); ++i) {
                Row person = members[i];
                const Row cell = world.actors.inventory_offsets[person] + good;
                held[i] = std::max(0.0, world.actors.inventory[cell]);
                double target = nutrition.basic(person) - world.actors.emergency_food_units[person];
                if (good == food)
                    target -= std::max(0.0, world.actors.inventory[
                        world.actors.inventory_offsets[person] + prepared]);
                targets[i] = std::max(0.0, target);
                total += held[i];
                need += targets[i];
            }
            const double share = need > 0 ? std::min(1.0, total / need) : 0;
            for (size_t i = 0; i < members.size(); ++i)
                donors[i] = std::max(0.0, held[i] - targets[i] * share);
            for (size_t recipient = 0; recipient < members.size(); ++recipient) {
                double gap = std::max(0.0, targets[recipient] * share - held[recipient]);
                for (size_t donor = 0; donor < members.size() && gap > .001; ++donor) {
                    const double moved = std::min(gap, donors[donor]);
                    if (moved <= 0) continue;
                    const Row source_actor = members[donor], destination_actor = members[recipient];
                    const Row source_cell = world.actors.inventory_offsets[source_actor] + good;
                    const Row destination_cell = world.actors.inventory_offsets[destination_actor] + good;
                    world.actors.inventory[source_cell] -= moved;
                    world.actors.inventory[destination_cell] += moved;
                    world.set_actor_inventory_graph_number(source_actor, good, world.actors.inventory[source_cell]);
                    world.set_actor_inventory_graph_number(destination_actor, good,
                                                           world.actors.inventory[destination_cell]);
                    donors[donor] -= moved;
                    gap -= moved;
                }
            }
        }
    }
}
void Households::record_birth(const World& world, Row region, Row parent, Row newborn_reference) {
    Row child = world.resolve(newborn_reference);
    const Row birth = world.field(child, "birth_round");
    const Row calorie_need = world.attribute(child, "calorie_need_kcal");
    Newborn newborn{parent, newborn_reference};
    newborn.id = world.source.integer(world.field(child, "id"));
    newborn.birth_round = world.source.integer(birth);
    newborn.calorie_need_present = calorie_need != missing && !world.source.is_null(calorie_need);
    if (newborn.calorie_need_present) newborn.calorie_need_kcal = world.source.numeric(calorie_need);
    newborns.at(region).push_back(newborn);
}
std::vector<std::pair<Row, Row>> Households::newborn_entries(Row region) const {
    std::vector<std::pair<Row, Row>> entries;
    for (const auto& newborn : newborns.at(region))
        entries.emplace_back(newborn.reference, newborn.guardian);
    return entries;
}
void Households::rebuild(const World& world, Row region, uint64_t turn) {
    const auto& previous = families[region];
    const auto& people = sorted_people[region];
    std::vector<Family> next;
    next.reserve(previous.size());
    for (const auto& family : previous) created_by_leader[family.leader] = family.created;
    auto valid_guardian = [&](Row actor) {
        return actor != missing && human[actor] && world.actors.alive[actor]
            && world.actors.regions[actor] == region && !child(world, actor, turn);
    };
    std::unordered_set<uint64_t> farm_operators;
    for (Row farm : world.farms.region_rows[region]) {
        if (world.farms.area[farm] > 0.0)
            farm_operators.insert(world.farms.operator_ids[farm]);
    }
    const Row food_good = world.commodity_id("food");
    auto is_family_farm_helper = [&](Row person) {
        if (world.has_actor_role(person, TraderRole) || world.actors.employers[person] != missing)
            return false;
        const double born = world.actors.birth_round[person];
        const double elapsed = std::max(0.0, double(turn) - born);
        const double age = world.has_actor_role(person, NativeChildRole) ? elapsed
            : born < 0 ? double(turn) - born : (world.actors.founding_age_offset[person] > 0
                ? world.actors.founding_age_offset[person] : 22.0) + elapsed;
        if (age < 8.0) return false;
        Row parent = world.actors.parent_slots[person];
        if (parent == missing || !human[parent] || !world.actors.alive[parent]
                || world.actors.regions[parent] != region)
            return false;
        if (world.actors.outputs[person] != food_good) return false;
        if (farm_operators.count(world.actors.ids[person])) return false;
        return farm_operators.count(world.actors.ids[parent]) > 0;
    };
    for (Row person : people) {
        if (!human[person] || !world.actors.alive[person]) continue;
        Row guardian = missing;
        const bool is_child = child(world, person, turn);
        if (is_child) {
            Row parent = world.actors.parent_slots[person];
            // The direct parent check permits a young living parent too.
            if (parent != missing && human[parent] && world.actors.alive[parent]
                    && world.actors.regions[parent] == region) guardian = parent;
            Row old = group_by_person[person];
            if (guardian == missing && old != missing)
                for (Row member : previous.at(old).members) if (valid_guardian(member)) { guardian = member; break; }
            if (guardian == missing && world.actors.parent_objects[person] != missing)
                for (Row kin : people) {
                    if (kin != person && valid_guardian(kin) && (world.actors.parent_objects[kin] == world.actors.parent_objects[person]
                            || world.actors.objects[kin] == world.actors.grandparent_objects[person])) { guardian = kin; break; }
                }
        } else if (is_family_farm_helper(person)) {
            guardian = world.actors.parent_slots[person];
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
        const uint64_t leader_id = world.actors.ids[next[index].leader];
        for (Row person : next[index].members) {
            group_by_person[person] = index;
            last_household_id[person] = leader_id;
        }
    }
    // Python's household rebuild assigns a newborn with a deceased parent to
    // the lowest-ID living adult sibling, then to the parent's parent. Births
    // lack actor slots until the next actor-table rebuild, so keep that
    // guardian alongside each newborn reference.
    for (auto& newborn : newborns[region]) {
        Row guardian = missing;
        if (newborn.parent != missing && human[newborn.parent]
                && world.actors.alive[newborn.parent]
                && world.actors.regions[newborn.parent] == region) {
            guardian = newborn.parent;
        } else if (newborn.parent != missing) {
            Row grandparent_object = world.actors.grandparent_objects[newborn.parent];
            const uint64_t parent_id = world.actors.ids[newborn.parent];
            for (Row candidate : people) {
                if (!valid_guardian(candidate)) continue;
                const bool sibling = world.actors.parent_slots[candidate] != missing
                    && world.actors.ids[world.actors.parent_slots[candidate]] == parent_id;
                const bool aunt_or_uncle = grandparent_object != missing
                    && world.actors.objects[candidate] == grandparent_object;
                if (sibling || aunt_or_uncle) { guardian = candidate; break; }
            }
        }
        newborn.guardian = guardian;
        if (guardian != missing) {
            Row group = leader_to_group[guardian];
            if (group == missing) {
                uint64_t created = created_by_leader[guardian] == UINT64_MAX
                    ? turn : created_by_leader[guardian];
                group = next.size();
                next.push_back({guardian, created, {}});
                leader_to_group[guardian] = group;
            }
            newborn.guardian = next[group].leader;
        }
    }
    // Reset the temporary leader map entries used while grouping residents
    // and assigning newborns.
    for (const auto& family : next) leader_to_group[family.leader] = missing;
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
                if (newborn.guardian != family.leader) continue;
                Row child = world.resolve(newborn.reference);
                members.push_back(world.source.add_integer(int64_t(newborn.id)));
                world.set_attribute(child, "household_id", world.source.add_text(id));
            }
            world.dictionary_put(values, "members", world.new_list(members));
            world.dictionary_put(values, "created_turn", world.source.add_integer(family.created));
            world.dictionary_put(book, id, values);
        }
        for (const auto& newborn : newborns[region]) if (newborn.guardian == missing) {
            Row child = world.resolve(newborn.reference);
            uint64_t child_id = newborn.id;
            std::string id = std::to_string(child_id);
            Row values = world.new_dictionary();
            world.dictionary_put(values, "id", world.source.add_text(id));
            world.dictionary_put(values, "buyer_id", world.source.add_integer(child_id));
            world.dictionary_put(values, "members", world.new_list({world.source.add_integer(child_id)}));
            world.dictionary_put(values, "created_turn", world.source.add_integer(int64_t(newborn.birth_round)));
            world.set_attribute(child, "household_id", world.source.add_text(id));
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
            auto id = newborn.id;
            people.emplace_back(world.source.add_integer(id), world.reference(child));
        }
        world.set_attribute(world.regions.objects[region], "household_people", world.new_dictionary(people));
    }
    for (Row actor = 0; actor < last_household_id.size(); ++actor) {
        if (last_household_id[actor] == UINT64_MAX || world.actors.alive[actor]) continue;
        world.set_attribute(world.actors.objects[actor], "household_id",
                            world.source.add_text(std::to_string(last_household_id[actor])));
    }
}
}
