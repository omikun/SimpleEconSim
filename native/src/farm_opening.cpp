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
    Row id = world.commodity_id(name);
    if (id == missing) throw std::runtime_error("Unknown opening commodity");
    return id;
}
}
FarmOpening::FarmOpening(World& world) : food(commodity(world, "food")) {
    auto& source = world.source;
    std::unordered_map<std::string, size_t> plot_rows;
    for (Row row = 0; row < world.regions.objects.size(); ++row) {
        Row region = world.regions.objects[row];
        endowments.push_back({});
        saved.push_back(false);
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
    for (Row actor = 0; actor < world.actors.objects.size(); ++actor) {
        Row object = world.actors.objects[actor];
        human.push_back(world.flag(object, "alive") && !world.flag(object, "is_corporation") && !world.flag(object, "is_government"));
        assigned.push_back(text(world, object, "assigned_plot_id"));
        const bool unassigned_child = world.flag(object, "is_native_child")
            && world.actors.employers[actor] == missing
            && !world.actors.has_primary_livelihood[actor];
        profession.push_back(unassigned_child ? missing : world.actor_output(actor));
    }
}
void FarmOpening::append_actor_state(World& world) {
    auto& source = world.source;
    const size_t count = world.actors.ids.size();
    const size_t first = human.size();
    if (first >= count) return;
    human.resize(count);
    assigned.resize(count);
    profession.resize(count);
    field_access.resize(count, 0.0);
    for (Row actor = first; actor < count; ++actor) {
        Row object = world.actors.objects[actor];
        human[actor] = world.actors.alive[actor] && !world.flag(object, "is_corporation")
            && !world.flag(object, "is_government");
        assigned[actor] = text(world, object, "assigned_plot_id");

        Row output = world.actor_output(actor);
        if (output == missing) {
            Row livelihood = world.field(object, "primary_livelihood");
            output = livelihood == missing || source.is_null(livelihood) ? world.commodity_id("none")
                : commodity(world, source.string(source.field(livelihood, "name")));
        }
        profession[actor] = output;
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
        if (world.farms.region_rows[region].empty()) continue;
        Row law_node = world.attribute(tile, "inheritance_law");
        const std::string inheritance_law = (law_node != missing && !source.is_null(law_node))
            ? std::string(source.string(law_node)) : std::string("partible");
        constexpr double min_viable_farm_area = 0.08;
        const std::vector<Row> existing_farms = world.farms.region_rows[region];
        for (Row farm_row : existing_farms) {
            uint64_t operator_id = world.farms.operator_ids[farm_row];
            auto operator_row = actors.find(operator_id);
            // Python settles succession only in the dead owner's home region.
            // An absentee owner's estate does not reach back to farms left
            // behind in a source region after migration.
            if (operator_row != actors.end()
                    && world.actors.regions[operator_row->second] != region) continue;
            if (operator_row != actors.end() && world.actors.alive[operator_row->second]) continue;
            Row former = operator_row == actors.end()
                ? world.actor_object(operator_id)
                : world.actors.objects[operator_row->second];
            if (former == missing) continue;
            struct HeirInfo { Row object; uint64_t id; double birth_turn; };
            std::vector<HeirInfo> heirs;
            auto consider = [&](Row object) {
                Row actor_slot = world.actor_row(object);
                const bool is_alive = actor_slot != missing
                    ? world.actors.alive[actor_slot] != 0
                    : [&]() {
                        Row alive = world.field(object, "alive");
                        return alive != missing && source.nodes[alive].tag == 't';
                    }();
                if (!is_alive || world.flag(object, "is_corporation")) return;
                Row parent = world.attribute(object, "parent");
                if (parent == missing || source.is_null(parent) || world.resolve(parent) != former) return;
                double birth_turn = actor_slot == missing
                    ? source.numeric(world.field(object, "birth_round"))
                    : world.actors.birth_round[actor_slot];
                uint64_t candidate_id = actor_slot == missing
                    ? source.integer(world.field(object, "id"))
                    : world.actors.ids[actor_slot];
                heirs.push_back({object, candidate_id, birth_turn});
            };
            for (Row pos = world.regions.actor_offsets[region];
                 pos < world.regions.actor_offsets[region + 1]; ++pos)
                consider(world.actors.objects[world.regions.actor_roster[pos]]);
            for (Row child : order.pending_births(world, region)) consider(world.resolve(child));
            std::sort(heirs.begin(), heirs.end(), [](const HeirInfo& a, const HeirInfo& b) {
                return a.birth_turn != b.birth_turn ? a.birth_turn < b.birth_turn : a.id < b.id;
            });
            if (!heirs.empty()) {
                const double old_area = world.farms.area[farm_row];
                const double old_storage = world.farms.storage_capacity[farm_row];
                const int64_t total_food_milli = world.farms.food_milli[farm_row];
                const std::string plot_id = world.farms.plot_ids[farm_row];
                if (inheritance_law == "partible" && heirs.size() > 1
                        && old_area >= 2.0 * min_viable_farm_area) {
                    const size_t max_k = std::max<size_t>(1, size_t(std::floor(old_area / min_viable_farm_area)));
                    const size_t k = std::min(heirs.size(), max_k);
                    const double each_area = old_area / double(k);
                    const double each_storage = old_storage / double(k);
                    const int64_t each_food_milli = total_food_milli / int64_t(k);
                    const int64_t rem_food_milli = total_food_milli - each_food_milli * int64_t(k);
                    world.set_farm_operator(farm_row, heirs[0].id);
                    world.set_farm_employer(farm_row, true);
                    world.set_farm_number(farm_row, "area", each_area);
                    world.set_farm_number(farm_row, "storage_capacity", each_storage);
                    world.set_farm_food(farm_row, double(each_food_milli + rem_food_milli));
                    Row ap0 = world.attribute(heirs[0].object, "assigned_plot_id");
                    if (ap0 == missing || source.is_null(ap0))
                        world.set_attribute(heirs[0].object, "assigned_plot_id", source.add_text(plot_id));
                    {
                        Row hslot = world.actor_row(heirs[0].object);
                        if (hslot != missing && !world.has_actor_role(hslot, LordRole)
                                && !world.has_actor_role(hslot, TraderRole)
                                && !world.has_actor_role(hslot, CorporationRole)
                                && world.actors.employers[hslot] == missing
                                && world.actors.outputs[hslot] != food) {
                            world.actors.outputs[hslot] = food;
                            world.set_attribute(heirs[0].object, "output", world.commodity_value(food));
                            world.set_attribute(heirs[0].object, "primary_livelihood", world.commodity_value(food));
                            world.actors.has_primary_livelihood[hslot] = 1;
                            world.actors.primary_livelihood_dirty[hslot] = 1;
                        }
                    }
                    for (size_t hi = 1; hi < k; ++hi) {
                        Row ap = world.attribute(heirs[hi].object, "assigned_plot_id");
                        if (ap == missing || source.is_null(ap))
                            world.set_attribute(heirs[hi].object, "assigned_plot_id", source.add_text(plot_id));
                        Row existing_heir_farm = missing;
                        for (Row f : world.farms.region_rows[region]) {
                            if (world.farms.plot_ids[f] == plot_id && world.farms.operator_ids[f] == heirs[hi].id) {
                                existing_heir_farm = f;
                                break;
                            }
                        }
                        if (existing_heir_farm != missing) {
                            world.set_farm_number(existing_heir_farm, "area",
                                                  world.farms.area[existing_heir_farm] + each_area);
                            world.set_farm_number(existing_heir_farm, "storage_capacity",
                                                  world.farms.storage_capacity[existing_heir_farm] + each_storage);
                            world.set_farm_food(existing_heir_farm,
                                                double(world.farms.food_milli[existing_heir_farm] + each_food_milli));
                        } else {
                            const std::string new_id = "farm:" + plot_id + ":" + std::to_string(heirs[hi].id);
                            Row nf = world.create_farm_record(region, new_id, plot_id, heirs[hi].id,
                                                              each_area, turn, each_storage);
                            if (each_food_milli > 0)
                                world.set_farm_food(nf, double(each_food_milli));
                        }
                    }
                } else {
                    world.set_farm_operator(farm_row, heirs[0].id);
                    world.set_farm_employer(farm_row, true);
                    Row assigned_plot = world.attribute(heirs[0].object, "assigned_plot_id");
                    if (assigned_plot == missing || source.is_null(assigned_plot))
                        world.set_attribute(heirs[0].object, "assigned_plot_id", source.add_text(plot_id));
                    Row hslot = world.actor_row(heirs[0].object);
                    if (hslot != missing && !world.has_actor_role(hslot, LordRole)
                            && !world.has_actor_role(hslot, TraderRole)
                            && !world.has_actor_role(hslot, CorporationRole)
                            && world.actors.employers[hslot] == missing
                            && world.actors.outputs[hslot] != food) {
                        world.actors.outputs[hslot] = food;
                        world.set_attribute(heirs[0].object, "output", world.commodity_value(food));
                        world.set_attribute(heirs[0].object, "primary_livelihood", world.commodity_value(food));
                        world.actors.has_primary_livelihood[hslot] = 1;
                        world.actors.primary_livelihood_dirty[hslot] = 1;
                    }
                }
                continue;
            }
            uint64_t successor_id = UINT64_MAX;
            Row successor = missing;
            const std::string& plot_id = world.farms.plot_ids[farm_row];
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
            if (successor == missing) {
                // Reversion to commons: heirless, lordless dead farm frees its arable area
                // back to the plot so living homesteaders or neighboring farmers can cultivate it.
                if (world.farms.area[farm_row] > 0.0) {
                    world.set_farm_number(farm_row, "area", 0.0);
                    world.set_farm_number(farm_row, "storage_capacity", 0.0);
                }
                continue;
            }
            world.set_farm_operator(farm_row, successor_id);
            world.set_farm_employer(farm_row, true);
            Row assigned_plot = world.attribute(successor, "assigned_plot_id");
            if (assigned_plot == missing || source.is_null(assigned_plot))
                world.set_attribute(successor, "assigned_plot_id",
                                    source.add_text(world.farms.plot_ids[farm_row]));
        }

        uint64_t offset = world.regions.seasonal_phase_offset[region];
        uint64_t seasonal_turn = turn + offset;
        uint64_t epoch = seasonal_turn / 10;
        if (seasonal_turn % 10 >= 2) continue;
        Row prior_epoch = world.attribute(tile, "_commons_allotment_epoch");
        if (prior_epoch != missing && !source.is_null(prior_epoch)
                && source.integer(prior_epoch) == epoch) continue;

        for (const auto& plot : plots) {
            if (plot.region != region || (plot.tenure != "COMMONS" && plot.tenure != "ENCLOSED")) continue;
            struct Operation { Row farm; bool selected; };
            std::vector<Operation> operations;
            double storage_total = 0;
            size_t selected_count = 0;
            for (Row farm : world.farms.region_rows[region]) {
                if (world.farms.plot_ids[farm] != plot.id) continue;
                storage_total += world.farms.storage_capacity[farm];
                uint64_t operator_id = world.farms.operator_ids[farm];
                auto actor = actors.find(operator_id);
                bool selected = actor != actors.end() && world.actors.alive[actor->second]
                    && can_operate(world, actor->second, region, plot.id);
                operations.push_back({farm, selected});
                selected_count += selected;
            }
            const double count = double(std::max<size_t>(1, selected_count));
            const double area_each = world.regions.agricultural_area[region] * plot.fraction / count;
            const double storage_each = storage_total / count;
            for (const auto& operation : operations) {
                world.set_farm_number(operation.farm, "area", operation.selected ? area_each : 0);
                world.set_farm_number(operation.farm, "storage_capacity",
                                      operation.selected && selected_count ? storage_each : 0);
            }
        }
        world.set_attribute(tile, "_commons_allotment_epoch", source.add_integer(int64_t(epoch)));
    }
}
void FarmOpening::ensure_frontier_farms(World& world, Row region, uint64_t turn) {
    if (region >= world.regions.objects.size()) return;
    if (world.regions.wilderness[region]) return;
    double existing_area = 0.0;
    for (Row f : world.farms.region_rows[region]) existing_area += world.farms.area[f];
    if (existing_area > 0.001) return;
    double ag_area = world.regions.agricultural_area[region];
    const bool tech_en = world.flag(world.regions.objects[region], "era1_2_tech_enabled");
    if (ag_area <= 0.001) {
        if (!tech_en) return;
        // Seed arable frontier land on newly settled wilderness tiles (fixes 0-farm frontier famine traps)
        ag_area = 6.0;
        world.regions.agricultural_area[region] = ag_area;
        world.set_attribute(world.regions.objects[region], "agricultural_area", world.source.add_number(ag_area));
    }
    append_actor_state(world);
    std::vector<Row> adults;
    std::vector<Row> farmers;
    for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1]; ++pos) {
        Row actor = world.regions.actor_roster[pos];
        if (!world.actors.alive[actor]) continue;
        Row obj = world.actors.objects[actor];
        if (world.flag(obj, "is_corporation") || world.flag(obj, "is_government")) continue;
        if (actor < field_access.size() && field_access[actor] <= 0.0)
            field_access[actor] = 1.0;
        if (world.has_actor_role(actor, LordRole) || world.has_actor_role(actor, TraderRole)) continue;
        const double born = world.actors.birth_round[actor];
        const double elapsed = std::max(0.0, double(turn) - born);
        const double age = world.has_actor_role(actor, NativeChildRole) ? elapsed
            : born < 0 ? double(turn) - born : (world.actors.founding_age_offset[actor] > 0
                ? world.actors.founding_age_offset[actor] : 22) + elapsed;
        if (age < 14.0) continue;
        adults.push_back(actor);
        if (world.actors.outputs[actor] == food) farmers.push_back(actor);
    }
    if (adults.empty()) return;
    const size_t min_farmers = std::max<size_t>(1, adults.size() / 3);
    for (Row actor : adults) {
        if (farmers.size() >= min_farmers) break;
        if (world.actors.outputs[actor] == food) continue;
        Row obj = world.actors.objects[actor];
        world.actors.outputs[actor] = food;
        world.set_attribute(obj, "output", world.commodity_value(food));
        world.set_attribute(obj, "primary_livelihood", world.commodity_value(food));
        world.actors.has_primary_livelihood[actor] = 1;
        world.actors.primary_livelihood_dirty[actor] = 1;
        farmers.push_back(actor);
    }
    if (farmers.empty()) return;
    const std::string plot_id = world.regions.names[region] + "-frontier-commons";
    bool has_plot = false;
    for (const auto& p : plots) {
        if (p.region == region && p.id == plot_id) { has_plot = true; break; }
    }
    if (!has_plot) {
        Plot p;
        p.object = missing;
        p.region = region;
        p.id = plot_id;
        p.tenure = "COMMONS";
        p.fraction = 1.0;
        p.controller = 0;
        for (Row a : adults) p.tenants.push_back(world.actors.ids[a]);
        plots.push_back(std::move(p));
    }
    const double each_area = ag_area / double(farmers.size());
    const double each_storage = each_area * 120.0 * 1.5;
    for (Row actor : farmers) {
        const uint64_t aid = world.actors.ids[actor];
        Row existing = missing;
        for (Row f : world.farms.region_rows[region]) {
            if (world.farms.plot_ids[f] == plot_id && world.farms.operator_ids[f] == aid) {
                existing = f;
                break;
            }
        }
        if (existing != missing) {
            world.set_farm_number(existing, "area", each_area);
            world.set_farm_number(existing, "storage_capacity", each_storage);
        } else {
            const std::string fid = "farm:" + plot_id + ":" + std::to_string(aid);
            Row new_f = world.create_farm_record(region, fid, plot_id, aid, each_area, turn, each_storage);
            if (tech_en && new_f != missing && world.farms.food_milli[new_f] < 3000) {
                world.set_farm_food(new_f, 3000.0);
            }
        }
        world.set_attribute(world.actors.objects[actor], "assigned_plot_id", world.source.add_text(plot_id));
    }
}

