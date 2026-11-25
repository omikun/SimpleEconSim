#include "frontier_claims.hpp"
#include "forex_cycle.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace coc {
namespace {
double number(World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
std::string string_value(World& world, Row object, std::string_view name) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? std::string{} : std::string(world.source.string(value));
}
void append_set(World& world, Row set_ref, Row value) {
    if (set_ref == missing || world.source.is_null(set_ref)) return;
    Row items = world.source.field(world.resolve(set_ref), "items");
    const auto wanted = world.source.integer(value);
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i)
        if (world.source.integer(world.source.child(items, i)) == wanted) return;
    world.source.append_child(items, value);
}
void push_memory(World& world, Row actor, std::string_view key, double value) {
    Row memory = world.attribute(actor, "memory");
    if (memory == missing || world.source.is_null(memory)) {
        memory = world.new_dictionary();
        world.set_attribute(actor, "memory", memory);
    }
    Row values = world.dictionary_find(memory, key);
    if (values == missing || world.source.is_null(values)) {
        values = world.new_list({});
        world.dictionary_put(memory, key, values);
    }
    Row items = world.source.field(world.resolve(values), "items");
    world.source.append_child(items, world.source.add_number(value));
    while (world.source.nodes[items].count > 32) {
        std::vector<Row> kept;
        for (uint32_t i = 1; i < world.source.nodes[items].count; ++i)
            kept.push_back(world.source.child(items, i));
        world.source.replace_children(items, kept);
    }
}
Row make_event(World& world, const FrontierClaimEvent& result, uint64_t turn,
               double share, double settler_force = 0, double native_defense = 0) {
    Row event = world.new_dictionary();
    world.dictionary_put(event, "t", world.source.add_integer(int64_t(turn)));
    world.dictionary_put(event, "tile", world.source.add_text(result.tile));
    world.dictionary_put(event, "nation", world.source.add_text(result.nation));
    if (result.repelled) {
        char message[256];
        std::snprintf(message, sizeof(message),
            "FRONTIER DEFENSE: Customary inhabitants on %s repelled %s claim attempt! (Native Defense: %.1f vs Settler Force: %.1f)",
            result.tile.c_str(), result.nation.c_str(), native_defense, settler_force);
        world.dictionary_put(event, "event", world.source.add_text("FRONTIER_CLAIM_REPELLED"));
        world.dictionary_put(event, "message", world.source.add_text(message));
        world.dictionary_put(event, "settler_force", world.source.add_number(settler_force));
        world.dictionary_put(event, "native_defense", world.source.add_number(native_defense));
        world.dictionary_put(event, "wilderness_pop", world.source.add_integer(int64_t(result.population - result.origin_count)));
    } else {
        world.dictionary_put(event, "currency", world.source.add_text(""));
        world.dictionary_put(event, "homesteaders", world.source.add_integer(int64_t(result.origin_count)));
        world.dictionary_put(event, "pop", world.source.add_integer(int64_t(result.population)));
        world.dictionary_put(event, "origin_count", world.source.add_integer(int64_t(result.origin_count)));
        world.dictionary_put(event, "share", world.source.add_number(share));
        world.dictionary_put(event, "province", world.source.add_text(""));
        world.dictionary_put(event, "joined", world.source.add_boolean(result.joined));
    }
    world.dictionary_put(event, "origin_count", world.source.add_integer(int64_t(result.origin_count)));
    world.dictionary_put(event, "pop", world.source.add_integer(int64_t(result.population)));
    world.dictionary_put(event, "share", world.source.add_number(share));
    return event;
}
}

void FrontierClaims::append(World& world, Row list, Row value) {
    Row items = world.source.field(world.resolve(list), "items");
    world.source.append_child(items, value);
}

