#include "farm_opening.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <unordered_set>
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
void FarmOpening::append_actor_state(World& world) {
    auto& source = world.source;
    const size_t count = world.actors.ids.size();
    const size_t first = human.size();
    if (first >= count) return;
    human.resize(count);
    lord.resize(count);
    child.resize(count);
    birth.resize(count);
    founding_age.resize(count);
    assigned.resize(count);
    profession.resize(count);
    field_access.resize(count, 0.0);
    for (Row actor = first; actor < count; ++actor) {
        Row object = world.actors.objects[actor];
        human[actor] = world.actors.alive[actor] && !world.flag(object, "is_corporation")
            && !world.flag(object, "is_government");
        lord[actor] = world.flag(object, "is_lord");
        child[actor] = world.flag(object, "is_native_child");
        birth[actor] = source.numeric(world.field(object, "birth_round"));
        founding_age[actor] = number(world, object, "founding_age_offset", 0);
        assigned[actor] = text(world, object, "assigned_plot_id");

        Row output = world.field(object, "output");
        if (output == missing || source.is_null(output)) output = world.field(object, "primary_livelihood");
        std::string name = "none";
        if (output != missing && !source.is_null(output)) name = source.string(source.field(output, "name"));
        profession[actor] = commodity(world, name);
    }

    std::unordered_map<std::string, const Plot*> plot_by_id;
    for (const auto& plot : plots) plot_by_id.emplace(plot.id, &plot);
    std::unordered_map<uint64_t, Row> new_actor_rows;
    for (Row actor = first; actor < count; ++actor) new_actor_rows.emplace(world.actors.ids[actor], actor);
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row book = world.attribute(world.regions.objects[region], "access_rights");
        if (book == missing || source.is_null(book)) continue;
        Row rights = source.field(world.resolve(book), "items");
        for (uint32_t i = 0; i < source.nodes[rights].count; ++i) {
            Row pair = source.child(rights, i);
            uint64_t id = source.integer(source.child(pair, 0));
            auto actor = new_actor_rows.find(id);
            if (actor == new_actor_rows.end() || world.actors.regions[actor->second] != region) continue;
            Row items = source.field(world.resolve(source.child(pair, 1)), "items");
            double value = 0;
            for (uint32_t j = 0; j < source.nodes[items].count; ++j) {
                Row right = world.resolve(source.child(items, j));
                if (text(world, right, "resource") != "field") continue;
                auto found = plot_by_id.find(text(world, right, "plot_id"));
                if (found == plot_by_id.end() || found->second->region != region) continue;
                const auto& plot = *found->second;
                double weight = plot.tenure == "FEUDAL" || plot.tenure == "COMMONS" ? 1.0
                    : plot.tenure == "LEASEHOLD" ? 0.5 : 0.0;
                value += plot.fraction * weight * source.numeric(world.field(right, "usable_share"));
            }
            field_access[actor->second] = std::clamp(value, 0.0, 1.0);
        }
    }
}
void FarmOpening::settle_succession(World& world, const ActorOrder& order,
                                    uint64_t turn, Row region_filter) {
    auto& source = world.source;
    append_actor_state(world);
    std::unordered_map<uint64_t, Row> actors;
    for (Row row = 0; row < world.actors.ids.size(); ++row)
        actors.emplace(world.actors.ids[row], row);
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        if (region_filter != missing && region != region_filter) continue;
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
            double oldest_birth_turn = std::numeric_limits<double>::infinity();
            Row successor = missing;
            auto consider = [&](Row object) {
                Row alive = world.field(object, "alive");
                if (alive == missing || source.nodes[alive].tag != 't'
                        || world.flag(object, "is_corporation")) return;
                Row parent = world.attribute(object, "parent");
                if (parent == missing || source.is_null(parent) || world.resolve(parent) != former) return;
                double birth_turn = source.numeric(world.field(object, "birth_round"));
                uint64_t candidate_id = source.integer(world.field(object, "id"));
                if (successor == missing || birth_turn < oldest_birth_turn
                        || (birth_turn == oldest_birth_turn && candidate_id < successor_id)) {
                    successor = object;
                    successor_id = candidate_id;
                    oldest_birth_turn = birth_turn;
                }
            };
            Row members = source.field(world.resolve(world.field(tile, "agents")), "items");
            for (uint32_t i = 0; i < source.nodes[members].count; ++i)
                consider(world.resolve(source.child(members, i)));
            for (Row child : order.pending_births(world, region)) consider(world.resolve(child));
            if (successor == missing) {
                std::string plot_id(source.string(world.dictionary(farm, "plot_id")));
                Row tenure = world.field(tile, "tenure");
                Row plot_list = source.field(world.resolve(world.field(tenure, "plots")), "items");
                for (uint32_t j = 0; j < source.nodes[plot_list].count; ++j) {
                    Row plot = world.resolve(source.child(plot_list, j));
                    Row id = world.field(plot, "plot_id");
                    if (source.string(id) != plot_id) continue;
                    uint64_t lord_id = source.integer(world.field(plot, "lord_id"));
                    auto lord = actors.find(lord_id);
                    if (lord != actors.end() && world.actors.regions[lord->second] == region
                            && world.actors.alive[lord->second]) {
                        successor_id = lord_id;
                        successor = world.actors.objects[lord->second];
                    }
                    break;
                }
            }
            if (successor == missing) continue;
            world.dictionary_put(farm, "operator_id", source.add_integer(int64_t(successor_id)));
            world.dictionary_put(farm, "employer_id", source.add_null());
            Row assigned_plot = world.attribute(successor, "assigned_plot_id");
            if (assigned_plot == missing || source.is_null(assigned_plot))
                world.set_attribute(successor, "assigned_plot_id",
                                    source.add_text(source.string(world.dictionary(farm, "plot_id"))));
        }

        Row offset_node = world.attribute(tile, "seasonal_phase_offset");
        uint64_t offset = offset_node == missing || source.is_null(offset_node)
            ? 0 : source.integer(offset_node);
        uint64_t seasonal_turn = turn + offset;
        uint64_t epoch = seasonal_turn / 10;
        if (seasonal_turn % 10 >= 2) continue;
        Row prior_epoch = world.attribute(tile, "_commons_allotment_epoch");
        if (prior_epoch != missing && !source.is_null(prior_epoch)
                && source.integer(prior_epoch) == epoch) continue;

        Row farm_items = source.field(world.resolve(farms), "items");
        for (const auto& plot : plots) {
            if (plot.region != region || (plot.tenure != "COMMONS" && plot.tenure != "ENCLOSED")) continue;
            struct Operation { Row farm; bool selected; };
            std::vector<Operation> operations;
            double storage_total = 0;
            size_t selected_count = 0;
            for (uint32_t i = 0; i < source.nodes[farm_items].count; ++i) {
                Row farm = source.child(source.child(farm_items, i), 1);
                Row plot_id = world.dictionary(farm, "plot_id");
                if (source.string(plot_id) != plot.id) continue;
                Row storage = world.dictionary_find(farm, "storage_capacity");
                if (storage != missing && !source.is_null(storage)) storage_total += source.numeric(storage);
                uint64_t operator_id = source.integer(world.dictionary(farm, "operator_id"));
                auto actor = actors.find(operator_id);
                bool selected = actor != actors.end() && world.actors.alive[actor->second]
                    && can_operate(world, actor->second, region, plot.id);
                operations.push_back({farm, selected});
                selected_count += selected;
            }
            const double count = double(std::max<size_t>(1, selected_count));
            const double area_each = areas[region] * plot.fraction / count;
            const double storage_each = storage_total / count;
            for (const auto& operation : operations) {
                world.dictionary_put(operation.farm, "area", source.add_number(operation.selected ? area_each : 0));
                world.dictionary_put(operation.farm, "storage_capacity",
                                     source.add_number(operation.selected && selected_count ? storage_each : 0));
            }
        }
        world.set_attribute(tile, "_commons_allotment_epoch", source.add_integer(int64_t(epoch)));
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

