#include "farm_opening.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <stdexcept>

namespace coc {
namespace {
double number(const World& world, Row object, std::string_view key, double fallback) {
    Row cell = world.attribute(object, key);
    return cell == missing ? fallback : world.source.numeric(cell);
}
std::string text(const World& world, Row object, std::string_view key, std::string fallback = {}) {
    Row cell = world.attribute(object, key);
    return cell == missing || world.source.is_null(cell) ? fallback : std::string(world.source.string(cell));
}
int64_t milli(double value) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.3f", value);
    return std::llround(std::strtod(text, nullptr) * 1000);
}
uint32_t commodity(const World& world, std::string_view name) {
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row item = world.source.child(goods, i);
        if (world.source.string(world.source.field(item, "name")) == name)
            return world.source.integer(world.source.field(item, "value"));
    }
    throw std::runtime_error("Unknown opening commodity");
}
}
FarmOpening::FarmOpening(World& world) : food(commodity(world, "food")) {
    auto& source = world.source;
    std::unordered_map<std::string, size_t> plot_rows;
    for (Row row = 0; row < world.regions.objects.size(); ++row) {
        Row region = world.regions.objects[row];
        areas.push_back(number(world, region, "agricultural_area", 0));
        endowments.push_back({});
        preinitialized.push_back(number(world, region, "food_economy_version", 0) == 2);
        saved.push_back(false);
        soil.push_back(std::max(0.0, number(world, region, "soil_fertility", 1)));
        pollution.push_back(std::max(0.4, 1 - std::max(0.0, number(world, region, "pollution_water", 0) - 10) * 0.01));
        shock.push_back(number(world, region, "scenario_food_yield_modifier", 1));
        balanced.push_back(text(world, region, "food_opening_mode", "authored") == "balanced");
        phase_offsets.push_back(number(world, region, "seasonal_phase_offset", 0));
        double terrain_value = 1;
        Row land = source.field(world.resolve(world.field(region, "terrain")), "items");
        for (uint32_t i = 0; i < source.nodes[land].count; ++i) {
            Row pair = source.child(land, i);
            Row key = source.child(pair, 0);
            if (source.nodes[key].tag == 'o' && source.string(source.field(key, "name")) == "food")
                terrain_value = source.numeric(source.child(pair, 1));
        }
        terrain.push_back(std::max(0.0, terrain_value));
        Row list = source.field(world.resolve(world.field(world.field(region, "tenure"), "plots")), "items");
        for (uint32_t i = 0; i < source.nodes[list].count; ++i) {
            Row object = world.resolve(source.child(list, i));
            auto type = text(world, object, "production_type", "arable");
            if (type != "arable" && type != "mixed") continue;
            Plot plot;
            plot.object = object;
            plot.region = row;
            plot.id = text(world, object, "plot_id");
            plot.tenure = source.string(source.field(world.field(object, "tenure"), "name"));
            plot.fraction = source.numeric(world.field(object, "fraction"));
            plot.controller = number(world, object, "controlled_by_id", source.integer(world.field(object, "lord_id")));
            Row tenants = source.field(world.resolve(world.field(object, "tenant_ids")), "items");
            for (uint32_t j = 0; j < source.nodes[tenants].count; ++j) plot.tenants.push_back(source.integer(source.child(tenants, j)));
            plot_rows.emplace(plot.id, plots.size());
            plots.push_back(std::move(plot));
        }
    }
    field_access.resize(world.actors.ids.size());
    for (Row region : world.regions.objects) {
        Row rights = source.field(world.resolve(world.field(region, "access_rights")), "items");
        std::unordered_map<uint64_t, double> access;
        for (uint32_t i = 0; i < source.nodes[rights].count; ++i) {
            Row pair = source.child(rights, i);
            auto id = source.integer(source.child(pair, 0));
            Row items = source.field(world.resolve(source.child(pair, 1)), "items");
            double value = 0;
            for (uint32_t j = 0; j < source.nodes[items].count; ++j) {
                Row right = world.resolve(source.child(items, j));
                if (text(world, right, "resource") != "field") continue;
                auto found = plot_rows.find(text(world, right, "plot_id"));
                if (found == plot_rows.end()) continue;
                const auto& plot = plots[found->second];
                double weight = plot.tenure == "FEUDAL" || plot.tenure == "COMMONS" ? 1 : plot.tenure == "LEASEHOLD" ? 0.5 : 0;
                value += plot.fraction * weight * source.numeric(world.field(right, "usable_share"));
            }
            access[id] = std::clamp(value, 0.0, 1.0);
        }
        for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
            auto found = access.find(world.actors.ids[actor]);
            if (found != access.end()) field_access[actor] = found->second;
        }
    }
    for (Row object : world.actors.objects) {
        human.push_back(world.flag(object, "alive") && !world.flag(object, "is_corporation") && !world.flag(object, "is_government"));
        lord.push_back(world.flag(object, "is_lord"));
        child.push_back(world.flag(object, "is_native_child"));
        birth.push_back(source.numeric(world.field(object, "birth_round")));
        founding_age.push_back(number(world, object, "founding_age_offset", 0));
        assigned.push_back(text(world, object, "assigned_plot_id"));
        auto name = source.string(source.field(world.field(object, "output"), "name"));
        profession.push_back(commodity(world, name));
    }
}
void FarmOpening::settle_succession(World& world) {
    auto& source = world.source;
    std::unordered_map<uint64_t, Row> actors;
    for (Row row = 0; row < world.actors.ids.size(); ++row)
        actors.emplace(world.actors.ids[row], row);
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row tile = world.regions.objects[region];
        Row farms = world.attribute(tile, "farms");
        if (farms == missing || source.is_null(farms)) continue;
        Row entries = source.field(world.resolve(farms), "items");
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            Row pair = source.child(entries, i);
            Row farm = source.child(pair, 1);
            uint64_t operator_id = source.integer(world.dictionary(farm, "operator_id"));
            auto operator_row = actors.find(operator_id);
            if (operator_row != actors.end() && world.actors.alive[operator_row->second]) continue;
            Row former = operator_row == actors.end()
                ? world.actor_object(operator_id)
                : world.actors.objects[operator_row->second];
            if (former == missing) continue;
            uint64_t successor_id = UINT64_MAX;
            for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
                Row object = world.actors.objects[actor];
                if (!world.actors.alive[actor] || world.flag(object, "is_corporation")
                        || world.flag(object, "is_government")) continue;
                Row parent = world.attribute(object, "parent");
                if (parent == missing || source.is_null(parent) || world.resolve(parent) != former) continue;
                successor_id = std::min(successor_id, world.actors.ids[actor]);
            }
            if (successor_id == UINT64_MAX) {
                std::string plot_id(source.string(world.dictionary(farm, "plot_id")));
                Row tenure = world.field(tile, "tenure");
                Row plot_list = source.field(world.resolve(world.field(tenure, "plots")), "items");
                for (uint32_t j = 0; j < source.nodes[plot_list].count; ++j) {
                    Row plot = world.resolve(source.child(plot_list, j));
                    Row id = world.field(plot, "plot_id");
                    if (source.string(id) != plot_id) continue;
                    uint64_t lord_id = source.integer(world.field(plot, "lord_id"));
                    auto lord = actors.find(lord_id);
                    if (lord != actors.end() && world.actors.alive[lord->second]) {
                        successor_id = lord_id;
                    }
                    break;
                }
            }
            if (successor_id == UINT64_MAX) continue;
            world.dictionary_put(farm, "operator_id", source.add_integer(int64_t(successor_id)));
            world.dictionary_put(farm, "employer_id", source.add_null());
        }
    }
}
bool FarmOpening::can_operate(const World& world, Row actor, Row region, std::string_view id) const {
    std::string context = "actor state";
    try {
    if (actor >= world.actors.ids.size()) return false;
    bool controlled = false;
    for (const auto& plot : plots) if (plot.region == region && plot.id == id) {
        controlled = plot.tenure == "ENCLOSED" && plot.controller == world.actors.ids[actor];
        break;
    }
    if (controlled) return true;
    Row object = world.actors.objects[actor];
    if (world.flag(object, "is_native_child")) {
        context = "child livelihood";
        Row livelihood = world.attribute(object, "primary_livelihood");
        if (livelihood == missing || world.source.is_null(livelihood)) return false;
    }
    return profession[actor] == food && field_access[actor] > 0;
    } catch (const std::exception& error) {
        throw std::runtime_error(context + ": " + error.what());
    }
}
void FarmOpening::initialize(World& world, uint64_t turn, const Water& allocation) {
    if (initialized) return;
    initialized = true;
    opening_turn = turn;
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        auto region = world.actors.regions[actor];
        endowments[region].before += world.actors.inventory[world.actors.inventory_offsets[actor] + food];
        if (!preinitialized[region] && balanced[region] && human[actor])
            world.actors.inventory[world.actors.inventory_offsets[actor] + food] = 0;
    }
    for (const auto& plot : plots) {
        if (preinitialized[plot.region]) continue;
        std::vector<Row> candidates;
        auto region = plot.region;
        for (auto actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
            double elapsed = std::max(0.0, turn - birth[actor]);
            double age = child[actor] ? elapsed : birth[actor] < 0 ? turn - birth[actor] : (founding_age[actor] > 0 ? founding_age[actor] : 22) + elapsed;
            bool tenant = std::find(plot.tenants.begin(), plot.tenants.end(), world.actors.ids[actor]) != plot.tenants.end();
            if (human[actor] && !lord[actor] && age >= 14 && field_access[actor] > 0
                    && plot.tenure != "ENCLOSED" && (assigned[actor] == plot.id || tenant)) candidates.push_back(actor);
            else if (plot.tenure == "ENCLOSED" && world.actors.alive[actor] && world.actors.ids[actor] == plot.controller) candidates.push_back(actor);
        }
        std::sort(candidates.begin(), candidates.end(), [&](Row a, Row b) { return world.actors.ids[a] < world.actors.ids[b]; });
        auto growers = std::count_if(candidates.begin(), candidates.end(), [&](Row actor) {
            return profession[actor] == food || (plot.tenure == "ENCLOSED" && world.actors.ids[actor] == plot.controller);
        });
        double each = areas[region] * plot.fraction / std::max<size_t>(1, candidates.size());
        double growing_area = plot.tenure == "COMMONS" || plot.tenure == "ENCLOSED"
                            ? areas[region] * plot.fraction / std::max<int64_t>(1, growers) : each;
        double water = std::clamp(allocation.allocation(region, plot.id), 0.25, 1.25);
        double anomaly = 0.5 * std::sin(2 * std::acos(-1.0) * ((turn % 80) / 80.0));
        double climate = anomaly > 0.15 ? std::max(1.0, 1 + anomaly * 0.5) : anomaly < -0.15 ? std::max(0.65, 1 + anomaly * 0.70) : 1;
        char digits[64]; std::snprintf(digits, sizeof(digits), "%.3f", climate); climate = std::strtod(digits, nullptr);
        for (Row actor : candidates) {
            bool operates = profession[actor] == food || (plot.tenure == "ENCLOSED" && world.actors.ids[actor] == plot.controller);
            double area = (plot.tenure == "COMMONS" || plot.tenure == "ENCLOSED") ? (operates ? growing_area : 0) : each;
            Farm farm{region, actor, plot.id, area, area * 120.0 * 1.5, 0, 0};
            if (balanced[region] && operates) {
                double factor = terrain[region] * soil[region] * water * shock[region] * climate * pollution[region];
                double gross = area * number(world, world.regions.objects[region], "crop_yield_per_area", 120) * factor;
                double kept = std::min(gross, area * 6.0);
                farm.seed = std::min(milli(kept), milli(gross));
                auto available = std::max<int64_t>(0, milli(gross) - farm.seed);
                auto withdrawn = std::min<int64_t>(milli(std::max(0.0, gross - kept)), available);
                farm.grain = milli(gross) - withdrawn;
                world.actors.inventory[world.actors.inventory_offsets[actor] + food] += withdrawn / 1000.0;
                endowments[region].harvest += milli(gross) / 1000.0;
                endowments[region].seed += farm.seed / 1000.0;
            } else if (!balanced[region] && profession[actor] == food) {
                double& stock = world.actors.inventory[world.actors.inventory_offsets[actor] + food];
                farm.grain = std::min(milli(std::min(stock / 4, area * 6)), milli(stock));
                stock = (milli(stock) - farm.grain) / 1000.0;
                farm.seed = std::min(milli(area * 6), farm.grain);
                endowments[region].seed += farm.seed / 1000.0;
            }
            endowments[region].area += farm.area;
            farms.push_back(farm);
        }
    }
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        auto region = world.actors.regions[actor];
        if (!preinitialized[region] && balanced[region] && human[actor] && profession[actor] != food) {
            double need = world.source.numeric(world.field(world.actors.objects[actor], "calorie_need_kcal"));
            double pantry = std::max(1.0, std::ceil(need / 500)) * 2;
            world.actors.inventory[world.actors.inventory_offsets[actor] + food] += pantry;
            endowments[region].pantry += pantry;
        }
    }
    std::vector<OrderedArithmetic> area_sum(endowments.size()), cycle_sum(endowments.size()), bridge_sum(endowments.size());
    for (const auto& farm : farms) {
        area_sum[farm.region].add(farm.area, true);
        cycle_sum[farm.region].add(std::max(0.0, farm.area * (number(world, world.regions.objects[farm.region], "crop_yield_per_area", 120) - 6)), true);
    }
    auto prepared = commodity(world, "prepared_food");
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        if (!human[actor]) continue;
        Row region = world.actors.regions[actor];
        double need = world.source.numeric(world.field(world.actors.objects[actor], "calorie_need_kcal"));
        endowments[region].ordinary += std::max(1.0, std::ceil(need / 500));
        auto begin = world.actors.inventory_offsets[actor];
        bridge_sum[region].add(world.actors.inventory[begin + food] + world.actors.inventory[begin + prepared], true);
    }
    for (Row region = 0; region < endowments.size(); ++region) {
        endowments[region].area = area_sum[region].value();
        endowments[region].cycle = cycle_sum[region].value();
        endowments[region].private_bridge = bridge_sum[region].value();
    }

}
}