void FrontierClaims::connect_desks(World& world, Row region, Row neighbor, uint64_t turn) {
    Row desks = world.attribute(world.regions.objects[region], "forex_desks");
    Row other_desks = world.attribute(world.regions.objects[neighbor], "forex_desks");
    if (desks == missing || other_desks == missing) return;
    const auto other_name = world.regions.names[neighbor];
    const auto region_name = world.regions.names[region];
    if (world.dictionary_find(desks, other_name) != missing) return;
    Row home_currency = world.attribute(world.regions.objects[region], "home_currency");
    Row other_currency = world.attribute(world.regions.objects[neighbor], "home_currency");
    if (home_currency == missing || other_currency == missing || world.source.is_null(home_currency)
            || world.source.is_null(other_currency)) return;
    auto make_desk = [&](Row home, Row other, Row bank) {
        Row fields_ref = world.new_dictionary();
        Row fields = world.resolve(fields_ref);
        Row desk_template = missing;
        Row graph = world.source.field(world.source.field(world.source.root, "state"), "graph");
        Row object_table = world.source.field(graph, "objects");
        for (uint32_t i = 0; i < world.source.nodes[object_table].count; ++i) {
            Row object = world.source.child(object_table, i);
            Row type = world.source.find(object, "type");
            if (type != missing && world.source.string(type) == "forex.ForexDesk") {
                desk_template = object;
                break;
            }
        }
        if (desk_template == missing) throw std::runtime_error("Missing ForexDesk template");
        world.source.put(fields, "home", world.source.add_text(world.source.string(home)));
        world.source.put(fields, "other", world.source.add_text(world.source.string(other)));
        world.source.put(fields, "bank", bank == missing ? world.source.add_null() : world.reference(world.bank_objects.at(bank)));
        world.source.put(fields, "mid", world.source.add_number(1.0));
        world.source.put(fields, "spread", world.source.add_number(.02));
        world.source.put(fields, "target_reserves", world.source.add_number(2500.0));
        world.source.put(fields, "adj_speed", world.source.add_number(.05));
        world.source.put(fields, "band", world.field(desk_template, "band"));
        world.source.put(fields, "ppp_target", world.source.add_number(1.0));
        world.source.put(fields, "log", world.new_list({}));
        world.source.put(fields, "book", world.new_list({}));
        (void)turn; // Claims occur after turn zero, so Python creates empty books without reserve seeding.
        return world.new_instance("forex.ForexDesk", fields);
    };
    Row desk = make_desk(home_currency, other_currency, world.regions.banks[region]);
    Row partner = make_desk(other_currency, home_currency, world.regions.banks[neighbor]);
    world.dictionary_put(desks, other_name, desk);
    world.dictionary_put(other_desks, region_name, partner);
    Row destination = world.attribute(world.regions.objects[region], "destination_region");
    if (destination != missing && !world.source.is_null(destination)
            && world.resolve(destination) == world.regions.objects[neighbor])
        world.set_attribute(world.regions.objects[region], "forex", desk);
    destination = world.attribute(world.regions.objects[neighbor], "destination_region");
    if (destination != missing && !world.source.is_null(destination)
            && world.resolve(destination) == world.regions.objects[region])
        world.set_attribute(world.regions.objects[neighbor], "forex", partner);
}

