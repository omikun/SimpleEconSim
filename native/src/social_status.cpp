#include "social_status.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <unordered_map>

namespace coc {
SocialStatus::SocialStatus(const World& world) {
    auto& source = world.source;
    std::unordered_map<uint64_t, Row> by_id;
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        Row object = world.actors.objects[actor];
        by_id.emplace(world.actors.ids[actor], actor);
        uint8_t mask = world.flag(object, "is_government") ? Government : 0;
        if (world.flag(object, "is_corporation")) mask |= Corporation;
        if (world.flag(object, "is_trader")) mask |= Trader;
        if (!source.is_null(world.field(object, "company_owned"))) mask |= HasCompany;
        Row employees = source.field(world.resolve(world.field(object, "employees")), "items");
        if (source.nodes[employees].count) mask |= HasWorkers;
        Row plot = world.attribute(object, "assigned_plot_id");
        if (plot == missing || source.is_null(plot)) {
            Row memory = world.dictionary_find(world.field(object, "memory"), "mem_eviction");
            if (memory != missing) {
                Row items = source.field(world.resolve(memory), "items");
                OrderedArithmetic total;
                for (uint32_t i = 0; i < source.nodes[items].count; ++i) total.add(source.numeric(source.child(items, i)), true);
                if (total.value() > 0) mask |= Evicted;
            }
        }
        flags.push_back(mask);
        lords.push_back(world.flag(object, "is_lord"));
        classes.push_back(Unset);
    }
    for (Row region_row = 0; region_row < world.regions.objects.size(); ++region_row) {
        Row region = world.regions.objects[region_row];
        Row items = source.field(world.resolve(world.field(world.field(region, "tenure"), "plots")), "items");
        OrderedArithmetic feudal, leasehold, commons;
        for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
            Row plot = source.child(items, i);
            auto type = source.string(source.field(world.field(plot, "tenure"), "name"));
            double fraction = source.numeric(world.field(plot, "fraction"));
            if (type == "FEUDAL") feudal.add(fraction, true);
            if (type == "LEASEHOLD") leasehold.add(fraction, true);
            if (type == "COMMONS") commons.add(fraction, true);
            auto owner = by_id.find(source.integer(world.field(plot, "lord_id")));
            if (owner != by_id.end() && world.actors.regions[owner->second] == region_row) {
                if (type == "ENCLOSED") flags[owner->second] |= HoldsEnclosed;
                if (type == "FEUDAL") flags[owner->second] |= HoldsFeudal;
            }
        }
        commons_access.push_back(source.nodes[items].count ? std::min(1.0, feudal.value() + leasehold.value() * .5 + commons.value()) : 1);
    }
}
void SocialStatus::append_actor(const World& world, Row actor) {
    if (actor != flags.size()) throw std::runtime_error("Social status actors must append in slot order");
    Row object = world.actors.objects.at(actor);
    uint8_t mask = world.flag(object, "is_government") ? Government : 0;
    if (world.flag(object, "is_corporation")) mask |= Corporation;
    if (world.flag(object, "is_trader")) mask |= Trader;
    if (!world.source.is_null(world.field(object, "company_owned"))) mask |= HasCompany;
    Row employees = world.source.field(world.resolve(world.field(object, "employees")), "items");
    if (world.source.nodes[employees].count) mask |= HasWorkers;
    Row plot = world.attribute(object, "assigned_plot_id");
    if (plot == missing || world.source.is_null(plot)) {
        Row memory = world.dictionary_find(world.field(object, "memory"), "mem_eviction");
        if (memory != missing) {
            Row items = world.source.field(world.resolve(memory), "items");
            OrderedArithmetic total;
            for (uint32_t i = 0; i < world.source.nodes[items].count; ++i)
                total.add(world.source.numeric(world.source.child(items, i)), true);
            if (total.value() > 0) mask |= Evicted;
        }
    }
    flags.push_back(mask);
    lords.push_back(world.flag(object, "is_lord"));
    classes.push_back(Unset);
}
SocialStatus::Class SocialStatus::classify(const World& world, Row region, Row person,
                                           double cash) const {
    if (world.flag(person, "is_government"))
        return world.flag(person, "is_lord") ? Lord : Artisan;
    if (world.flag(person, "is_lord")) {
        Row tenure = world.field(world.regions.objects[region], "tenure");
        Row plots = world.field(world.resolve(tenure), "plots");
        Row items = world.source.field(world.resolve(plots), "items");
        bool enclosed = false, feudal = false;
        const auto id = world.source.integer(world.field(person, "id"));
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row plot = world.source.child(items, i);
            if (world.source.integer(world.field(plot, "lord_id")) != id) continue;
            auto kind = world.source.string(world.source.field(world.field(plot, "tenure"), "name"));
            enclosed |= kind == "ENCLOSED";
            feudal |= kind == "FEUDAL";
        }
        if (enclosed) return Landlord;
        if (feudal) return Lord;
    }
    if (world.flag(person, "is_corporation")) {
        Row employees = world.source.field(world.resolve(world.field(person, "employees")), "items");
        return world.source.nodes[employees].count ? Industrialist : Artisan;
    }
    Row company = world.attribute(person, "company_owned");
    if (company != missing && !world.source.is_null(company)) return Industrialist;
    Row employer = world.attribute(person, "employer");
    if (employer != missing && !world.source.is_null(employer)) return Worker;
    if (world.flag(person, "is_trader")) return Artisan;
    Row plot = world.attribute(person, "assigned_plot_id");
    Row memory = world.attribute(person, "memory");
    Row eviction = memory == missing || world.source.is_null(memory)
        ? missing : world.dictionary_find(memory, "mem_eviction");
    double eviction_sum = 0;
    if (eviction != missing && !world.source.is_null(eviction)) {
        Row values = world.source.field(world.resolve(eviction), "items");
        for (uint32_t i = 0; i < world.source.nodes[values].count; ++i)
            eviction_sum += world.source.numeric(world.source.child(values, i));
        if (world.source.nodes[values].count)
            eviction_sum /= world.source.nodes[values].count;
    }
    if ((plot == missing || world.source.is_null(plot)) && eviction_sum > 0) return Dispossessed;
    if (commons_access[region] > .5) return Serf;
    return cash >= 5 ? Tenant : Dispossessed;
}
void SocialStatus::update(const World& world, Row region) {
    for (auto position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor]) continue;
        Class result = classify(world, region, world.actors.objects[actor], world.actors.cash[actor]);
        classes[actor] = result;
    }
}
Row SocialStatus::distribution(World& world, const ActorOrder& order, Row region) const {
    std::array<uint64_t, 8> counts{};
    std::vector<uint8_t> insertion;
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        Row actor = order.rows[i];
        if (!world.actors.alive[actor]) continue;
        auto value = classes[actor];
        if (!counts.at(value)++) insertion.push_back(value);
    }
    Row result = world.new_dictionary();
    for (auto value : insertion) world.dictionary_put(result, names[value], world.source.add_integer(counts[value]));
    return result;
}
std::string_view SocialStatus::update_newborn(World& world, Row region_row, Row person) const {
    Row cash = world.field(person, "cash");
    Class result = classify(world, region_row, person,
        cash == missing ? 0 : world.source.numeric(cash));
    world.set_attribute(person, "social_class", world.source.add_text(names[result]));
    return names[result];
}
void SocialStatus::save(World& world) const {
    for (Row actor = 0; actor < classes.size(); ++actor)
        if (classes[actor] != Unset) world.set_attribute(world.actors.objects[actor], "social_class", world.source.add_text(names[classes[actor]]));
}
}
