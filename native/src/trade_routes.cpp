#include "trade_routes.hpp"
#include "economic_ledger.hpp"
#include "institution_food.hpp"
#include "market_results.hpp"
#include "market_concessions.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace coc {
namespace {
Row items(World& world, Row value) {
    if (value == missing || world.source.is_null(value)) return missing;
    if (world.source.nodes[value].tag == 'l') return value;
    Row object = world.resolve(value);
    Row type = world.source.find(object, "type");
    try { return world.source.field(object, "items"); }
    catch (const std::exception& error) {
        throw std::runtime_error("Route list binding row " + std::to_string(value) +
            " resolves to tag " + world.source.nodes[object].tag + " type " +
            std::string(type == missing ? "?" : world.source.string(type)) + ": " + error.what());
    }
}
Row field_or_attribute(const World& world, Row object, std::string_view name) {
    if (object == missing || world.source.is_null(object)) return missing;
    object = world.resolve(object);
    if (world.source.nodes[object].tag != 'o') return missing;
    Row direct = world.source.find(object, name);
    if (direct != missing) return direct;
    if (world.source.find(object, "fields") != missing) return world.attribute(object, name);
    Row type = world.source.find(object, "type");
    if (type != missing && world.source.string(type) == "builtins.dict")
        return world.dictionary_find(object, name);
    return missing;
}
double numeric_or(const World& world, Row object, std::string_view name, double fallback) {
    Row value = field_or_attribute(world, object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
std::string_view text_or_empty(const World& world, Row value) {
    return value == missing || world.source.is_null(value) ? std::string_view{} :
           world.source.string(value);
}
bool contains_text(const World& world, Row list, std::string_view wanted) {
    if (list == missing) return false;
    for (uint32_t i = 0; i < world.source.nodes[list].count; ++i)
        if (world.source.string(world.source.child(list, i)) == wanted) return true;
    return false;
}
Row good_property(const World& world, Row good, std::string_view key) {
    if (good == missing || world.source.is_null(good)) return missing;
    Row object = world.resolve(good);
    if (world.source.nodes[object].tag != 'o') return missing;
    Row value = world.source.find(object, key);
    if (value != missing) return value;
    Row fields = world.source.find(object, "fields");
    return fields == missing ? missing : world.source.find(fields, key);
}
}

double route_edge_friction(const World& world, Row source, Row destination, Row route) {
    Row explicit_multiplier = field_or_attribute(world, route, "edge_friction_multiplier");
    if (explicit_multiplier != missing && !world.source.is_null(explicit_multiplier))
        return world.source.numeric(explicit_multiplier);
    explicit_multiplier = field_or_attribute(world, route, "friction");
    if (explicit_multiplier != missing && !world.source.is_null(explicit_multiplier))
        return world.source.numeric(explicit_multiplier);
    const double source_height = numeric_or(world, source, "elevation", 0);
    const double destination_height = numeric_or(world, destination, "elevation", 0);
    const double delta = std::abs(source_height - destination_height);
    const bool source_ocean = source_height < 0 || world.flag(source, "is_ocean");
    const bool destination_ocean = destination_height < 0 || world.flag(destination, "is_ocean");
    if (source_ocean || destination_ocean) return source_ocean && destination_ocean ? .5 : .8;
    const bool road = world.flag(route, "has_road") || world.flag(route, "is_road_built");
    const bool pass = world.flag(route, "has_mountain_pass") || world.flag(route, "mountain_pass_built");
    if (delta >= .4 && !pass && !road) return std::numeric_limits<double>::infinity();
    if (source_height >= .68 && destination_height >= .68) {
        const double average = (source_height + destination_height) / 2;
        if (average < .74 || delta > .08 || pass) return pass ? 1.8 : 2.4;
        return std::numeric_limits<double>::infinity();
    }
    const bool source_river = world.flag(source, "is_river_corridor");
    const bool destination_river = world.flag(destination, "is_river_corridor");
    const bool river = (source_river && destination_river) ||
        (delta >= .04 && (source_height > .06 || destination_height > .06) &&
         (source_height < .78 || destination_height < .78));
    if (river) return source_height > destination_height ? .4 : .85;
    const double maximum = std::max(source_height, destination_height);
    double friction = maximum >= .48 ? 1.6 : maximum >= .24 ? 1.3 : 1.0;
    if (road) friction = std::max(.5, friction * .6);
    return friction;
}

TradeRoutes::TradeRoutes(World& state, Funds& accounts, InstitutionFood& public_food, const ActorOrder& order)
    : world(state), funds(accounts), institutions(public_food), actor_order(order) {
    Row list = world.source.field(world.source.root, "goods");
    Row values = world.source.nodes[list].tag == 'l' ? list : items(world, list);
    for (uint32_t i = 0; i < world.source.nodes[values].count; ++i) {
        Row good = world.resolve(world.source.child(values, i));
        goods.push_back(good);
    }
    try { collect_routes(); }
    catch (const std::exception& error) {
        throw std::runtime_error("Native route indexing failed: " + std::string(error.what()));
    }
    for (Row route : routes) {
        Row transit = items(world, field_or_attribute(world, route, "in_transit"));
        if (transit == missing) continue;
        for (uint32_t i = 0; i < world.source.nodes[transit].count; ++i) {
            Row parts = items(world, world.source.child(transit, i));
            if (parts == missing || world.source.nodes[parts].count < 3)
                throw std::runtime_error("Malformed route shipment inventory");
            Row trader = world.resolve(world.source.child(parts, 0));
            Row good = world.resolve(world.source.child(parts, 1));
            Row commodity = good_property(world, good, "value") != missing ? good :
                good_named(text_or_empty(world, good_property(world, good, "name")));
            if (commodity == missing) throw std::runtime_error("Unknown route shipment commodity");
            uint32_t good_index = world.source.integer(good_property(world, commodity, "value"));
            world.change_transit_inventory(trader, good_index, world.source.numeric(world.source.child(parts, 2)));
        }
    }
}

Row TradeRoutes::good_named(std::string_view name) const {
    for (Row good : goods) {
        if (text_or_empty(world, good_property(world, good, "name")) == name) return good;
    }
    return missing;
}

Row TradeRoutes::shipment_good(Row good) {
    auto [item, inserted] = shipment_goods.try_emplace(good, missing);
    if (inserted) {
        item->second = world.source.add_collection('o', {});
        world.source.put(item->second, "enum", world.source.add_text("goods.Goods"));
        world.source.put(item->second, "name", good_property(world, good, "name"));
    }
    return item->second;
}

Row TradeRoutes::good_object(Row region, std::string_view name) const {
    Row recipes = items(world, field_or_attribute(world, region, "recipes"));
    if (recipes == missing) return missing;
    for (uint32_t i = 0; i < world.source.nodes[recipes].count; ++i) {
        Row pair = world.source.child(recipes, i);
        Row good = world.resolve(world.source.child(pair, 0));
        if (text_or_empty(world, good_property(world, good, "name")) == name) return good;
    }
    return missing;
}

double TradeRoutes::edge_friction(Row source, Row destination, Row route) const {
    return route_edge_friction(world, source, destination, route);
}

Row TradeRoutes::recipe_named(Row region, std::string_view name) const {
    Row recipes = items(world, field_or_attribute(world, region, "recipes"));
    if (recipes == missing) return missing;
    for (uint32_t i = 0; i < world.source.nodes[recipes].count; ++i) {
        Row pair = world.source.child(recipes, i);
        Row key = world.resolve(world.source.child(pair, 0));
        if (text_or_empty(world, good_property(world, key, "name")) == name)
            return world.source.child(pair, 1);
    }
    return missing;
}

Row TradeRoutes::route_to(Row region, Row destination) const {
    Row route = indexed_route(region, destination);
    if (route != missing) return route;
    Row name = world.attribute(destination, "name");
    Row routes_map = field_or_attribute(world, region, "routes");
    route = routes_map == missing || world.source.is_null(routes_map) ? missing :
        world.dictionary_find(routes_map, text_or_empty(world, name));
    if (route != missing && !world.source.is_null(route)) return world.resolve(route);
    route = field_or_attribute(world, region, "route");
    return route == missing || world.source.is_null(route) ? missing : world.resolve(route);
}

Row TradeRoutes::indexed_route(Row region, Row destination) const {
    auto source_row = region_by_object.find(world.resolve(region));
    auto destination_row = region_by_object.find(world.resolve(destination));
    if (source_row == region_by_object.end() || destination_row == region_by_object.end()) return missing;
    const uint64_t key = (uint64_t(source_row->second) << 32) | destination_row->second;
    auto found = route_by_pair.find(key);
    return found == route_by_pair.end() ? missing : found->second;
}

int64_t TradeRoutes::funded_input_demand(Row region, std::string_view good, uint32_t commodity, double price) const {
    Row destination = world.regions.objects[region];
    int64_t requested = 0;
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        Row producer = world.actors.objects[actor];
        if (!world.actors.alive[actor] || !world.flag(producer, "is_corporation")) continue;
        Row recipe = recipe_named(destination, world.actor_output_name(actor));
        if (recipe == missing ||
            text_or_empty(world, good_property(world, field_or_attribute(world, recipe, "input"), "name")) != good)
            continue;
        double target = numeric_or(world, recipe, "numInput", 0) * 2 *
            (1 + world.employee_count(actor));
        double stock = world.actors.inventory[world.actors.inventory_offsets[actor] + commodity];
        double shortfall = std::max(0.0, target - stock);
        double affordable = std::max(0.0, world.actors.cash[actor]) / std::max(.05, price);
        requested += static_cast<int64_t>(std::min(shortfall, affordable));
    }
    return requested;
}

int TradeRoutes::max_trade_hops_for(Row region_index) const {
    Row region = world.regions.objects.at(region_index);
    int hops = int(numeric_or(world, region, "max_trade_hops", 1.0));
    Row nat_ref = field_or_attribute(world, region, "owner_nation");
    if (nat_ref != missing && !world.source.is_null(nat_ref)) {
        Row nat = world.resolve(nat_ref);
        Row techs = world.attribute(nat, "unlocked_techs");
        if (techs != missing && !world.source.is_null(techs)) {
            Row tobj = world.resolve(techs);
            Row titems = world.source.find(tobj, "items");
            if (titems != missing) {
                for (uint32_t k = 0; k < world.source.nodes[titems].count; ++k) {
                    Row tn = world.resolve(world.source.child(titems, k));
                    if (world.source.nodes[tn].tag != 's') continue;
                    auto ts = world.source.string(tn);
                    if (ts == "railroads" || ts == "steam_transport") hops = std::max(hops, 5);
                    else if (ts == "canals" || ts == "paved_roads" || ts == "turnpikes") hops = std::max(hops, 3);
                }
            }
        }
    }
    return std::max(1, hops);
}

double TradeRoutes::currency_fx_rate(Row source, Row destination) const {
    const auto dest_name = text_or_empty(world, world.attribute(destination, "name"));
    Row desks = field_or_attribute(world, source, "forex_desks");
    Row desk = (desks == missing || world.source.is_null(desks)) ? missing
        : world.dictionary_find(desks, dest_name);
    const auto src_cur = text_or_empty(world, field_or_attribute(world, source, "home_currency"));
    const auto dst_cur = text_or_empty(world, field_or_attribute(world, destination, "home_currency"));
    if (desk == missing || world.source.is_null(desk)) {
        if (!src_cur.empty() && src_cur == dst_cur) return 1.0;
        if (desks != missing && !world.source.is_null(desks) && !dst_cur.empty()) {
            Row pairs = world.source.field(world.resolve(desks), "items");
            for (uint32_t k = 0; k < world.source.nodes[pairs].count; ++k) {
                Row d = world.resolve(world.source.child(world.source.child(pairs, k), 1));
                if (text_or_empty(world, field_or_attribute(world, d, "other")) == dst_cur) { desk = d; break; }
            }
        }
    }
    if (desk == missing || world.source.is_null(desk)) {
        Row legacy = field_or_attribute(world, source, "forex");
        if (legacy != missing && !world.source.is_null(legacy)
                && text_or_empty(world, field_or_attribute(world, legacy, "other")) == dst_cur)
            desk = world.resolve(legacy);
    }
    if (desk == missing || world.source.is_null(desk)) return 0.0;
    return numeric_or(world, desk, "mid", 1.0) * (1.0 - numeric_or(world, desk, "spread", .02) / 2.0);
}

Row TradeRoutes::shortest_next_hop(Row from_index, Row to_index, int max_hops) const {
    if (from_index == to_index || from_index >= world.regions.objects.size()
            || to_index >= world.regions.objects.size()) return missing;
    Row direct = route_to(world.regions.objects[from_index], world.regions.objects[to_index]);
    if (direct != missing) return world.regions.objects[to_index];
    if (max_hops <= 1) return missing;
    struct Node { Row idx; Row first_hop; int dist; };
    std::queue<Node> q;
    std::vector<uint8_t> visited(world.regions.objects.size(), 0);
    visited[from_index] = 1;
    const uint32_t nb0 = world.regions.neighbor_offsets[from_index];
    const uint32_t nb1 = world.regions.neighbor_offsets[from_index + 1];
    for (uint32_t ni = nb0; ni < nb1; ++ni) {
        Row nbr = world.regions.neighbor_regions[ni];
        if (nbr >= world.regions.objects.size() || visited[nbr] || world.regions.wilderness[nbr]) continue;
        Row r = route_to(world.regions.objects[from_index], world.regions.objects[nbr]);
        if (r == missing || !std::isfinite(edge_friction(world.regions.objects[from_index], world.regions.objects[nbr], r))) continue;
        visited[nbr] = 1;
        if (nbr == to_index) return world.regions.objects[nbr];
        q.push({nbr, nbr, 1});
    }
    while (!q.empty()) {
        auto cur = q.front();
        q.pop();
        if (cur.dist >= max_hops) continue;
        const uint32_t c0 = world.regions.neighbor_offsets[cur.idx];
        const uint32_t c1 = world.regions.neighbor_offsets[cur.idx + 1];
        for (uint32_t ni = c0; ni < c1; ++ni) {
            Row nbr = world.regions.neighbor_regions[ni];
            if (nbr >= world.regions.objects.size() || visited[nbr] || world.regions.wilderness[nbr]) continue;
            Row r = route_to(world.regions.objects[cur.idx], world.regions.objects[nbr]);
            if (r == missing || !std::isfinite(edge_friction(world.regions.objects[cur.idx], world.regions.objects[nbr], r))) continue;
            visited[nbr] = 1;
            if (nbr == to_index) return world.regions.objects[cur.first_hop];
            q.push({nbr, cur.first_hop, cur.dist + 1});
        }
    }
    return missing;
}

void TradeRoutes::repoint_traders(Row source_index) {
    Row source = world.regions.objects[source_index];
    Row neighbors = field_or_attribute(world, source, "neighbors");
    if (neighbors == missing || world.source.is_null(neighbors)) return;
    Row neighbor_names = world.source.field(world.resolve(neighbors), "insertion_keys");
    if (!world.source.nodes[neighbor_names].count) return;

    const auto& traders = actor_order.traders_by_region[source_index];
    if (traders.empty()) return;

    Row routes_map = field_or_attribute(world, source, "routes");
    if (routes_map == missing || world.source.is_null(routes_map)) return;
    Row desk_map = field_or_attribute(world, source, "forex_desks");
    Row transport = recipe_named(source, "transport");
    double freight_base = numeric_or(world, transport, "price", 0) /
        std::max(1.0, numeric_or(world, transport, "capacity", 10));
    double required_margin = numeric_or(world, source, "IMPORT_MARGIN_MIN", .05);
    struct RouteCandidate {
        double score;
        size_t order;
        Row destination;
        Row good;
        uint32_t good_id;
        double local_price;
        double net_edge;
        double base_maxinv;
    };
    std::vector<RouteCandidate> candidates;
    double best_score = 0;
    bool any_local_supply = false;
    std::vector<double> local_supply_qty(32, 0.0);
    {
        const Row abeg = world.regions.actor_offsets[source_index];
        const Row aend = world.regions.actor_offsets[source_index + 1];
        for (Row pos = abeg; pos < aend; ++pos) {
            const Row a = world.regions.actor_roster[pos];
            if (!world.actors.alive[a] || world.has_actor_role(a, TraderRole)) continue;
            const Row ibeg = world.actors.inventory_offsets[a];
            const Row iend = world.actors.inventory_offsets[a + 1];
            const size_t n = size_t(iend - ibeg);
            if (n > local_supply_qty.size()) local_supply_qty.resize(n, 0.0);
            for (size_t k = 0; k < n; ++k) {
                const double q = world.actors.inventory[ibeg + k];
                if (q > 0.0) {
                    local_supply_qty[k] += q;
                    any_local_supply = true;
                }
            }
        }
    }
    const int max_hops = max_trade_hops_for(source_index);
    struct DestScan {
        Row object;
        Row index;
        int hops;
        double total_friction;
        double fx_rate;
    };
    std::vector<DestScan> dest_scans;
    if (max_hops <= 1) {
        // Legacy 1-hop path: preserves exact neighbor insertion order & T12 parity
        for (uint32_t i = 0; i < world.source.nodes[neighbor_names].count; ++i) {
            const auto destination_name = text_or_empty(world, world.source.child(neighbor_names, i));
            Row destination_ref = world.dictionary_find(neighbors, destination_name);
            if (destination_ref == missing || world.source.is_null(destination_ref)) continue;
            Row destination = world.resolve(destination_ref);
            auto dest_index = region_by_object.find(destination);
            if (dest_index == region_by_object.end()) continue;
            Row route = indexed_route(source, destination);
            if (route == missing) {
                Row route_ref = world.dictionary_find(routes_map, destination_name);
                if (route_ref == missing || world.source.is_null(route_ref)) continue;
                route = world.resolve(route_ref);
            }
            double friction = edge_friction(source, destination, route);
            if (!std::isfinite(friction)) continue;
            Row desk = desk_map == missing || world.source.is_null(desk_map) ? missing :
                world.dictionary_find(desk_map, destination_name);
            const double fx_rate = desk == missing ? 1 : numeric_or(world, desk, "mid", 1) *
                (1 - numeric_or(world, desk, "spread", .02) / 2);
            dest_scans.push_back({destination, dest_index->second, 1, friction, fx_rate});
        }
    } else {
        // Stage M1: Bounded-radius multi-hop BFS price discovery (1..max_hops)
        struct BfsNode { Row idx; int hops; double fric; };
        std::queue<BfsNode> q;
        std::vector<uint8_t> visited(world.regions.objects.size(), 0);
        visited[source_index] = 1;
        q.push({source_index, 0, 0.0});
        while (!q.empty()) {
            auto cur = q.front();
            q.pop();
            if (cur.hops >= max_hops) continue;
            Row cur_obj = world.regions.objects[cur.idx];
            const uint32_t nb0 = world.regions.neighbor_offsets[cur.idx];
            const uint32_t nb1 = world.regions.neighbor_offsets[cur.idx + 1];
            for (uint32_t ni = nb0; ni < nb1; ++ni) {
                Row nbr = world.regions.neighbor_regions[ni];
                if (nbr >= world.regions.objects.size() || visited[nbr] || world.regions.wilderness[nbr]) continue;
                Row nbr_obj = world.regions.objects[nbr];
                Row route = route_to(cur_obj, nbr_obj);
                if (route == missing) continue;
                double ef = edge_friction(cur_obj, nbr_obj, route);
                if (!std::isfinite(ef)) continue;
                visited[nbr] = 1;
                const int nhops = cur.hops + 1;
                const double nfric = cur.fric + ef;
                const double fx = currency_fx_rate(source, nbr_obj);
                if (fx > 0.0) {
                    dest_scans.push_back({nbr_obj, nbr, nhops, nfric, fx});
                }
                q.push({nbr, nhops, nfric});
            }
        }
    }
    for (const auto& ds : dest_scans) {
        Row destination = ds.object;
        const double freight = freight_base * std::max(.2, ds.total_friction);
        const double fx_rate = ds.fx_rate;
        Row gov = field_or_attribute(world, destination, "gov");
        if (gov == missing) {
            Row institutions = field_or_attribute(world, destination, "_institutions");
            gov = field_or_attribute(world, institutions, "gov");
        }
        const bool has_government = gov != missing && !world.source.is_null(gov);
        double fee = has_government ? .95 : 1;
        if (has_government && world.flag(gov, "trader_recycling_enabled"))
            fee *= 1 - std::clamp(numeric_or(world, gov, "trader_recycling_rate", 0), 0.0, 1.0);
        const auto source_currency = text_or_empty(world,
            field_or_attribute(world, source, "home_currency"));
        const auto destination_currency = text_or_empty(world,
            field_or_attribute(world, destination, "home_currency"));
        double effective_tariff = 0;
        if (has_government && source_currency != destination_currency &&
            !source_currency.empty() && !destination_currency.empty() &&
            world.flag(gov, "import_tariff_enabled")) {
            double tariff = std::max(0.0, numeric_or(world, gov, "import_tariff_rate", 0));
            double drawback = world.flag(gov, "import_drawback_enabled") ?
                std::clamp(numeric_or(world, gov, "import_drawback_rate", 0), 0.0, 1.0) : 0;
            effective_tariff = tariff * (1 - drawback);
        }
        for (Row good : goods) {
            const auto name = text_or_empty(world, good_property(world, good, "name"));
            if (name.empty() || name == "none" || name == "gov" || name == "transport") continue;
            Row source_recipe = recipe_named(source, name);
            Row destination_recipe = recipe_named(destination, name);
            if (source_recipe == missing || destination_recipe == missing) continue;
            auto commodity = world.source.integer(good_property(world, good, "value"));
            if (any_local_supply && (commodity >= local_supply_qty.size() || local_supply_qty[commodity] <= 0.0)) continue;
            const double local_price = numeric_or(world, source_recipe, "price", 0);
            const double destination_price = numeric_or(world, destination_recipe, "price", 0);
            if (local_price <= 0 || destination_price <= 0) continue;
            const double net_receipt = destination_price * fx_rate * fee * (1 - effective_tariff);
            const double unit_margin = net_receipt - local_price - freight;
            const double threshold = local_price * required_margin;
            if (unit_margin <= threshold) continue;
            int64_t requested = funded_input_demand(ds.index, name, commodity, destination_price);
            const double demand_bonus = std::min(local_price * .20, local_price * .05 * requested);
            const double net_edge = unit_margin - threshold + demand_bonus;
            const double score = (net_edge / local_price) / double(std::max(1, ds.hops));
            if (score > 0) {
                double base_maxinv = numeric_or(world, source_recipe, "maxinv", 10.0);
                if (name == "wood") base_maxinv = std::max(base_maxinv, 25.0);
                else if (name == "furniture") base_maxinv = std::max(base_maxinv, 12.0);
                candidates.push_back({score, candidates.size(), destination, good_object(destination, name),
                                      uint32_t(commodity), local_price, net_edge, base_maxinv});
                if (score > best_score) best_score = score;
            }
        }
    }
    if (candidates.empty() || best_score <= 0) return;
    std::sort(candidates.begin(), candidates.end(), [](const RouteCandidate& a, const RouteCandidate& b) {
        return a.score != b.score ? a.score > b.score : a.order < b.order;
    });
    const bool tech_en = world.flag(source, "era1_2_tech_enabled");
    const size_t top_k_limit = tech_en ? 12 : 6;
    const size_t per_good_dests = tech_en ? 3 : 1;
    std::vector<RouteCandidate> top_k;
    std::unordered_map<uint32_t, size_t> seen_goods;
    for (const auto& c : candidates) {
        if (seen_goods[c.good_id] < per_good_dests && top_k.size() < top_k_limit) {
            ++seen_goods[c.good_id];
            top_k.push_back(c);
        }
    }
    for (const auto& c : candidates) {
        if (top_k.size() >= top_k_limit) break;
        bool already = false;
        for (const auto& k : top_k) if (k.order == c.order) { already = true; break; }
        if (!already) top_k.push_back(c);
    }
    if (top_k.empty()) return;
    const uint32_t food_good_id = uint32_t(world.commodity_id("food"));
    Row food_rec = recipe_named(source, "food");
    const double food_price = std::max(0.01, food_rec != missing ? numeric_or(world, food_rec, "price", 1.0)
                                                                 : numeric_or(world, source, "food_price", 1.0));
    std::vector<double> remaining_supply = local_supply_qty;
    std::unordered_map<uint32_t, size_t> assigned_per_good;
    size_t total_alive_traders = 0;
    for (Row actor : traders) if (world.actors.alive[actor]) ++total_alive_traders;
    const size_t good_trader_cap = std::max<size_t>(1, total_alive_traders / 2);
    size_t alive_idx = 0;
    for (Row actor : traders) {
        if (!world.actors.alive[actor]) continue;
        const double trader_food_inv = std::max(0.0, world.actors.inventory[world.actors.inventory_offsets[actor] + food_good_id]);
        const double meal_reserve = std::max(0.0, 4.0 - trader_food_inv) * food_price;
        const double tcash = std::max(0.0, world.actors.cash[actor]);
        const double spendable = std::max(0.0, tcash - meal_reserve);
        std::vector<const RouteCandidate*> with_supply;
        std::vector<const RouteCandidate*> uncrowded;
        for (const auto& c : top_k) {
            if (c.good_id < remaining_supply.size() && remaining_supply[c.good_id] >= 1.0) {
                with_supply.push_back(&c);
                if (assigned_per_good[c.good_id] < good_trader_cap && remaining_supply[c.good_id] >= 5.0)
                    uncrowded.push_back(&c);
            }
        }
        std::vector<const RouteCandidate*> fallback_all;
        const std::vector<const RouteCandidate*>* base_pool_ptr = &uncrowded;
        if (uncrowded.empty()) {
            if (!with_supply.empty()) base_pool_ptr = &with_supply;
            else {
                for (const auto& c : top_k) fallback_all.push_back(&c);
                base_pool_ptr = &fallback_all;
            }
        }
        const auto& base_pool = *base_pool_ptr;
        std::vector<const RouteCandidate*> pool;
        for (const auto* c : base_pool) if (spendable >= c->local_price) pool.push_back(c);
        if (pool.empty()) pool = base_pool;
        struct Scored { double tp; double roi; size_t order; double units; const RouteCandidate* cand; };
        std::vector<Scored> scored_pool;
        double best_roi = 0.0;
        for (const auto* c : pool) {
            const int cap_mult = std::clamp(1 + int(std::floor(tcash / std::max(20.0, 5.0 * c->local_price))), 1, 5);
            const double sup_cap = (any_local_supply && c->good_id < remaining_supply.size())
                ? remaining_supply[c->good_id] : c->base_maxinv * cap_mult;
            const double units = std::min({c->base_maxinv * cap_mult,
                                           std::max(1.0, std::floor(spendable / std::max(0.01, c->local_price))),
                                           std::max(1.0, sup_cap)});
            scored_pool.push_back({units * c->net_edge, c->score, c->order, units, c});
            if (c->score > best_roi) best_roi = c->score;
        }
        std::sort(scored_pool.begin(), scored_pool.end(), [](const Scored& a, const Scored& b) {
            return a.tp != b.tp ? a.tp > b.tp : a.order < b.order;
        });
        const double best_tp = scored_pool[0].tp;
        std::vector<const Scored*> near_best;
        for (const auto& sp : scored_pool) {
            if (sp.tp >= best_tp * 0.40 || sp.roi >= best_roi * 0.65)
                near_best.push_back(&sp);
        }
        const Scored* chosen_entry = near_best[alive_idx % near_best.size()];
        const RouteCandidate* chosen = chosen_entry->cand;
        ++assigned_per_good[chosen->good_id];
        if (chosen->good_id < remaining_supply.size())
            remaining_supply[chosen->good_id] = std::max(0.0, remaining_supply[chosen->good_id] - chosen_entry->units);
        Row trader = world.actors.objects[actor];
        world.set_attribute(trader, "destination_region", world.reference(chosen->destination));
        world.set_attribute(trader, "trade_good", chosen->good);
        ++alive_idx;
    }
}

void TradeRoutes::collect_routes() {
    std::unordered_set<Row> seen;
    region_by_object.reserve(world.regions.objects.size());
    region_by_name.reserve(world.regions.objects.size());
    for (Row index = 0; index < world.regions.objects.size(); ++index) {
        Row region = world.regions.objects[index];
        region_by_object.emplace(region, index);
        region_by_name.emplace(std::string(text_or_empty(world, world.attribute(region, "name"))), index);
    }
    route_by_pair.reserve(world.regions.objects.size() * 3);
    for (Row index = 0; index < world.regions.objects.size(); ++index) {
        Row region = world.regions.objects[index];
        Row mapping = field_or_attribute(world, region, "routes");
        Row entries = items(world, mapping);
        if (entries != missing) {
            for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
                Row pair = world.source.child(entries, i);
                Row destination_name = world.source.child(pair, 0);
                Row route = world.resolve(world.source.child(pair, 1));
                auto destination = region_by_name.find(std::string(world.source.string(destination_name)));
                if (destination != region_by_name.end()) {
                    const uint64_t key = (uint64_t(index) << 32) | destination->second;
                    route_by_pair.emplace(key, route);
                }
                if (seen.insert(route).second) routes.push_back(route);
            }
        }
        Row legacy = field_or_attribute(world, region, "route");
        if (legacy != missing && !world.source.is_null(legacy)) {
            legacy = world.resolve(legacy);
            if (seen.insert(legacy).second) routes.push_back(legacy);
        }
    }
}

