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
void SocialStatus::update(const World& world, Row region) {
    for (auto actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
        if (!world.actors.alive[actor]) continue;
        auto mask = flags[actor];
        Class result = Artisan;
        if (mask & Government) result = lords[actor] ? Lord : Artisan;
        else if (lords[actor] && (mask & HoldsEnclosed)) result = Landlord;
        else if (lords[actor] && (mask & HoldsFeudal)) result = Lord;
        else if (mask & Corporation) result = mask & HasWorkers ? Industrialist : Artisan;
        else if (mask & HasCompany) result = Industrialist;
        else if (world.actors.employers[actor] != missing) result = Worker;
        else if (mask & Trader) result = Artisan;
        else if (mask & Evicted) result = Dispossessed;
        else if (commons_access[region] > .5) result = Serf;
        else result = world.actors.cash[actor] >= 5 ? Tenant : Dispossessed;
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
void SocialStatus::save(World& world) const {
    for (Row actor = 0; actor < classes.size(); ++actor)
        if (classes[actor] != Unset) world.set_attribute(world.actors.objects[actor], "social_class", world.source.add_text(names[classes[actor]]));
}
}