void FrontierClaims::update_membership(World& world, Row region, Row nation_row, Row province_row) {
    Row tile = world.regions.objects[region];
    Row nation = world.nations.objects[nation_row];
    Row province = world.provinces.objects[province_row];
    Row institutions = world.field(province, "institutions");
    world.set_attribute(tile, "_institutions", institutions);
    world.set_attribute(tile, "province", world.reference(province));
    world.set_attribute(tile, "owner_nation", world.reference(nation));
    world.set_attribute(tile, "wilderness", world.source.add_boolean(false));
    world.set_attribute(tile, "wilderness_pop", world.source.add_integer(0));
    world.set_attribute(tile, "_seat_gov_agent", world.source.add_boolean(false));
    world.set_attribute(tile, "home_currency", world.source.add_text(world.nations.currencies[nation_row]));
    Row province_tiles = world.field(province, "tiles");
    append(world, province_tiles, world.reference(tile));
    Row nation_tiles = world.field(nation, "tiles");
    append(world, nation_tiles, world.reference(tile));
    Row national_government = world.field(nation, "government");
    Row national_regions = world.field(national_government, "regions");
    append(world, national_regions, world.reference(tile));
    world.set_attribute(national_government, "currency", world.source.add_text(world.nations.currencies[nation_row]));
    Row national_agent = world.resolve(world.field(national_government, "agent"));
    world.set_attribute(national_agent, "home_currency", world.source.add_text(world.nations.currencies[nation_row]));
    Row provincial_government = world.field(institutions, "gov");
    if (provincial_government != missing && !world.source.is_null(provincial_government)) {
        Row provincial_agent = world.resolve(world.field(world.resolve(provincial_government), "agent"));
        world.set_attribute(world.resolve(provincial_government), "currency",
                            world.source.add_text(world.nations.currencies[nation_row]));
        world.set_attribute(provincial_agent, "home_currency",
                            world.source.add_text(world.nations.currencies[nation_row]));
    }
    Row claims = world.attribute(tile, "claims");
    if (claims == missing || world.source.is_null(claims)) {
        claims = world.new_dictionary();
        world.set_attribute(tile, "claims", claims);
    }
    world.dictionary_put(claims, world.nations.names[nation_row], world.source.add_number(1.0));
    const Row bank_ref = world.field(institutions, "bank");
    const Row bank = bank_ref == missing || world.source.is_null(bank_ref) ? missing : world.resolve(bank_ref);
    auto bank_it = std::find(world.bank_objects.begin(), world.bank_objects.end(), bank);
    world.regions.banks[region] = bank_it == world.bank_objects.end()
        ? missing : Row(bank_it - world.bank_objects.begin());
    world.regions.home_currency_rows[region] = world.wallet_currency_row(world.nations.currencies[nation_row]);
    world.regions.wilderness[region] = 0;
    world.regions.nation_rows[region] = nation_row;
    world.regions.province_rows[region] = province_row;
    auto& tile_rows = world.provinces.tile_regions;
    auto position = world.provinces.tile_offsets[province_row + 1];
    tile_rows.insert(tile_rows.begin() + position, region);
    for (size_t i = province_row + 1; i < world.provinces.tile_offsets.size(); ++i)
        ++world.provinces.tile_offsets[i];
    if (province_row >= world.regions.turn_group_is_provincial.size()
            || !world.regions.turn_group_is_provincial[province_row]) return;
    auto& offsets = world.regions.turn_group_offsets;
    auto& turn_rows = world.regions.turn_group_regions;
    position = offsets[province_row + 1];
    // Wilderness tiles start in their own non-provincial schedule group.
    // Transfer the tile out before inserting it into the host province;
    // otherwise the rebuilt schedule samples it twice next turn.
    for (size_t group = 0; group < world.regions.turn_group_is_provincial.size(); ++group) {
        const auto first = turn_rows.begin() + offsets[group];
        const auto last = turn_rows.begin() + offsets[group + 1];
        auto found = std::find(first, last, region);
        if (found == last) continue;
        const auto removed_position = size_t(found - turn_rows.begin());
        turn_rows.erase(found);
        for (size_t i = group + 1; i < offsets.size(); ++i) --offsets[i];
        if (removed_position < position) --position;
        break;
    }
    turn_rows.insert(turn_rows.begin() + position, region);
    for (size_t i = province_row + 1; i < world.regions.turn_group_offsets.size(); ++i)
        ++world.regions.turn_group_offsets[i];
}