void TradeRoutes::set_list(Row object, std::string_view key, const std::vector<Row>& rows) {
    Row value = field_or_attribute(world, object, key);
    if (value == missing || world.source.is_null(value)) {
        world.set_attribute(object, key, world.new_list(rows));
        return;
    }
    world.source.replace_children(items(world, value), rows);
}

void TradeRoutes::open_turn() {
    for (Row route : routes) {
        try {
            advance(route);
            load_pending(route);
        } catch (const std::exception& error) {
            throw std::runtime_error("Native route-open phase failed: " + std::string(error.what()));
        }
    }
}

void TradeRoutes::transmit_disease(Random& random) {
    if (!world.disease_enabled || !world.trade_epidemic_spread_enabled) return;
    for (Row route : routes) {
        Row source_ref = field_or_attribute(world, route, "src");
        Row destination_ref = field_or_attribute(world, route, "dst");
        if (source_ref == missing || destination_ref == missing || world.source.is_null(destination_ref)) continue;
        Row source_object = world.resolve(source_ref);
        Row destination_object = world.resolve(destination_ref);
        auto source_found = region_by_object.find(source_object);
        auto destination_found = region_by_object.find(destination_object);
        if (source_found == region_by_object.end() || destination_found == region_by_object.end()) continue;
        const Row source_region = source_found->second;
        const Row destination_region = destination_found->second;
        const bool frozen = world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded")
            || world.flag(route, "is_quarantined");
        const Row active_cell = world.attribute(source_object, "active_pestilence_count");
        const double active_cases = active_cell == missing || world.source.is_null(active_cell)
            ? 0 : world.source.numeric(active_cell);
        if (active_cases > 0 && !frozen) {
            const double population = std::max<uint32_t>(1,
                world.regions.actor_offsets[source_region + 1] - world.regions.actor_offsets[source_region]);
            const double infection_rate = active_cases / population;
            const double load_probability = std::min(.95, .30 + infection_rate * 1.5);
            if (random.uniform() < load_probability)
                world.set_attribute(route, "has_contagion", world.source.add_boolean(true));
        }
        if (!world.flag(route, "has_contagion")) continue;
        if (world.flag(destination_object, "quarantine_active") || world.flag(route, "is_quarantined")) {
            world.set_attribute(route, "has_contagion", world.source.add_boolean(false));
            continue;
        }
        const Row delivered = items(world, field_or_attribute(world, route, "delivered_this_turn"));
        const Row transit = items(world, field_or_attribute(world, route, "in_transit"));
        const bool cargo_present = (delivered != missing && world.source.nodes[delivered].count)
            || (transit != missing && world.source.nodes[transit].count);
        if (!cargo_present) continue;
        std::vector<Row> vulnerable;
        for (Row position = world.regions.actor_offsets[destination_region];
             position < world.regions.actor_offsets[destination_region + 1]; ++position) {
            Row actor = world.regions.actor_roster[position];
            if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)) continue;
            Row person = world.actors.objects[actor];
            Row disease_ref = world.field(person, "diseases");
            Row diseases = disease_ref == missing || world.source.is_null(disease_ref)
                ? missing : world.source.field(world.resolve(disease_ref), "items");
            if (diseases == missing || !contains_text(world, diseases, "pestilence"))
                vulnerable.push_back(actor);
        }
        if (vulnerable.empty()) continue;
        const Row patient = vulnerable[random.below(uint32_t(vulnerable.size()))];
        Row person = world.actors.objects[patient];
        Row disease_ref = world.field(person, "diseases");
        if (disease_ref == missing || world.source.is_null(disease_ref)) {
            disease_ref = world.new_list({});
            world.set_attribute(person, "diseases", disease_ref);
        }
        world.source.append_child(world.source.field(world.resolve(disease_ref), "items"),
                                  world.source.add_text("pestilence"));
        Row destination_active = world.attribute(destination_object, "active_pestilence_count");
        const uint64_t count = destination_active == missing || world.source.is_null(destination_active)
            ? 1 : world.source.integer(destination_active) + 1;
        world.set_attribute(destination_object, "active_pestilence_count",
                            world.source.add_integer(int64_t(count)));
        world.set_attribute(route, "has_contagion", world.source.add_boolean(false));
    }
}