bool FarmOpening::can_operate(const World& world, Row actor, Row region, std::string_view id) const {
    std::string context = "actor state";
    try {
    if (actor >= world.actors.ids.size()) return false;
    bool controlled = false;
    bool is_frontier_commons = false;
    for (const auto& plot : plots) if (plot.region == region && plot.id == id) {
        controlled = plot.tenure == "ENCLOSED" && plot.controller == world.actors.ids[actor];
        is_frontier_commons = (plot.tenure == "COMMONS" && plot.object == missing);
        break;
    }
    if (controlled) return true;
    Row object = world.actors.objects[actor];
    if (world.flag(object, "is_native_child")) {
        context = "child livelihood";
        if (!world.actors.has_primary_livelihood[actor]) return false;
    }
    return world.actor_output(actor) == food && (is_frontier_commons || field_access[actor] > 0);
    } catch (const std::exception& error) {
        throw std::runtime_error(context + ": " + error.what());
    }
}

void FarmOpening::ensure_operations(World& world, uint64_t turn) {
    append_actor_state(world);
    for (const auto& plot : plots) {
        if (plot.tenure == "ENCLOSED") continue;
        double allocated = 0;
        std::unordered_set<uint64_t> existing_operators;
        for (Row farm : world.farms.region_rows[plot.region]) {
            if (world.farms.plot_ids[farm] != plot.id) continue;
            allocated += world.farms.area[farm];
            existing_operators.insert(world.farms.operator_ids[farm]);
        }
        std::vector<Row> newcomers;
        for (Row position = world.regions.actor_offsets[plot.region];
             position < world.regions.actor_offsets[plot.region + 1]; ++position) {
            Row actor = world.regions.actor_roster[position];
            const double born = world.actors.birth_round[actor];
            double elapsed = std::max(0.0, double(turn) - born);
            double age = world.has_actor_role(actor, NativeChildRole) ? elapsed : born < 0 ? double(turn) - born
                : (world.actors.founding_age_offset[actor] > 0 ? world.actors.founding_age_offset[actor] : 22) + elapsed;
            const uint64_t id = world.actors.ids[actor];
            const bool tenant = std::find(plot.tenants.begin(), plot.tenants.end(), id) != plot.tenants.end();
            if (human[actor] && !world.has_actor_role(actor, LordRole) && age >= 14 && field_access[actor] > 0
                    && (assigned[actor] == plot.id || tenant) && !existing_operators.count(id))
                newcomers.push_back(actor);
        }
        const double vacant = std::max(0.0, world.regions.agricultural_area[plot.region] * plot.fraction - allocated);
        if (newcomers.empty() || (vacant <= .001 && plot.tenure != "COMMONS")) continue;
        const double each = vacant / newcomers.size();
        for (Row actor : newcomers) {
            const std::string id = "farm:" + plot.id + ":" + std::to_string(world.actors.ids[actor]);
            world.create_farm_record(plot.region, id, plot.id, world.actors.ids[actor],
                                     each, turn, each * 120.0 * 1.5);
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
        if (!world.regions.food_economy_v2[region] && world.regions.food_opening_balanced[region] && human[actor])
            world.actors.inventory[world.actors.inventory_offsets[actor] + food] = 0;
    }
    for (const auto& plot : plots) {
        if (world.regions.food_economy_v2[plot.region]) continue;
        std::vector<Row> candidates;
        auto region = plot.region;
        for (auto position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
            auto actor = world.regions.actor_roster[position];
            const double born = world.actors.birth_round[actor];
            double elapsed = std::max(0.0, turn - born);
            double age = world.has_actor_role(actor, NativeChildRole) ? elapsed
                : born < 0 ? turn - born : (world.actors.founding_age_offset[actor] > 0
                    ? world.actors.founding_age_offset[actor] : 22) + elapsed;
            bool tenant = std::find(plot.tenants.begin(), plot.tenants.end(), world.actors.ids[actor]) != plot.tenants.end();
            if (human[actor] && !world.has_actor_role(actor, LordRole) && age >= 14 && field_access[actor] > 0
                    && plot.tenure != "ENCLOSED" && (assigned[actor] == plot.id || tenant)) candidates.push_back(actor);
            else if (plot.tenure == "ENCLOSED" && world.actors.alive[actor] && world.actors.ids[actor] == plot.controller) candidates.push_back(actor);
        }
        std::sort(candidates.begin(), candidates.end(), [&](Row a, Row b) { return world.actors.ids[a] < world.actors.ids[b]; });
        auto growers = std::count_if(candidates.begin(), candidates.end(), [&](Row actor) {
            return profession[actor] == food || (plot.tenure == "ENCLOSED" && world.actors.ids[actor] == plot.controller);
        });
        double each = world.regions.agricultural_area[region] * plot.fraction / std::max<size_t>(1, candidates.size());
        double growing_area = plot.tenure == "COMMONS" || plot.tenure == "ENCLOSED"
                            ? world.regions.agricultural_area[region] * plot.fraction / std::max<int64_t>(1, growers) : each;
        double water = std::clamp(allocation.allocation(region, plot.id), 0.25, 1.25);
        double anomaly = 0.5 * std::sin(2 * std::acos(-1.0) * ((turn % 80) / 80.0));
        double climate = anomaly > 0.15 ? std::max(1.0, 1 + anomaly * 0.5) : anomaly < -0.15 ? std::max(0.65, 1 + anomaly * 0.70) : 1;
        char digits[64]; std::snprintf(digits, sizeof(digits), "%.3f", climate); climate = std::strtod(digits, nullptr);
        for (Row actor : candidates) {
            bool operates = profession[actor] == food || (plot.tenure == "ENCLOSED" && world.actors.ids[actor] == plot.controller);
            double area = (plot.tenure == "COMMONS" || plot.tenure == "ENCLOSED") ? (operates ? growing_area : 0) : each;
            Farm farm{region, actor, plot.id, area, area * 120.0 * 1.5, 0, 0};
            if (world.regions.food_opening_balanced[region] && operates) {
                double soil = std::max(0.0, world.regions.soil_fertility[region]);
                double pollution = std::max(0.4, 1 - std::max(0.0, world.regions.pollution_water[region] - 10) * 0.01);
                double factor = world.regions.food_terrain[region] * soil * water
                    * world.regions.scenario_food_yield_modifier[region] * climate * pollution;
                double gross = area * world.regions.crop_yield_per_area[region] * factor;
                double kept = std::min(gross, area * 6.0);
                farm.seed = std::min(milli(kept), milli(gross));
                auto available = std::max<int64_t>(0, milli(gross) - farm.seed);
                auto withdrawn = std::min<int64_t>(milli(std::max(0.0, gross - kept)), available);
                farm.grain = milli(gross) - withdrawn;
                world.actors.inventory[world.actors.inventory_offsets[actor] + food] += withdrawn / 1000.0;
                endowments[region].harvest += milli(gross) / 1000.0;
                endowments[region].seed += farm.seed / 1000.0;
            } else if (!world.regions.food_opening_balanced[region] && profession[actor] == food) {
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
        if (!world.regions.food_economy_v2[region] && world.regions.food_opening_balanced[region]
            && human[actor] && profession[actor] != food) {
            double need = world.actors.calorie_need_kcal[actor];
            double pantry = std::max(1.0, std::ceil(need / 500)) * 2;
            world.actors.inventory[world.actors.inventory_offsets[actor] + food] += pantry;
            endowments[region].pantry += pantry;
        }
    }
    std::vector<OrderedArithmetic> area_sum(endowments.size()), cycle_sum(endowments.size()), bridge_sum(endowments.size());
    for (const auto& farm : farms) {
        area_sum[farm.region].add(farm.area, true);
        cycle_sum[farm.region].add(std::max(0.0, farm.area
            * (world.regions.crop_yield_per_area[farm.region] - 6)), true);
    }
    auto prepared = commodity(world, "prepared_food");
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        if (!human[actor]) continue;
        Row region = world.actors.regions[actor];
        double need = world.actors.calorie_need_kcal[actor];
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