namespace {
void initialize_identity_factions(World& world, Row tile) {
    Row system = world.field(tile, "factions");
    Row current = system == missing || world.source.is_null(system)
        ? missing : world.field(system, "factions");
    if (current != missing) {
        Row entries = world.source.field(world.resolve(current), "items");
        if (entries != missing && world.source.nodes[entries].count) return;
    }
    const std::pair<std::string_view, std::string_view> identities[] = {
        {"Yoro", "ethnicity"}, {"Kest", "ethnicity"}, {"Veln", "ethnicity"}, {"Omar", "ethnicity"},
        {"Sol", "religion"}, {"Luna", "religion"}, {"Terra", "religion"},
        {"Conservative", "political"}, {"Liberal", "political"}, {"Populist", "political"},
        {"Gentry", "class"}, {"Peasantry", "class"}, {"Proletariat", "class"}, {"Bourgeoisie", "class"}
    };
    std::vector<std::pair<Row, Row>> factions;
    factions.reserve(std::size(identities));
    for (const auto& [name, kind] : identities) {
        Row fields_ref = world.new_dictionary();
        Row fields = world.resolve(fields_ref);
        world.source.put(fields, "name", world.source.add_text(name));
        world.source.put(fields, "kind", world.source.add_text(kind));
        world.source.put(fields, "membership", world.new_set({}));
        world.source.put(fields, "demands", world.new_list({}));
        world.source.put(fields, "grievances", world.new_dictionary());
        world.source.put(fields, "influence", world.source.add_number(.1));
        world.source.put(fields, "support", world.source.add_number(0));
        factions.emplace_back(world.source.add_text(name),
                              world.new_instance("macro.faction.Faction", fields));
    }
    Row new_factions = world.new_dictionary(factions);
    if (system == missing || world.source.is_null(system)) {
        Row fields_ref = world.new_dictionary();
        Row fields = world.resolve(fields_ref);
        world.source.put(fields, "factions", new_factions);
        world.set_attribute(tile, "factions", world.new_instance("macro.faction.FactionSystem", fields));
    } else {
        world.set_attribute(world.resolve(system), "factions", new_factions);
    }
}
}