void TradeRoutes::advance(Row route) {
    set_list(route, "delivered_this_turn", {});
    set_list(route, "parked_this_turn", {});
    Row transit_ref = field_or_attribute(world, route, "in_transit");
    Row transit = items(world, transit_ref);
    if (transit == missing) return;
    bool frozen = world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded") ||
                  world.flag(route, "is_quarantined");
    if (frozen) return;
    std::vector<Row> keep;
    const uint32_t count = world.source.nodes[transit].count;
    keep.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        Row shipment = world.resolve(world.source.child(transit, i));
        Row fields = world.source.field(shipment, "items");
        if (world.source.nodes[fields].count < 4) throw std::runtime_error("Malformed route shipment");
        Row turns = world.source.child(fields, 3);
        int64_t remaining = static_cast<int64_t>(world.source.numeric(turns)) - 1;
        if (remaining <= 0) {
            arrive(route, shipment);
        } else {
            world.source.set_integer(turns, remaining);
            keep.push_back(world.source.child(transit, i));
        }
    }
    world.source.replace_children(transit, keep);
}

void TradeRoutes::arrive(Row route, Row shipment) {
    Row parts = world.source.field(shipment, "items");
    Row trader = world.resolve(world.source.child(parts, 0));
    Row good = world.resolve(world.source.child(parts, 1));
    Row quantity = world.source.child(parts, 2);
    Row destination = world.resolve(field_or_attribute(world, route, "dst"));
    Row commodity = good_property(world, good, "value") != missing ? good :
        good_named(text_or_empty(world, good_property(world, good, "name")));
    if (commodity == missing) throw std::runtime_error("Unknown route shipment commodity");
    uint64_t good_index = world.source.integer(good_property(world, commodity, "value"));
    world.change_transit_inventory(trader, good_index, -world.source.numeric(quantity));
    Row dest_name = world.attribute(destination, "name");
    const Row trader_actor = world.actor_row(trader);
    const Row trader_destination = trader_actor == missing ? missing : world.actors.destination_regions[trader_actor];
    bool active = trader_destination != missing && world.regions.objects[trader_destination] == destination;
    if (active) {
        Row actor = world.actor_row(trader);
        if (actor == missing || good_index >= world.actors.inventory_offsets[actor + 1] -
                world.actors.inventory_offsets[actor])
            throw std::runtime_error("Arriving trade cargo owner is outside actor inventory");
        auto typed_cell = world.actors.inventory_offsets[actor] + good_index;
        world.actors.inventory_foreign[typed_cell] += world.source.numeric(quantity);
        world.mark_actor_trade_inventory_dirty(actor, good_index, false);
    } else {
        Row actor = world.actor_row(trader), parked_region = world.region_row(destination);
        const double before = world.parked_inventory(actor, parked_region, good_index);
        world.set_parked_inventory(trader, destination, good_index, before + world.source.numeric(quantity));
    }
    Row receipt = world.source.add_collection('o', {});
    world.source.put(receipt, "tuple", world.source.add_collection('l', {
        world.reference(trader), shipment_good(commodity), quantity}));
    Row deliveries = field_or_attribute(world, route, active ? "delivered_this_turn" : "parked_this_turn");
    world.source.append_child(items(world, deliveries), receipt);

    Row shipment_id = world.source.nodes[parts].count > 5 ? world.source.child(parts, 5) : missing;
    if (shipment_id == missing || world.source.is_null(shipment_id)) return;
    Row lots = field_or_attribute(world, trader, "import_lots");
    if (lots == missing || world.source.is_null(lots)) {
        lots = world.new_list({});
        world.set_attribute(trader, "import_lots", lots);
    }
    Row lot_items = items(world, lots);
    Row lot = world.new_dictionary();
    auto copy_field = [&](std::string_view name, size_t index, Row fallback) {
        Row value = world.source.nodes[parts].count > index ? world.source.child(parts, index) : fallback;
        world.dictionary_put(lot, name, value);
    };
    world.dictionary_put(lot, "shipment_id", shipment_id);
    copy_field("source_shipment_id", 9, shipment_id);
    world.dictionary_put(lot, "good", world.source.add_text(text_or_empty(world, good_property(world, good, "name"))));
    world.dictionary_put(lot, "destination",
                         world.source.add_text(std::string(text_or_empty(world, dest_name))));
    world.dictionary_put(lot, "quantity", world.source.add_integer(world.source.integer(quantity)));
    copy_field("unit_cost", 6, world.source.add_null());
    copy_field("freight_per_unit", 7, world.source.add_number(0));
    copy_field("source_currency", 8, world.source.add_null());
    Row source = world.resolve(field_or_attribute(world, route, "src"));
    copy_field("source_region", 10, world.attribute(source, "name"));
    Row unit_cost = world.dictionary_find(lot, "unit_cost");
    bool cost_known = !world.source.is_null(unit_cost) && world.source.numeric(unit_cost) != 0;
    copy_field("source_cost_status", 11,
               world.source.add_text(cost_known ? "trader_cost_basis" : "unknown_cost_basis"));
    Row history = world.source.nodes[parts].count > 12 ? items(world, world.source.child(parts, 12)) : missing;
    world.dictionary_put(lot, "route_history", history == missing || !world.source.nodes[history].count ?
        world.new_list({world.attribute(route, "name")}) : world.source.child(parts, 12));
    Row acquisitions = world.source.nodes[parts].count > 13 ? world.source.child(parts, 13) : missing;
    world.dictionary_put(lot, "source_acquisitions", acquisitions == missing || world.source.is_null(acquisitions) ?
        world.new_list({}) : acquisitions);
    world.dictionary_put(lot, "parked", world.source.add_boolean(!active));
    world.source.append_child(lot_items, lot);
    if (world.source.nodes[lot_items].count > 500) world.source.drop_first_child(lot_items);
    record_arrival(source, trader, lot);
}