void FarmOpening::ensure_operations(World& world, uint64_t turn) {
    append_actor_state(world);
    auto& source = world.source;
    for (const auto& plot : plots) {
        if (plot.tenure == "ENCLOSED") continue;
        Row region_object = world.regions.objects[plot.region];
        Row book = world.attribute(region_object, "farms");
        if (book == missing || source.is_null(book)) {
            book = world.new_dictionary();
            world.set_attribute(region_object, "farms", book);
        }
        Row entries = source.field(world.resolve(book), "items");
        double allocated = 0;
        std::unordered_set<uint64_t> existing_operators;
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            Row farm = source.child(source.child(entries, i), 1);
            if (source.string(world.dictionary(farm, "plot_id")) != plot.id) continue;
            Row area = world.dictionary(farm, "area");
            if (area != missing && !source.is_null(area)) allocated += source.numeric(area);
            existing_operators.insert(uint64_t(source.integer(world.dictionary(farm, "operator_id"))));
        }
        std::vector<Row> newcomers;
        for (Row position = world.regions.actor_offsets[plot.region];
             position < world.regions.actor_offsets[plot.region + 1]; ++position) {
            Row actor = world.regions.actor_roster[position];
            double elapsed = std::max(0.0, double(turn) - birth[actor]);
            double age = child[actor] ? elapsed : birth[actor] < 0 ? double(turn) - birth[actor]
                : (founding_age[actor] > 0 ? founding_age[actor] : 22) + elapsed;
            const uint64_t id = world.actors.ids[actor];
            const bool tenant = std::find(plot.tenants.begin(), plot.tenants.end(), id) != plot.tenants.end();
            if (human[actor] && !lord[actor] && age >= 14 && field_access[actor] > 0
                    && (assigned[actor] == plot.id || tenant) && !existing_operators.count(id))
                newcomers.push_back(actor);
        }
        const double vacant = std::max(0.0, areas[plot.region] * plot.fraction - allocated);
        if (newcomers.empty() || (vacant <= .001 && plot.tenure != "COMMONS")) continue;
        const double each = vacant / newcomers.size();
        for (Row actor : newcomers) {
            const std::string id = "farm:" + plot.id + ":" + std::to_string(world.actors.ids[actor]);
            Row farm = world.new_dictionary();
            world.dictionary_put(farm, "id", source.add_text(id));
            world.dictionary_put(farm, "plot_id", source.add_text(plot.id));
            world.dictionary_put(farm, "operator_id", source.add_integer(int64_t(world.actors.ids[actor])));
            world.dictionary_put(farm, "area", source.add_number(each));
            world.dictionary_put(farm, "food_milli", source.add_integer(0));
            world.dictionary_put(farm, "crop", source.add_null());
            world.dictionary_put(farm, "created_turn", source.add_integer(int64_t(turn)));
            world.dictionary_put(farm, "loss_remainder", source.add_number(0));
            world.dictionary_put(farm, "storage_capacity", source.add_number(each * 120.0 * 1.5));
            world.dictionary_put(farm, "work_history", world.new_dictionary());
            world.dictionary_put(farm, "harvest_total", source.add_number(0));
            world.dictionary_put(book, id, farm);
        }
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
        for (auto position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
            auto actor = world.regions.actor_roster[position];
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