std::vector<FrontierClaimEvent> FrontierClaims::apply(World& world, BankSettlement& banks,
                                                       Reproduction& reproduction, ActorOrder& order,
                                                       uint64_t turn) {
    std::vector<FrontierClaimEvent> events;
    if (!world.frontier_claims_enabled) return events;
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        if (!world.regions.wilderness[region] || world.regions.ocean[region]
                || world.regions.elevation[region] < 0) continue;
        std::vector<uint64_t> counts(world.nations.objects.size());
        uint64_t homesteaders = 0;
        const Row start = world.regions.actor_offsets[region], stop = world.regions.actor_offsets[region + 1];
        for (Row i = start; i < stop; ++i) {
            const Row actor = world.regions.actor_roster[i];
            if (!world.actors.alive[actor] || !world.actors.homesteader[actor]) continue;
            ++homesteaders;
            const Row origin = world.actors.origin_nation_rows[actor];
            if (origin != missing && origin < counts.size()) ++counts[origin];
        }
        const uint64_t native_population = uint64_t(std::max(0.0, world.regions.wilderness_population[region]));
        const uint64_t population = homesteaders + native_population;
        if (!population) continue;
        Row target_nation = missing;
        uint64_t origin_count = 0;
        for (Row nation = 0; nation < counts.size(); ++nation)
            if (counts[nation] > origin_count) { target_nation = nation; origin_count = counts[nation]; }
        if (target_nation == missing || origin_count * 2 <= population) continue;
        const std::string nation_name = world.nations.names[target_nation];
        double force = 0;
        for (Row i = start; i < stop; ++i) {
            const Row actor = world.regions.actor_roster[i];
            if (world.actors.alive[actor] && world.actors.homesteader[actor]
                    && world.actors.origin_nation_rows[actor] == target_nation)
                force += world.actors.military_xp[actor] * 2.5;
        }
        double defense = native_population * .75;
        for (uint32_t i = world.regions.neighbor_offsets[region];
             i < world.regions.neighbor_offsets[region + 1]; ++i) {
            Row neighbor = world.regions.neighbor_regions[i];
            if (world.regions.nation_rows[neighbor] != target_nation) continue;
            // Garrison support is read from the same graph roster as Python.
            Row units = world.attribute(world.regions.objects[neighbor], "military_units");
            if (units == missing || world.source.is_null(units)) continue;
            Row items = world.source.field(world.resolve(units), "items");
            for (uint32_t j = 0; j < world.source.nodes[items].count; ++j) {
                Row unit = world.resolve(world.source.child(items, j));
                if (string_value(world, unit, "nation_name") == nation_name)
                    force += .3 * number(world, unit, "strength");
            }
        }
        FrontierClaimEvent result{region, world.regions.names[region], nation_name,
                                   origin_count, population, false, false};
        const double share = double(origin_count) / population;
        Row nation = world.nations.objects[target_nation];
        Row claim_log = world.attribute(nation, "claim_log");
        if (claim_log == missing || world.source.is_null(claim_log)) {
            claim_log = world.new_list({});
            world.set_attribute(nation, "claim_log", claim_log);
        }
        if (native_population > 0 && force < defense) {
            result.repelled = true;
            for (Row i = start; i < stop; ++i) {
                const Row actor = world.regions.actor_roster[i];
                if (!world.actors.alive[actor] || !world.actors.homesteader[actor]
                        || world.actors.origin_nation_rows[actor] != target_nation) continue;
                push_memory(world, world.actors.objects[actor], "mem_casualties", .5);
                push_memory(world, world.actors.objects[actor], "mem_promises", .5);
            }
            append(world, claim_log, make_event(world, result, turn, share, force, defense));
            events.push_back(std::move(result));
            continue;
        }
        Row host = missing;
        size_t host_size = std::numeric_limits<size_t>::max();
        for (uint32_t i = world.regions.neighbor_offsets[region];
             i < world.regions.neighbor_offsets[region + 1]; ++i) {
            Row neighbor = world.regions.neighbor_regions[i];
            if (world.regions.nation_rows[neighbor] != target_nation) continue;
            const Row province_row = world.regions.province_rows[neighbor];
            if (province_row == missing) continue;
            const size_t size = world.provinces.tile_offsets[province_row + 1]
                - world.provinces.tile_offsets[province_row];
            if (size < 5 && size < host_size) {
                host = province_row;
                host_size = size;
            }
        }
        if (host == missing) continue; // Fresh province construction is a separate foundation sub-slice.
        const Row province = world.provinces.objects[host];
        const Row institution = world.field(province, "institutions");
        const std::string province_name = string_value(world, province, "name");
        update_membership(world, region, target_nation, host);
        Row tile = world.regions.objects[region];
        initialize_identity_factions(world, tile);
        const std::string currency = world.nations.currencies[target_nation];
        world.set_attribute(tile, "province_display", world.attribute(province, "display_name"));
        world.set_attribute(tile, "nation_display", world.attribute(nation, "display_name"));
        world.set_attribute(tile, "is_national_capital", world.source.add_boolean(false));
        world.set_attribute(tile, "is_provincial_capital", world.source.add_boolean(host_size == 0));
        world.set_attribute(tile, "display_name", world.attribute(tile, "city_name"));
        uint64_t displaced_count = 0;
        uint64_t refugee_count = 0;
        if (native_population > 0) {
            displaced_count = std::max<uint64_t>(1, native_population / 2);
            refugee_count = native_population - displaced_count;
            std::vector<Row> wilderness_neighbors;
            for (uint32_t i = world.regions.neighbor_offsets[region];
                 i < world.regions.neighbor_offsets[region + 1]; ++i) {
                const Row neighbor = world.regions.neighbor_regions[i];
                if (!world.regions.wilderness[neighbor] || world.regions.ocean[neighbor]
                        || world.regions.elevation[neighbor] < 0) continue;
                wilderness_neighbors.push_back(neighbor);
            }
            if (wilderness_neighbors.empty()) {
                displaced_count += refugee_count;
                refugee_count = 0;
            } else if (refugee_count > 0) {
                const uint64_t per_tile = refugee_count / wilderness_neighbors.size();
                const uint64_t remainder = refugee_count % wilderness_neighbors.size();
                for (size_t i = 0; i < wilderness_neighbors.size(); ++i) {
                    const Row neighbor = wilderness_neighbors[i];
                    const uint64_t added = per_tile + (i < remainder ? 1 : 0);
                    world.regions.wilderness_population[neighbor] += double(added);
                    world.set_attribute(world.regions.objects[neighbor], "wilderness_pop",
                        world.source.add_integer(int64_t(world.regions.wilderness_population[neighbor])));
                }
            }
            for (uint64_t i = 0; i < displaced_count; ++i)
                reproduction.create_displaced_resident(region, target_nation, turn, order);
        }
        for (Row i = start; i < stop; ++i) {
            const Row actor = world.regions.actor_roster[i];
            Row person = world.actors.objects[actor];
            if (person == world.resolve(world.field(world.resolve(world.field(institution, "gov")), "agent"))) continue;
            if (person == world.resolve(world.field(world.resolve(world.field(institution, "charity")), "agent"))) continue;
            world.actors.homesteader[actor] = 0;
            world.set_attribute(person, "is_homesteader", world.source.add_boolean(false));
            world.set_attribute(person, "homestead_since", world.source.add_null());
            world.set_attribute(person, "region", world.source.add_text(world.regions.names[region]));
            world.set_attribute(person, "_bank_ref", world.regions.banks[region] == missing
                ? world.source.add_null() : world.reference(world.bank_objects[world.regions.banks[region]]));
            world.set_attribute(person, "home_currency", world.source.add_text(currency));
            if (world.actors.origin_nation_rows[actor] == missing) {
                world.actors.origin_nation_rows[actor] = target_nation;
                world.set_attribute(person, "origin_nation", world.source.add_text(nation_name));
            }
            const Row currency_row = world.wallet_currency_row(currency);
            const double same_currency = world.wallet_balance_column(person, currency_row);
            if (same_currency > 0) {
                world.set_wallet_balance_column(person, currency_row, 0);
                world.change_actor_cash(actor, same_currency);
            }
            const Row government = world.resolve(world.field(institution, "gov"));
            if (government != missing) {
                Row citizens = world.attribute(government, "citizen_ids");
                append_set(world, citizens, world.source.add_integer(int64_t(world.actors.ids[actor])));
                // Birth policy and government resolution use this runtime
                // index after loading; keep it in sync with citizen_ids when
                // a homesteader becomes a citizen mid-simulation.
                world.register_citizen(government, world.actors.ids[actor]);
            }
            const double subscription = std::min(std::max(0.0, world.actors.cash[actor]), 10.0) * .05;
            if (subscription > 0 && world.regions.banks[region] != missing) {
                world.change_actor_cash(actor, -subscription);
                    banks.subscribe_capital(world.regions.banks[region], subscription);
            }
        }
        const Row government = world.resolve(world.field(institution, "gov"));
        const Row government_agent = world.resolve(world.field(government, "agent"));
        const Row charity = world.resolve(world.field(institution, "charity"));
        const Row charity_agent = world.resolve(world.field(charity, "agent"));
        result.joined = true;
        Row claim_event = make_event(world, result, turn, share);
        world.dictionary_put(claim_event, "currency", world.source.add_text(currency));
        world.dictionary_put(claim_event, "province", world.source.add_text(province_name));
        append(world, claim_log, claim_event);
        for (uint32_t i = world.regions.neighbor_offsets[region];
             i < world.regions.neighbor_offsets[region + 1]; ++i) {
            Row neighbor = world.regions.neighbor_regions[i];
            if (world.regions.wilderness[neighbor] || world.regions.nation_rows[neighbor] == missing) continue;
            connect_desks(world, region, neighbor, turn);
        }
        // Claims run after the turn's normal FX phase. Python immediately
        // converts non-trader foreign wallets after connecting these desks;
        // use the same settlement helper without running an FX market cycle.
        ForexCycle claim_fx(world, order);
        claim_fx.convert_claim_resident_wallets(tile, turn);
        (void)government_agent;
        (void)charity_agent;
        events.push_back(std::move(result));
    }
    return events;
}
}