void TradeRoutes::load_pending(Row route) {
    Row pending_ref = field_or_attribute(world, route, "pending");
    Row transit_ref = field_or_attribute(world, route, "in_transit");
    Row pending = items(world, pending_ref), transit = items(world, transit_ref);
    if (pending == missing || transit == missing) return;
    uint64_t depth = world.source.nodes[transit].count;
    int64_t base = static_cast<int64_t>(numeric_or(world, route, "base_delay", 1));
    int64_t capacity = std::max<int64_t>(1, static_cast<int64_t>(numeric_or(world, route, "capacity_per_unit", 10)));
    Row source = world.resolve(field_or_attribute(world, route, "src"));
    if (world.flag(source, "era1_2_tech_enabled")) {
        // Transport tech speeds up physical transit: roads faster than none, canals faster, railroads fastest
        Row ul = field_or_attribute(world, source, "unlocked_techs");
        bool has_roads = false, has_canals = false, has_rail = false, has_elec = false;
        if (ul != missing && !world.source.is_null(ul)) {
            Row uitems = items(world, ul);
            if (uitems != missing) {
                for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                    const auto ts = text_or_empty(world, world.source.child(uitems, k));
                    if (ts == "turnpikes" || ts == "paved_roads") has_roads = true;
                    else if (ts == "canals") has_canals = true;
                    else if (ts == "railroads") has_rail = true;
                    else if (ts == "dynamo_electrification") has_elec = true;
                }
            }
        }
        if (has_rail) {
            base = 1;
            capacity = std::max<int64_t>(capacity, has_elec ? 120 : 80);
        } else if (has_canals) {
            base = std::max<int64_t>(1, (base + 1) / 2);
            capacity = std::max<int64_t>(capacity, 35);
        } else if (has_roads) {
            base = std::max<int64_t>(1, base - 1);
            capacity = std::max<int64_t>(capacity, 20);
        }
    }
    for (uint32_t i = 0; i < world.source.nodes[pending].count; ++i) {
        Row posted = world.resolve(world.source.child(pending, i));
        Row values = world.source.field(posted, "items");
        std::vector<Row> entry;
        for (uint32_t j = 0; j < world.source.nodes[values].count; ++j)
            entry.push_back(world.source.child(values, j));
        if (entry.size() < 3) throw std::runtime_error("Malformed pending route shipment");
        if (entry.size() == 3) entry.push_back(world.attribute(source, "name"));
        int64_t delay = base + static_cast<int64_t>(depth / capacity);
        entry.insert(entry.begin() + 3, world.source.add_integer(delay));
        world.source.append_child(transit, world.new_list(entry));
        Row trader = world.resolve(entry[0]);
        Row good = world.resolve(entry[1]);
        Row commodity = good_property(world, good, "value") != missing ? good :
            good_named(text_or_empty(world, good_property(world, good, "name")));
        if (commodity == missing) throw std::runtime_error("Unknown pending route shipment commodity");
        world.change_transit_inventory(trader,
            world.source.integer(good_property(world, commodity, "value")), world.source.numeric(entry[2]));
        ++depth;
    }
    world.source.replace_children(pending, {});
}

double TradeRoutes::home_value(Row trader, Row region, Row good) const {
    Row price_row = field_or_attribute(world, recipe_named(region,
        text_or_empty(world, good_property(world, good, "name"))), "price");
    if (price_row == missing) return 0;
    double price = world.source.numeric(price_row);
    if (price <= 0) return 0;
    const auto trader_home = text_or_empty(world,
        field_or_attribute(world, trader, "home_region"));
    if (trader_home == text_or_empty(world, world.attribute(region, "name"))) return price;
    auto home_index = region_by_name.find(std::string(trader_home));
    if (home_index == region_by_name.end()) return 0;
    Row home = world.regions.objects[home_index->second];
    const double rate = currency_fx_rate(home, region);
    return rate > 0 ? price * rate : 0;
}

void TradeRoutes::post_parked(Row route, Row trader, Row good, int64_t quantity, uint64_t turn) {
    if (world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded") ||
        world.flag(route, "is_quarantined")) return;
    Row source = world.resolve(field_or_attribute(world, route, "src"));
    Row source_name = world.attribute(source, "name");
    const std::string source_text(text_or_empty(world, source_name));
    const std::string good_name(text_or_empty(world, good_property(world, good, "name")));
    Row actor = world.actor_row(trader), source_row = world.region_row(source);
    const uint64_t good_index = world.source.integer(good_property(world, good, "value"));
    double stock = world.parked_inventory(actor, source_row, good_index);
    quantity = std::min<int64_t>(quantity, static_cast<int64_t>(stock));
    if (quantity <= 0) return;
    world.set_parked_inventory(trader, source, good_index, stock - quantity);
    if (!world.has_parked_inventory(actor, source_row)) world.erase_parked_region(trader, source);

    Row pending_ref = field_or_attribute(world, route, "pending");
    if (pending_ref == missing || world.source.is_null(pending_ref)) {
        pending_ref = world.new_list({});
        world.set_attribute(route, "pending", pending_ref);
    }
    Row pending = items(world, pending_ref);
    std::vector<Row> additions;
    Row lots_ref = field_or_attribute(world, trader, "import_lots");
    Row lots = items(world, lots_ref);
    int64_t remaining = quantity;
    auto next_shipment = [&]() {
        Row current = field_or_attribute(world, route, "_next_shipment_id");
        uint64_t id = current == missing ? 1 : world.source.integer(current);
        world.set_attribute(route, "_next_shipment_id", world.source.add_integer(id + 1));
        return world.source.add_text(std::string(text_or_empty(world,
            world.attribute(route, "name"))) + ":" + std::to_string(id));
    };
    auto copied_links = [&](Row links_ref, int64_t amount) {
        std::vector<Row> consumed;
        Row links = items(world, links_ref);
        int64_t left = amount;
        if (links != missing) for (uint32_t i = 0; i < world.source.nodes[links].count && left > 0; ++i) {
            Row link = world.resolve(world.source.child(links, i));
            int64_t available = static_cast<int64_t>(numeric_or(world, link, "quantity", 0));
            int64_t take = std::min(std::max<int64_t>(0, available), left);
            if (take <= 0) continue;
            std::vector<std::pair<Row, Row>> fields;
            Row pairs = world.source.field(link, "items");
            for (uint32_t j = 0; j < world.source.nodes[pairs].count; ++j) {
                Row pair = world.source.child(pairs, j);
                Row key = world.source.child(pair, 0);
                if (world.source.string(key) == "quantity") continue;
                fields.emplace_back(key, world.source.child(pair, 1));
            }
            fields.emplace_back(world.source.add_text("quantity"), world.source.add_integer(take));
            consumed.push_back(world.new_dictionary(fields));
            world.dictionary_put(link, "quantity", world.source.add_integer(available - take));
            left -= take;
        }
        if (left > 0) {
            Row unlinked = world.new_dictionary({
                {world.source.add_text("quantity"), world.source.add_integer(left)},
                {world.source.add_text("status"), world.source.add_text("unlinked_legacy_cargo")}});
            consumed.push_back(unlinked);
        }
        return consumed;
    };
    if (lots != missing) for (uint32_t i = 0; i < world.source.nodes[lots].count && remaining > 0; ++i) {
        Row lot = world.resolve(world.source.child(lots, i));
        Row parked_flag = field_or_attribute(world, lot, "parked");
        if (text_or_empty(world, field_or_attribute(world, lot, "destination")) != source_text ||
            text_or_empty(world, field_or_attribute(world, lot, "good")) != good_name ||
            parked_flag == missing || world.source.nodes[parked_flag].tag == 'f' ||
            world.source.is_null(parked_flag)) continue;
        int64_t available = static_cast<int64_t>(numeric_or(world, lot, "quantity", 0));
        int64_t moved = std::min(std::max<int64_t>(0, available), remaining);
        if (moved <= 0) continue;
        Row links = field_or_attribute(world, lot, "source_acquisitions");
        auto consumed_links = copied_links(links, moved);
        std::vector<Row> link_rows;
        Row link_items = items(world, links);
        if (link_items != missing)
            for (uint32_t j = 0; j < world.source.nodes[link_items].count; ++j) {
                Row link = world.source.child(link_items, j);
                if (numeric_or(world, link, "quantity", 0) > 0) link_rows.push_back(link);
            }
        world.dictionary_put(lot, "source_acquisitions", world.new_list(link_rows));
        world.dictionary_put(lot, "quantity", world.source.add_integer(available - moved));
        std::vector<Row> history_rows;
        Row history = items(world, field_or_attribute(world, lot, "route_history"));
        if (history != missing)
            for (uint32_t j = 0; j < world.source.nodes[history].count; ++j)
                history_rows.push_back(world.source.child(history, j));
        history_rows.push_back(world.attribute(route, "name"));
        Row shipment_id = next_shipment();
        Row original_id = field_or_attribute(world, lot, "source_shipment_id");
        if (original_id == missing || world.source.is_null(original_id))
            original_id = field_or_attribute(world, lot, "shipment_id");
        Row source_region = field_or_attribute(world, lot, "source_region");
        if (source_region == missing || world.source.is_null(source_region)) source_region = source_name;
        Row cost_status = field_or_attribute(world, lot, "source_cost_status");
        if (cost_status == missing || world.source.is_null(cost_status))
            cost_status = world.source.add_text("unlinked_legacy_cargo");
        Row unit_cost = field_or_attribute(world, lot, "unit_cost");
        Row freight = field_or_attribute(world, lot, "freight_per_unit");
        Row currency = field_or_attribute(world, lot, "source_currency");
        additions.push_back(world.new_list({world.reference(trader), shipment_good(good),
            world.source.add_integer(moved), source_name, shipment_id,
            unit_cost == missing ? world.source.add_null() : unit_cost,
            freight == missing ? world.source.add_number(0) : freight,
            currency == missing ? world.source.add_null() : currency,
            original_id == missing ? world.source.add_null() : original_id,
            source_region, cost_status, world.new_list(history_rows),
            world.new_list(consumed_links)}));
        remaining -= moved;
    }
    if (remaining > 0) {
        Row shipment_id = next_shipment();
        Row status = world.source.add_text("unlinked_legacy_cargo");
        Row currency = field_or_attribute(world, source, "home_currency");
        Row link = world.new_dictionary({
            {world.source.add_text("quantity"), world.source.add_integer(remaining)},
            {world.source.add_text("status"), status}});
        additions.push_back(world.new_list({world.reference(trader), shipment_good(good),
            world.source.add_integer(remaining), source_name, shipment_id,
            world.source.add_null(), world.source.add_number(0),
            currency == missing ? world.source.add_null() : currency,
            world.source.add_null(), source_name, status,
            world.new_list({world.attribute(route, "name")}), world.new_list({link})}));
    }
    for (Row entry : additions) {
        world.source.append_child(pending, entry);
        record_departure(route, entry, turn);
    }
}

TradeRoutes::AcquisitionBatch TradeRoutes::take_acquisitions(Row trader,
        std::string_view good, int64_t quantity) {
    AcquisitionBatch batch;
    Row acquisition_rows = items(world, field_or_attribute(world, trader, "trade_acquisition_lots"));
    std::vector<Row> remaining_rows;
    int64_t remaining = quantity;
    double known_value = 0;
    if (acquisition_rows != missing) {
        for (uint32_t i = 0; i < world.source.nodes[acquisition_rows].count; ++i) {
            Row link = world.resolve(world.source.child(acquisition_rows, i));
            if (text_or_empty(world, field_or_attribute(world, link, "good")) != good) {
                remaining_rows.push_back(world.source.child(acquisition_rows, i));
                continue;
            }
            int64_t available = static_cast<int64_t>(numeric_or(world, link, "quantity", 0));
            int64_t take = std::min(std::max<int64_t>(0, available), remaining);
            if (take > 0) {
                std::vector<std::pair<Row, Row>> fields;
                Row raw = world.resolve(link);
                Row pairs = world.source.field(raw, "items");
                for (uint32_t j = 0; j < world.source.nodes[pairs].count; ++j) {
                    Row pair = world.source.child(pairs, j);
                    Row key = world.source.child(pair, 0);
                    if (world.source.string(key) == "quantity") continue;
                    fields.emplace_back(key, world.source.child(pair, 1));
                }
                fields.emplace_back(world.source.add_text("quantity"), world.source.add_integer(take));
                batch.links.push_back(world.new_dictionary(fields));
                Row cost = field_or_attribute(world, link, "unit_cost");
                Row event = field_or_attribute(world, link, "acquisition_event");
                if (cost != missing && !world.source.is_null(cost) &&
                    event != missing && !world.source.is_null(event)) {
                    batch.known_quantity += take;
                    known_value += take * world.source.numeric(cost);
                }
                remaining -= take;
            }
            if (available > take) {
                world.dictionary_put(link, "quantity", world.source.add_integer(available - take));
                remaining_rows.push_back(world.source.child(acquisition_rows, i));
            }
        }
    }
    if (remaining > 0) {
        batch.links.push_back(world.new_dictionary({
            {world.source.add_text("quantity"), world.source.add_integer(remaining)},
            {world.source.add_text("status"), world.source.add_text("unlinked_legacy_cargo")}}));
    }
    if (batch.known_quantity > 0) batch.weighted_cost = known_value / batch.known_quantity;
    set_list(trader, "trade_acquisition_lots", remaining_rows);
    return batch;
}

void TradeRoutes::resolve_parked(uint64_t turn) {
    struct ParkedCargo { Row trader, source, target; };
    const auto& regions = world.regions.objects;
    std::vector<std::vector<ParkedCargo>> cargo_by_region(regions.size());
    for (const auto& traders : actor_order.traders_by_region) for (Row actor : traders) {
        Row trader = world.actors.objects[actor];
        if (!world.actors.alive[actor]) continue;
        Row source_index = world.actors.regions[actor];
        Row source = regions[source_index];
        const Row target_row = world.actors.destination_regions[actor];
        if (target_row == missing) continue;
        Row target = regions[target_row];
        if (target == source) continue;
        for (const auto& cargo : world.actors.parked_cargo[actor]) {
            if (cargo.region == source_index || regions[cargo.region] == target) continue;
            bool stocked = false;
            for (double amount : cargo.goods) if (amount > 0) { stocked = true; break; }
            if (stocked) cargo_by_region[cargo.region].push_back({trader, source, target});
        }
    }
    for (Row i = 0; i < regions.size(); ++i) {
        if (cargo_by_region[i].empty()) continue;
        Row destination = regions[i];
        Row routes_map = field_or_attribute(world, destination, "routes");
        Row neighbors = field_or_attribute(world, destination, "neighbors");
        if (routes_map == missing || world.source.is_null(routes_map) ||
            neighbors == missing || world.source.is_null(neighbors)) continue;
        for (const auto& [trader, source, target] : cargo_by_region[i]) {
            Row route = route_to(destination, target);
            if (route == missing) {
                auto target_it = region_by_object.find(target);
                if (target_it != region_by_object.end()) {
                    Row next_obj = shortest_next_hop(i, target_it->second, max_trade_hops_for(i));
                    if (next_obj != missing) route = route_to(destination, next_obj);
                }
            }
            if (route == missing) continue;
            Row actor = world.actor_row(trader);
            for (Row good : goods) {
                const auto name = text_or_empty(world, good_property(world, good, "name"));
                if (name == "none" || name == "gov" || name == "transport") continue;
                uint64_t index = world.source.integer(good_property(world, good, "value"));
                int64_t quantity = static_cast<int64_t>(world.parked_inventory(actor, i, index));
                if (quantity <= 0) continue;
                double cost = index < world.actors.inventory_offsets[actor + 1] - world.actors.inventory_offsets[actor] ?
                    world.actors.cost_basis[world.actors.inventory_offsets[actor] + index] : 0;
                if (cost <= 0) cost = std::max(.05, numeric_or(world, recipe_named(source, name), "price", 0));
                const double local_value = home_value(trader, destination, good);
                const double target_value = home_value(trader, target, good);
                if (target_value > local_value && target_value >= cost * 1.05)
                    post_parked(route, trader, good, quantity, turn);
            }
        }
    }
}

void TradeRoutes::settle_away_trader_food(uint64_t turn, RecordWriter& evidence) {
    Row food = good_named("food");
    if (food == missing) return;
    const uint64_t food_index = world.source.integer(good_property(world, food, "value"));
    const Row food_name = good_property(world, food, "name");
    // FoodInventory quantizes stored food, while the trade book totals the
    // submitted quantities and payments before that stock rounding.
    auto food_stock = [](double value) { return std::round(value * 1000) / 1000; };
    for (size_t source_index = 0; source_index < world.regions.objects.size(); ++source_index) {
        Row source = world.regions.objects[source_index];
        Row neighbors = field_or_attribute(world, source, "neighbors");
        Row neighbor_rows = items(world, neighbors);
        if (neighbor_rows == missing) continue;
        Row desks = field_or_attribute(world, source, "forex_desks");
        for (uint32_t n = 0; n < world.source.nodes[neighbor_rows].count; ++n) {
            Row pair = world.source.child(neighbor_rows, n);
            Row destination = world.resolve(world.source.child(pair, 1));
            if (world.regions.wilderness[world.region_row(destination)]) continue;
            Row destination_name = world.attribute(destination, "name");
            Row desk = desks == missing || world.source.is_null(desks) ? missing :
                world.dictionary_find(desks, text_or_empty(world, destination_name));
            if (desk == missing || world.source.is_null(desk)) {
                Row legacy = field_or_attribute(world, source, "forex");
                if (legacy != missing && !world.source.is_null(legacy)) desk = world.resolve(legacy);
            }
            Row source_currency = field_or_attribute(world, source, "home_currency");
            Row destination_currency = field_or_attribute(world, destination, "home_currency");
            const std::string currency(text_or_empty(world, destination_currency));
            bool use_fx = desk != missing && !world.source.is_null(desk) &&
                source_currency != missing && !world.source.is_null(source_currency);
            Row recipe = recipe_named(destination, "food");
            if (recipe == missing) continue;
            const double price = numeric_or(world, recipe, "price", 0);
            if (price <= 0) continue;
            auto destination_row = region_by_object.find(destination);
            if (destination_row == region_by_object.end()) continue;
            const size_t destination_index = destination_row->second;
            const auto destination_begin = world.regions.actor_offsets[destination_index];
            const auto destination_end = world.regions.actor_offsets[destination_index + 1];
            const Row currency_column = world.regions.home_currency_rows[destination_index];
            for (Row trader_row : actor_order.traders_by_region[source_index]) {
                Row trader = world.actors.objects[trader_row];
                if (!world.actors.alive[trader_row] ||
                    text_or_empty(world, field_or_attribute(world, trader, "home_region")) !=
                    text_or_empty(world, world.attribute(source, "name"))) continue;
                const size_t trader_cell = world.actors.inventory_offsets[trader_row] + food_index;
                double trader_food = world.actors.inventory[trader_cell];
                if (trader_food >= 8) continue;
                double balance = !use_fx ? world.actors.cash[trader_row]
                    : currency_column == missing ? world.wallet_balance(trader, currency)
                    : world.wallet_balance_column(trader, currency_column);
                double affordable = std::floor(balance / price);
                double to_buy = std::min(8 - trader_food, affordable);
                double bought = 0;
                for (Row seller_member = destination_begin; seller_member < destination_end && bought < to_buy; ++seller_member) {
                    Row seller_row = actor_order.rows[seller_member];
                    if (actor_order.is_trader(seller_row) ||
                        world.actor_output(seller_row) != world.commodity_id("food")) continue;
                    const size_t seller_cell = world.actors.inventory_offsets[seller_row] + food_index;
                    double seller_food = world.actors.inventory[seller_cell];
                    double take = std::min(seller_food - 2, to_buy - bought);
                    if (take <= 0) continue;
                    const double amount = take * price;
                    const double wallet_before = currency_column == missing
                        ? world.wallet_balance(trader, currency)
                        : world.wallet_balance_column(trader, currency_column);
                    AwayFoodSale sale{source, destination, trader_row, seller_row, destination_currency,
                        food_name, turn, take, price, use_fx, world.actors.cash[trader_row], wallet_before,
                        world.actors.cash[seller_row], world.actors.inventory[trader_cell], world.actors.inventory[seller_cell]};
                    world.actors.inventory[seller_cell] = food_stock(seller_food - take);
                    world.actors.inventory[trader_cell] = food_stock(world.actors.inventory[trader_cell] + take);
                    world.set_actor_inventory_graph_number(seller_row, food_index, world.actors.inventory[seller_cell]);
                    world.set_actor_inventory_graph_number(trader_row, food_index, world.actors.inventory[trader_cell]);
                    world.change_actor_cash(seller_row, amount);
                    double wallet_after = wallet_before;
                    if (use_fx) {
                        wallet_after = std::max(0.0, wallet_before - amount);
                        if (currency_column == missing)
                            world.set_wallet_balance(trader, currency, wallet_after);
                        else world.set_wallet_balance_column(trader, currency_column, wallet_after);
                    } else {
                        world.change_actor_cash(trader_row, -amount);
                    }
                    Row transfer_id = record_away_food_sale(sale, wallet_after, world.actors.inventory[trader_cell],
                                                            world.actors.inventory[seller_cell]);
                    evidence << "{\"turn\":" << turn << ",\"kind\":\"away_trader_food_purchase\",\"source\":\""
                             << text_or_empty(world, world.attribute(source, "name")) << "\",\"destination\":\""
                             << text_or_empty(world, destination_name) << "\",\"trader_id\":" << world.actors.ids[trader_row]
                             << ",\"seller_id\":" << world.actors.ids[seller_row] << ",\"quantity\":" << take
                             << ",\"unit_price\":" << price << ",\"transfer_id\":\""
                             << world.source.string(transfer_id) << "\",\"currency\":\"" << currency
                             << "\",\"tender\":\"" << (use_fx ? "foreign_wallet" : "hand_cash") << "\"}\n";
                    bought += take;
                }
            }
        }
    }
}

void TradeRoutes::prearrange_harvest_offtake(Row region_index, uint64_t turn) {
    Row region = world.regions.objects[region_index];
    if (world.flag(region, "wilderness")) return;
    const uint64_t phase = (turn + world.regions.seasonal_phase_offset[region_index]) % 10;
    if (phase != 6 && phase != 7) return;
    if (world.farms.region_rows[region_index].empty()) return;
    const uint32_t food_good = uint32_t(world.commodity_id("food"));
    double food_price = numeric_or(world, region, "food_price", 0.0);
    if (food_price <= 0.0) {
        Row r = recipe_named(region, "food");
        food_price = r != missing ? numeric_or(world, r, "price", 1.0) : 1.0;
    }
    food_price = std::max(0.01, food_price);

    std::unordered_map<uint64_t, double> farm_storage;
    for (Row farm : world.farms.region_rows[region_index]) {
        if (world.farms.area[farm] <= 0.0) continue;
        const double farm_food = world.farms.food_milli[farm] / 1000.0;
        const double cap = std::max(0.0, world.farms.storage_capacity[farm] - farm_food);
        farm_storage[world.farms.operator_ids[farm]] += cap;
    }
    if (farm_storage.empty()) return;

    struct Seller { double excess; uint64_t id; Row actor; };
    std::vector<Seller> sellers;
    const Row begin = world.regions.actor_offsets[region_index];
    const Row end = world.regions.actor_offsets[region_index + 1];
    for (Row pos = begin; pos < end; ++pos) {
        const Row actor = world.regions.actor_roster[pos];
        if (!world.actors.alive[actor]
                || world.has_actor_role(actor, TraderRole)
                || world.has_actor_role(actor, GovernmentRole)
                || world.has_actor_role(actor, CorporationRole)) continue;
        const uint64_t aid = world.actors.ids[actor];
        auto it = farm_storage.find(aid);
        if (it == farm_storage.end()) continue;
        const double stock = world.actors.inventory[world.actors.inventory_offsets[actor] + food_good];
        const double cap = 12.0 + it->second;
        const double excess = stock - cap;
        if (excess >= 1.0) sellers.push_back({excess, aid, actor});
    }
    if (sellers.empty()) return;
    std::sort(sellers.begin(), sellers.end(), [](const Seller& a, const Seller& b) {
        return a.excess != b.excess ? a.excess > b.excess : a.id < b.id;
    });

    Row food_enum = good_named("food");
    for (Row actor : actor_order.traders_by_region[region_index]) {
        if (!world.actors.alive[actor]) continue;
        Row trader_obj = world.actors.objects[actor];
        Row tg = world.attribute(trader_obj, "trade_good");
        if (tg == missing || world.source.is_null(tg)) continue;
        Row tg_name = good_property(world, world.resolve(tg), "name");
        if (tg_name == missing || world.source.string(tg_name) != "food") continue;
        const Row dest_row = world.actors.destination_regions[actor];
        if (dest_row == missing || dest_row == region_index) continue;
        Row dest_obj = world.regions.objects[dest_row];
        const double dest_price = numeric_or(world, dest_obj, "food_price", 0.0);
        if (dest_price <= food_price) continue;
        const double max_inv = std::max(80.0, numeric_or(world, trader_obj, "max_inventory", 80.0));
        const Row inv_beg = world.actors.inventory_offsets[actor];
        const Row inv_end = world.actors.inventory_offsets[actor + 1];
        double cur_cargo = 0.0;
        for (Row k = inv_beg; k < inv_end; ++k)
            cur_cargo += world.actors.inventory_export[k] + world.actors.inventory_foreign[k];
        int64_t space = int64_t(std::max(0.0, std::floor(max_inv - cur_cargo)));
        const Row trader_fund = funds.bind(trader_obj);
        const double trader_food_inv = std::max(0.0, world.actors.inventory[inv_beg + food_good]);
        const double meal_reserve = std::max(0.0, 4.0 - trader_food_inv) * food_price;
        double budget = std::max(0.0, funds.cash(trader_fund) - meal_reserve);
        if (space <= 0 || budget < food_price) continue;
        for (auto& s : sellers) {
            if (space <= 0 || budget < food_price) break;
            const int64_t avail = int64_t(std::floor(s.excess));
            if (avail <= 0) continue;
            const int64_t can_afford = int64_t(std::floor(budget / food_price));
            const int64_t qty = std::min({space, avail, can_afford});
            if (qty <= 0) continue;
            const double cost = double(qty) * food_price;
            funds.change(trader_fund, -cost);
            funds.change(funds.bind(world.actors.objects[s.actor]), cost);
            auto& seller_stock = world.actors.inventory[world.actors.inventory_offsets[s.actor] + food_good];
            seller_stock = std::max(0.0, seller_stock - double(qty));
            world.actors.inventory_export[inv_beg + food_good] += double(qty);
            s.excess -= double(qty);
            space -= qty;
            budget -= cost;
        }
    }
    (void)food_enum;
}

void TradeRoutes::post_exports(Row region_index, uint64_t turn, MarketResults* results) {
    Row food = good_named("food");
    try {
        Row region = world.regions.objects[region_index];
        Row region_name = world.attribute(region, "name");
        Row currency = field_or_attribute(world, region, "home_currency");
        double food_fraction = std::clamp(numeric_or(world, region, "food_export_fraction", 1), 0.0, 1.0);
        Row transport_recipe = recipe_named(region, "transport");
        double freight_unit = 0;
        if (transport_recipe != missing) {
            double price = numeric_or(world, transport_recipe, "price", 0);
            double capacity = std::max(1.0, numeric_or(world, transport_recipe, "capacity", 10));
            freight_unit = std::max(0.0, price / capacity);
        }
        Row local_institutions = world.field(region, "_institutions");
        Row gov = field_or_attribute(world, local_institutions, "gov");
        Row carrier = gov == missing || world.source.is_null(gov) ? missing :
            field_or_attribute(world, gov, "agent");
        carrier = carrier == missing || world.source.is_null(carrier) ? missing : world.resolve(carrier);
        for (Row actor : actor_order.traders_by_region[region_index]) {
            Row trader = world.actors.objects[actor];
            if (!world.actors.alive[actor]) continue;
            const Row destination_row = world.actors.destination_regions[actor];
            Row route = missing;
            if (destination_row != missing) {
                Row destination = world.regions.objects[destination_row];
                route = route_to(region, destination);
                if (route == missing) {
                    Row next_obj = shortest_next_hop(region_index, destination_row, max_trade_hops_for(region_index));
                    if (next_obj != missing) route = route_to(region, next_obj);
                }
            } else {
                Row legacy = field_or_attribute(world, region, "route");
                if (legacy != missing && !world.source.is_null(legacy)) route = world.resolve(legacy);
            }
            if (route == missing) continue;
            if (actor == missing) continue;
            Row pending_ref = field_or_attribute(world, route, "pending");
            if (pending_ref == missing || world.source.is_null(pending_ref)) {
                pending_ref = world.new_list({});
                world.set_attribute(route, "pending", pending_ref);
            }
            Row pending = items(world, pending_ref);
            Row route_name = world.attribute(route, "name");
            for (Row good : goods) {
                std::string good_name(text_or_empty(world, good_property(world, good, "name")));
                if (good_name.empty() || good_name == "none" || good_name == "gov" || good_name == "transport") continue;
                uint64_t index = world.source.integer(good_property(world, good, "value"));
                if (index >= world.actors.inventory_offsets[actor + 1] - world.actors.inventory_offsets[actor]) continue;
                double& export_stock = world.actors.inventory_export[world.actors.inventory_offsets[actor] + index];
                int64_t quantity = static_cast<int64_t>(export_stock);
                if (quantity <= 0) continue;
                auto remove_export_stock = [&](int64_t units) {
                    export_stock -= units;
                    world.mark_actor_trade_inventory_dirty(actor, index, true);
                };
                int64_t permitted_quantity = charter_export_quantity(world, region, trader, index, quantity, turn);
                int64_t export_quantity = quantity;
                if (good == food) {
                    if (food_fraction < 1) {
                        export_quantity = static_cast<int64_t>(quantity * food_fraction);
                        int64_t retained = quantity - export_quantity;
                        remove_export_stock(retained);
                        institutions.retain_export_food(region_index, retained);
                        export_quantity = std::min(permitted_quantity, export_quantity);
                    }
                } else export_quantity = permitted_quantity;
                double freight = carrier != missing && freight_unit > 0 ? freight_unit : 0;
                if (freight > 0) {
                    double affordable = std::max(0.0, world.actors.cash[actor]) / freight;
                    if (affordable < export_quantity) export_quantity = static_cast<int64_t>(affordable);
                }
                if (export_quantity <= 0) continue;
                bool frozen = world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded") ||
                              world.flag(route, "is_quarantined");
                if (frozen) continue;
                Row next_id_row = field_or_attribute(world, route, "_next_shipment_id");
                uint64_t next_id = next_id_row == missing ? 1 : world.source.integer(next_id_row);
                Row shipment_id = world.source.add_text(std::string(text_or_empty(world, route_name)) + ":" + std::to_string(next_id));
                world.set_attribute(route, "_next_shipment_id", world.source.add_integer(static_cast<int64_t>(next_id + 1)));
                remove_export_stock(export_quantity);
                double unit_cost = world.actors.cost_basis[world.actors.inventory_offsets[actor] + index];
                Row departure_cost = world.source.add_number(unit_cost);
                AcquisitionBatch acquisition_batch = take_acquisitions(trader, good_name, export_quantity);
                std::string_view cost_status = unit_cost > 0 ? "trader_cost_basis" : "unknown_cost_basis";
                if (acquisition_batch.known_quantity == export_quantity && acquisition_batch.known_quantity > 0) {
                    unit_cost = acquisition_batch.weighted_cost;
                    cost_status = "market_purchase_linked";
                } else if (acquisition_batch.known_quantity > 0) {
                    cost_status = "partially_linked_market_purchases";
                }
                std::vector<Row> history{route_name};
                Row acquisitions = world.new_list(acquisition_batch.links);
                Row entry = world.new_list({world.reference(trader), shipment_good(good),
                    world.source.add_integer(export_quantity), region_name, shipment_id,
                    world.source.add_number(unit_cost), world.source.add_number(freight),
                    currency == missing ? world.source.add_null() : currency,
                    shipment_id, region_name, world.source.add_text(cost_status),
                    world.new_list(history), acquisitions});
                world.source.append_child(pending, entry);
                if (freight > 0) {
                    double total = freight * export_quantity;
                    funds.change(funds.bind(trader), -total);
                    Row carrier_account = funds.bind(carrier);
                    funds.change(carrier_account, total);
                    EconomicEvent event{};
                    event.kind = "freight";
                    event.turn = turn;
                    event.payer = world.actors.ids[actor];
                    event.recipient = world.source.integer(world.field(carrier, "id"));
                    event.good = good_property(world, good, "name");
                    event.quantity = export_quantity;
                    event.amount = total;
                    event.asset = route_name;
                    event.detail = economic_event_detail(world, {
                        {"destination", world.attribute(world.field(route, "dst"), "name")},
                        {"unit_cost", world.source.add_number(freight)},
                    });
                    record_economic_event(world, region, event);
                    if (results) results->expense(actor, total);
                }
                record_departure(route, entry, turn, departure_cost);
            }
        }
    } catch (const std::exception& error) {
        throw std::runtime_error("Native route export phase failed in region " +
            std::to_string(region_index) + ": " + error.what());
    }
}
void TradeRoutes::reclaim_actor_cargo(Row actor) {
    const Row actor_row = world.actor_row(actor);
    if (actor_row == missing) return;
    Row acquisitions = field_or_attribute(world, actor, "trade_acquisition_lots");
    Row acquisition_items = acquisitions == missing || world.source.is_null(acquisitions)
        ? missing : items(world, acquisitions);
    for (Row route : routes) {
        for (std::string_view key : {"pending", "in_transit"}) {
            Row entries = items(world, field_or_attribute(world, route, key));
            if (entries == missing) continue;
            std::vector<Row> kept;
            const uint32_t count = world.source.nodes[entries].count;
            kept.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                Row entry = world.resolve(world.source.child(entries, i));
                Row parts = items(world, entry);
                if (parts == missing || world.source.nodes[parts].count < 3) {
                    kept.push_back(world.source.child(entries, i));
                    continue;
                }
                Row shipment_actor = world.resolve(world.source.child(parts, 0));
                if (shipment_actor != actor) {
                    kept.push_back(world.source.child(entries, i));
                    continue;
                }
                Row good = world.resolve(world.source.child(parts, 1));
                Row commodity = good_property(world, good, "value") != missing ? good :
                    good_named(text_or_empty(world, good_property(world, good, "name")));
                if (commodity == missing) throw std::runtime_error("Unknown reclaimed route commodity");
                const uint32_t good_index = world.source.integer(good_property(world, commodity, "value"));
                const double quantity = world.source.numeric(world.source.child(parts, 2));
                const uint32_t inventory_begin = world.actors.inventory_offsets[actor_row];
                const uint32_t inventory_end = world.actors.inventory_offsets[actor_row + 1];
                if (good_index >= inventory_end - inventory_begin)
                    throw std::runtime_error("Reclaimed route commodity is outside actor inventory");
                const uint32_t cell = inventory_begin + good_index;
                world.actors.inventory_export[cell] += quantity;
                world.mark_actor_trade_inventory_dirty(actor_row, good_index, true);
                if (key == "in_transit") world.change_transit_inventory(actor, good_index, -quantity);

                const size_t acquisition_index = key == "in_transit" ? 13 : 12;
                if (world.source.nodes[parts].count > acquisition_index) {
                    Row links = items(world, world.source.child(parts, acquisition_index));
                    if (links != missing && world.source.nodes[links].count > 0) {
                        if (acquisition_items == missing) {
                            acquisitions = world.new_list({});
                            world.set_attribute(actor, "trade_acquisition_lots", acquisitions);
                            acquisition_items = items(world, acquisitions);
                        }
                        for (uint32_t j = 0; j < world.source.nodes[links].count; ++j) {
                            Row link = world.resolve(world.source.child(links, j));
                            Row link_quantity = field_or_attribute(world, link, "quantity");
                            if (link_quantity == missing || world.source.is_null(link_quantity) ||
                                world.source.numeric(link_quantity) <= 0) continue;
                            std::vector<std::pair<Row, Row>> fields;
                            Row pairs = world.source.field(link, "items");
                            for (uint32_t k = 0; k < world.source.nodes[pairs].count; ++k) {
                                Row pair = world.source.child(pairs, k);
                                Row field_name = world.source.child(pair, 0);
                                const std::string_view name = world.source.string(field_name);
                                if (name == "good" || name == "quantity") continue;
                                fields.emplace_back(field_name, world.source.child(pair, 1));
                            }
                            fields.emplace_back(world.source.add_text("good"),
                                world.source.add_text(text_or_empty(world, good_property(world, commodity, "name"))));
                            fields.emplace_back(world.source.add_text("quantity"),
                                world.source.add_integer(static_cast<int64_t>(world.source.numeric(link_quantity))));
                            world.source.append_child(acquisition_items, world.new_dictionary(fields));
                        }
                    }
                }
            }
            world.source.replace_children(entries, kept);
        }
    }
}
}
