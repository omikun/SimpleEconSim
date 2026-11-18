#include "trade_routes.hpp"
#include "economic_ledger.hpp"
#include "market_results.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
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
Row good_property(const World& world, Row good, std::string_view key) {
    Row object = world.resolve(good);
    if (world.source.nodes[object].tag != 'o') return missing;
    Row value = world.source.find(object, key);
    if (value != missing) return value;
    Row fields = world.source.find(object, "fields");
    return fields == missing ? missing : world.source.find(fields, key);
}
}

TradeRoutes::TradeRoutes(World& state) : world(state) {
    Row list = world.source.field(world.source.root, "goods");
    Row values = world.source.nodes[list].tag == 'l' ? list : items(world, list);
    for (uint32_t i = 0; i < world.source.nodes[values].count; ++i) {
        Row good = world.resolve(world.source.child(values, i));
        goods.push_back(good);
    }
    for (Row i = 0; i < world.actors.objects.size(); ++i)
        actor_rows.emplace(world.actors.objects[i], i);
    try { collect_routes(); }
    catch (const std::exception& error) {
        throw std::runtime_error("Native route indexing failed: " + std::string(error.what()));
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
    Row name = world.attribute(destination, "name");
    Row routes_map = field_or_attribute(world, region, "routes");
    Row route = routes_map == missing || world.source.is_null(routes_map) ? missing :
        world.dictionary_find(routes_map, text_or_empty(world, name));
    if (route != missing && !world.source.is_null(route)) return world.resolve(route);
    route = field_or_attribute(world, region, "route");
    return route == missing || world.source.is_null(route) ? missing : world.resolve(route);
}

void TradeRoutes::repoint_traders() {
    for (size_t source_index = 0; source_index < world.regions.objects.size(); ++source_index) {
        Row source = world.regions.objects[source_index];
        Row neighbors = items(world, field_or_attribute(world, source, "neighbors"));
        if (neighbors == missing || !world.source.nodes[neighbors].count) continue;
        Row routes_map = field_or_attribute(world, source, "routes");
        double freight_base = 0;
        Row transport = recipe_named(source, "transport");
        if (transport != missing)
            freight_base = std::max(0.0, numeric_or(world, transport, "price", 0) /
                std::max(1.0, numeric_or(world, transport, "capacity", 10)));
        const double required_margin = std::max(0.0, numeric_or(world, source, "IMPORT_MARGIN_MIN", .05));
        const auto actor_begin = world.regions.actor_offsets[source_index];
        const auto actor_end = world.regions.actor_offsets[source_index + 1];
        std::unordered_map<uint64_t, int64_t> input_demand;
        for (Row actor_row = actor_begin; actor_row < actor_end; ++actor_row) {
            Row trader = world.actors.objects[actor_row];
            if (!world.flag(trader, "is_trader") || !world.actors.alive[actor_row]) continue;
            Row best_destination = missing, best_good = missing;
            double best_score = -1e18;
            for (uint32_t i = 0; i < world.source.nodes[neighbors].count; ++i) {
                Row pair = world.source.child(neighbors, i);
                Row name_row = world.source.child(pair, 0);
                const auto destination_name = text_or_empty(world, name_row);
                Row destination_ref = world.source.child(pair, 1);
                if (destination_ref == missing || world.source.is_null(destination_ref)) continue;
                Row destination = world.resolve(destination_ref);
                Row destination_recipes = items(world, field_or_attribute(world, destination, "recipes"));
                if (destination_recipes == missing) continue;
                Row route = routes_map == missing ? missing : world.dictionary_find(routes_map, destination_name);
                if (route == missing || world.source.is_null(route)) continue;
                route = world.resolve(route);
                if (world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded") ||
                    world.flag(route, "is_quarantined")) continue;
                double friction = edge_friction(source, destination, route);
                if (!std::isfinite(friction)) continue;
                freight_base = std::max(0.0, numeric_or(world,
                    recipe_named(source, "transport"), "price", 0) /
                    std::max(1.0, numeric_or(world, recipe_named(source, "transport"), "capacity", 10)));
                const double freight = freight_base * std::max(.2, friction);
                Row desk_map = field_or_attribute(world, source, "forex_desks");
                Row desk = desk_map == missing ? missing : world.dictionary_find(desk_map, destination_name);
                const double fx_rate = desk == missing ? 1 : numeric_or(world, desk, "mid", 1) *
                    (1 - numeric_or(world, desk, "spread", .02) / 2);
                Row gov = field_or_attribute(world, destination, "gov");
                if (gov == missing) {
                    Row institutions = field_or_attribute(world, destination, "_institutions");
                    gov = field_or_attribute(world, institutions, "gov");
                }
                double fee = .95;
                if (gov != missing && !world.source.is_null(gov) && world.flag(gov, "trader_recycling_enabled"))
                    fee *= 1 - std::clamp(numeric_or(world, gov, "trader_recycling_rate", 0), 0.0, 1.0);
                const auto source_currency = text_or_empty(world,
                    field_or_attribute(world, source, "home_currency"));
                const auto destination_currency = text_or_empty(world,
                    field_or_attribute(world, destination, "home_currency"));
                double effective_tariff = 0;
                if (gov != missing && !world.source.is_null(gov) && source_currency != destination_currency &&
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
                    const double local_price = numeric_or(world, source_recipe, "price", 0);
                    const double destination_price = numeric_or(world, destination_recipe, "price", 0);
                    if (local_price <= 0 || destination_price <= 0) continue;
                    const double net_receipt = destination_price * fx_rate * fee * (1 - effective_tariff);
                    const double unit_margin = net_receipt - local_price - freight;
                    const double threshold = local_price * required_margin;
                    if (unit_margin <= threshold) continue;
                    const uint64_t good_id = world.source.integer(good_property(world, good, "value"));
                    const uint64_t key = uint64_t(destination_ref) * 65536 + good_id;
                    auto demand = input_demand.find(key);
                    if (demand == input_demand.end()) {
                        int64_t requested = 0;
                        auto dest_index = std::find(world.regions.objects.begin(), world.regions.objects.end(), destination) - world.regions.objects.begin();
                        const auto producer_begin = world.regions.actor_offsets[dest_index];
                        const auto producer_end = world.regions.actor_offsets[dest_index + 1];
                        const auto good_name = name;
                        for (Row producer_row = producer_begin; producer_row < producer_end; ++producer_row) {
                            Row producer = world.actors.objects[producer_row];
                            if (!world.actors.alive[producer_row] || !world.flag(producer, "is_corporation")) continue;
                            Row output = field_or_attribute(world, producer, "output");
                            Row producer_recipe = recipe_named(destination,
                                text_or_empty(world, good_property(world, output, "name")));
                            if (producer_recipe == missing || text_or_empty(world,
                                good_property(world, field_or_attribute(world, producer_recipe, "input"), "name")) != good_name) continue;
                            Row employees = items(world, field_or_attribute(world, producer, "employees"));
                            const double target = numeric_or(world, producer_recipe, "numInput", 0) * 2 *
                                (1 + (employees == missing ? 0 : world.source.nodes[employees].count));
                            const double stock = world.actors.inventory[world.actors.inventory_offsets[producer_row] + good_id];
                            const double shortfall = std::max(0.0, target - stock);
                            const double affordable = std::max(0.0, world.actors.cash[producer_row]) /
                                std::max(.05, destination_price);
                            requested += static_cast<int64_t>(std::min(shortfall, affordable));
                        }
                        demand = input_demand.emplace(key, requested).first;
                    }
                    const double demand_bonus = std::min(local_price * .20,
                        local_price * .05 * demand->second);
                    const double score = unit_margin - threshold + demand_bonus;
                    if (score > best_score) {
                        best_score = score;
                        best_destination = destination;
                        best_good = good_object(destination, name);
                    }
                }
            }
            if (best_destination != missing && best_score > 0) {
                world.set_attribute(trader, "destination_region", world.reference(best_destination));
                if (best_good != missing) world.set_attribute(trader, "trade_good", best_good);
            }
        }
    }
}

void TradeRoutes::collect_routes() {
    std::unordered_set<Row> seen;
    for (Row region : world.regions.objects) {
        Row mapping = field_or_attribute(world, region, "routes");
        Row entries = items(world, mapping);
        if (entries != missing) {
            for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
                Row route = world.resolve(world.source.child(world.source.child(entries, i), 1));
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
    Row dest_name = world.attribute(destination, "name");
    Row trader_destination = field_or_attribute(world, trader, "destination_region");
    bool active = trader_destination != missing && !world.source.is_null(trader_destination) &&
                  world.resolve(trader_destination) == destination;
    if (active) {
        Row foreign = items(world, field_or_attribute(world, trader, "inventory_foreign"));
        Row cell = world.source.child(foreign, good_index);
        if (world.source.nodes[cell].tag == 'i') {
            world.source.set_integer(cell, world.source.integer(cell) + world.source.integer(quantity));
        } else {
            world.source.set_number(cell, world.source.numeric(cell) + world.source.numeric(quantity));
        }
    } else {
        Row parked = field_or_attribute(world, trader, "parked_foreign");
        if (parked == missing || world.source.is_null(parked)) {
            parked = world.new_dictionary();
            world.set_attribute(trader, "parked_foreign", parked);
        }
        Row bucket = world.dictionary_find(parked, text_or_empty(world, dest_name));
        if (bucket == missing) {
            std::vector<Row> zeros;
            for (size_t i = 0; i < goods.size(); ++i) zeros.push_back(world.source.add_integer(0));
            bucket = world.new_list(zeros);
            world.dictionary_put(parked, text_or_empty(world, dest_name), bucket);
        }
        Row bucket_items = items(world, bucket);
        Row cell = world.source.child(bucket_items, good_index);
        world.source.set_integer(cell, static_cast<int64_t>(world.source.integer(cell) +
                                                              world.source.integer(quantity)));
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
    Row home = missing;
    for (Row candidate : world.regions.objects)
        if (text_or_empty(world, world.attribute(candidate, "name")) == trader_home) {
            home = candidate;
            break;
        }
    if (home == missing) return 0;
    const auto region_name = text_or_empty(world, world.attribute(region, "name"));
    Row desks = field_or_attribute(world, home, "forex_desks");
    Row desk = desks == missing ? missing : world.dictionary_find(desks, region_name);
    if (desk == missing) {
        Row legacy = field_or_attribute(world, home, "forex");
        if (legacy != missing && text_or_empty(world,
                field_or_attribute(world, legacy, "other")) == text_or_empty(world,
                field_or_attribute(world, region, "home_currency"))) desk = legacy;
    }
    if (desk == missing) return 0;
    const double rate = numeric_or(world, desk, "mid", 1) *
                        (1 - numeric_or(world, desk, "spread", .02) / 2);
    return rate > 0 ? price * rate : 0;
}

void TradeRoutes::post_parked(Row route, Row trader, Row good, int64_t quantity, uint64_t turn) {
    if (world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded") ||
        world.flag(route, "is_quarantined")) return;
    Row source = world.resolve(field_or_attribute(world, route, "src"));
    Row source_name = world.attribute(source, "name");
    const std::string source_text(text_or_empty(world, source_name));
    const std::string good_name(text_or_empty(world, good_property(world, good, "name")));
    Row parked = field_or_attribute(world, trader, "parked_foreign");
    Row bucket = parked == missing ? missing : world.dictionary_find(parked, source_text);
    if (bucket == missing || world.source.is_null(bucket)) return;
    Row stock = items(world, bucket);
    const uint64_t good_index = world.source.integer(good_property(world, good, "value"));
    if (good_index >= world.source.nodes[stock].count) return;
    Row stock_cell = world.source.child(stock, good_index);
    quantity = std::min<int64_t>(quantity, static_cast<int64_t>(world.source.numeric(stock_cell)));
    if (quantity <= 0) return;
    world.source.set_integer(stock_cell, static_cast<int64_t>(world.source.integer(stock_cell)) - quantity);
    bool has_stock = false;
    for (uint32_t i = 0; i < world.source.nodes[stock].count; ++i) {
        if (world.source.numeric(world.source.child(stock, i)) != 0) {
            has_stock = true;
            break;
        }
    }
    if (!has_stock) world.dictionary_erase(parked, source_text);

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
    struct ParkedCargo { Row trader, source, target, stock; };
    const auto& regions = world.regions.objects;
    std::vector<std::vector<ParkedCargo>> cargo_by_region(regions.size());
    {
        // Build the work list before any writes to the snapshot text storage.
        std::unordered_map<std::string_view, Row> region_indices;
        region_indices.reserve(regions.size());
        for (Row i = 0; i < regions.size(); ++i)
            region_indices.emplace(text_or_empty(world, world.attribute(regions[i], "name")), i);
        for (Row actor = 0; actor < world.actors.objects.size(); ++actor) {
            Row trader = world.actors.objects[actor];
            if (!world.actors.alive[actor] || !world.flag(trader, "is_trader")) continue;
            Row buckets = items(world, field_or_attribute(world, trader, "parked_foreign"));
            if (buckets == missing || !world.source.nodes[buckets].count) continue;
            Row source_index = world.actors.regions[actor];
            Row source = regions[source_index];
            Row target = field_or_attribute(world, trader, "destination_region");
            if (target == missing || world.source.is_null(target)) continue;
            target = world.resolve(target);
            if (target == source) continue;
            for (uint32_t i = 0; i < world.source.nodes[buckets].count; ++i) {
                Row entry = world.source.child(buckets, i);
                auto parked_at = region_indices.find(world.source.string(world.source.child(entry, 0)));
                if (parked_at == region_indices.end() || parked_at->second == source_index ||
                    regions[parked_at->second] == target) continue;
                Row stock = items(world, world.source.child(entry, 1));
                if (stock != missing) cargo_by_region[parked_at->second].push_back({trader, source, target, stock});
            }
        }
    }
    for (Row i = 0; i < regions.size(); ++i) {
        if (cargo_by_region[i].empty()) continue;
        Row destination = regions[i];
        Row routes_map = field_or_attribute(world, destination, "routes");
        Row neighbors = field_or_attribute(world, destination, "neighbors");
        if (routes_map == missing || world.source.is_null(routes_map) ||
            neighbors == missing || world.source.is_null(neighbors)) continue;
        for (const auto& [trader, source, target, stock] : cargo_by_region[i]) {
            const auto target_name = text_or_empty(world, world.attribute(target, "name"));
            if (world.dictionary_find(neighbors, target_name) == missing) continue;
            Row route = world.dictionary_find(routes_map, target_name);
            if (route == missing || world.source.is_null(route)) continue;
            route = world.resolve(route);
            Row costs = items(world, field_or_attribute(world, trader, "cost_basis"));
            for (Row good : goods) {
                const auto name = text_or_empty(world, good_property(world, good, "name"));
                if (name == "none" || name == "gov" || name == "transport") continue;
                uint64_t index = world.source.integer(good_property(world, good, "value"));
                if (index >= world.source.nodes[stock].count) continue;
                int64_t quantity = static_cast<int64_t>(world.source.numeric(world.source.child(stock, index)));
                if (quantity <= 0) continue;
                double cost = costs != missing && index < world.source.nodes[costs].count ?
                    world.source.numeric(world.source.child(costs, index)) : 0;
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
    constexpr int64_t food_scale = 1000;
    auto food_units = [](double stock) { return std::llround(stock * food_scale); };
    for (size_t source_index = 0; source_index < world.regions.objects.size(); ++source_index) {
        Row source = world.regions.objects[source_index];
        Row neighbors = field_or_attribute(world, source, "neighbors");
        Row neighbor_rows = items(world, neighbors);
        if (neighbor_rows == missing) continue;
        Row desks = field_or_attribute(world, source, "forex_desks");
        for (uint32_t n = 0; n < world.source.nodes[neighbor_rows].count; ++n) {
            Row pair = world.source.child(neighbor_rows, n);
            Row destination = world.resolve(world.source.child(pair, 1));
            if (world.flag(destination, "wilderness")) continue;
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
            const size_t destination_index = std::find(world.regions.objects.begin(),
                world.regions.objects.end(), destination) - world.regions.objects.begin();
            const auto source_begin = world.regions.actor_offsets[source_index];
            const auto source_end = world.regions.actor_offsets[source_index + 1];
            const auto destination_begin = world.regions.actor_offsets[destination_index];
            const auto destination_end = world.regions.actor_offsets[destination_index + 1];
            for (Row trader_row = source_begin; trader_row < source_end; ++trader_row) {
                Row trader = world.actors.objects[trader_row];
                if (!world.flag(trader, "is_trader") ||
                    text_or_empty(world, field_or_attribute(world, trader, "home_region")) !=
                    text_or_empty(world, world.attribute(source, "name"))) continue;
                const size_t trader_cell = world.actors.inventory_offsets[trader_row] + food_index;
                int64_t trader_food = food_units(world.actors.inventory[trader_cell]);
                if (trader_food >= 8 * food_scale) continue;
                Row wallets = field_or_attribute(world, trader, "wallets");
                double balance = use_fx ? numeric_or(world, wallets, currency, 0) : world.actors.cash[trader_row];
                int64_t affordable = static_cast<int64_t>(std::clamp(std::floor(balance / price), 0.0, 8.0));
                int64_t to_buy = std::min(8 * food_scale - trader_food, affordable * food_scale);
                int64_t bought = 0;
                for (Row seller_row = destination_begin; seller_row < destination_end && bought < to_buy; ++seller_row) {
                    Row seller = world.actors.objects[seller_row];
                    if (world.flag(seller, "is_trader") ||
                        text_or_empty(world, good_property(world, world.field(seller, "output"), "name")) != "food") continue;
                    const size_t seller_cell = world.actors.inventory_offsets[seller_row] + food_index;
                    int64_t seller_food = food_units(world.actors.inventory[seller_cell]);
                    int64_t units = std::min(seller_food - 2 * food_scale, to_buy - bought);
                    if (units <= 0) continue;
                    double take = static_cast<double>(units) / food_scale;
                    const double amount = take * price;
                    const double wallet_before = numeric_or(world, wallets, currency, 0);
                    AwayFoodSale sale{source, destination, trader_row, seller_row, destination_currency,
                        food_name, turn, take, price, use_fx, world.actors.cash[trader_row], wallet_before,
                        world.actors.cash[seller_row], world.actors.inventory[trader_cell], world.actors.inventory[seller_cell]};
                    trader_food += units;
                    world.actors.inventory[seller_cell] = static_cast<double>(seller_food - units) / food_scale;
                    world.actors.inventory[trader_cell] = static_cast<double>(trader_food) / food_scale;
                    Row seller_inventory = items(world, field_or_attribute(world, seller, "inventory"));
                    Row trader_inventory = items(world, field_or_attribute(world, trader, "inventory"));
                    world.source.set_number(world.source.child(seller_inventory, food_index), world.actors.inventory[seller_cell]);
                    world.source.set_number(world.source.child(trader_inventory, food_index), world.actors.inventory[trader_cell]);
                    world.actors.cash[seller_row] += amount;
                    world.actors.cash_floating[seller_row] = 1;
                    world.source.set_number(world.field(seller, "cash"), world.actors.cash[seller_row]);
                    double wallet_after = wallet_before;
                    if (use_fx) {
                        wallet_after = std::max(0.0, wallet_before - amount);
                        world.dictionary_put(wallets, currency, world.source.add_number(wallet_after));
                    } else {
                        world.actors.cash[trader_row] -= amount;
                        world.actors.cash_floating[trader_row] = 1;
                        world.source.set_number(world.field(trader, "cash"), world.actors.cash[trader_row]);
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
                    bought += units;
                }
            }
        }
    }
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
        Row institutions = world.field(region, "_institutions");
        Row gov = field_or_attribute(world, institutions, "gov");
        Row carrier = gov == missing || world.source.is_null(gov) ? missing :
            field_or_attribute(world, gov, "agent");
        carrier = carrier == missing || world.source.is_null(carrier) ? missing : world.resolve(carrier);
        auto begin = world.regions.actor_offsets[region_index];
        auto end = world.regions.actor_offsets[region_index + 1];
        for (Row actor = begin; actor < end; ++actor) {
            Row trader = world.actors.objects[actor];
            if (!world.flag(trader, "is_trader") || !world.actors.alive[actor]) continue;
            Row destination = field_or_attribute(world, trader, "destination_region");
            Row route = missing;
            if (destination != missing && !world.source.is_null(destination)) {
                destination = world.resolve(destination);
                route = route_to(region, destination);
            } else {
                Row legacy = field_or_attribute(world, region, "route");
                if (legacy != missing && !world.source.is_null(legacy)) route = world.resolve(legacy);
            }
            if (route == missing) continue;
            Row exports = items(world, field_or_attribute(world, trader, "inventory_export"));
            Row costs = items(world, field_or_attribute(world, trader, "cost_basis"));
            if (exports == missing) continue;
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
                if (index >= world.source.nodes[exports].count) continue;
                Row cell = world.source.child(exports, index);
                int64_t quantity = static_cast<int64_t>(world.source.numeric(cell));
                if (quantity <= 0) continue;
                auto remove_export_stock = [&](int64_t units) {
                    if (world.source.nodes[cell].tag == 'i') {
                        auto stock = static_cast<int64_t>(world.source.integer(cell));
                        world.source.set_integer(cell, stock - units);
                    } else {
                        world.source.set_number(cell, world.source.numeric(cell) - units);
                    }
                };
                int64_t permitted_quantity = quantity;
                Row charter_values = items(world, field_or_attribute(world, region, "market_charters"));
                Row selected_charter = missing;
                if (charter_values != missing) {
                    for (uint32_t c = 0; c < world.source.nodes[charter_values].count; ++c) {
                        Row charter = world.resolve(world.source.child(charter_values, c));
                        Row charter_good = field_or_attribute(world, charter, "good");
                        if (text_or_empty(world, field_or_attribute(world, charter, "status")) != "active" ||
                            text_or_empty(world, field_or_attribute(world, charter, "type")) != "exclusive_route" ||
                            charter_good == missing || static_cast<uint64_t>(world.source.integer(charter_good)) != index ||
                            static_cast<int64_t>(numeric_or(world, charter, "start_turn", 0)) > static_cast<int64_t>(turn) ||
                            static_cast<int64_t>(numeric_or(world, charter, "expiry_turn", 0)) <= static_cast<int64_t>(turn))
                            continue;
                        if (selected_charter == missing) selected_charter = charter;
                        else {
                            Row candidate_id = field_or_attribute(world, charter, "id");
                            Row selected_id = field_or_attribute(world, selected_charter, "id");
                            bool earlier = false;
                            if (candidate_id != missing && selected_id != missing &&
                                world.source.nodes[candidate_id].tag == world.source.nodes[selected_id].tag) {
                                if (world.source.nodes[candidate_id].tag == 's')
                                    earlier = world.source.string(candidate_id) < world.source.string(selected_id);
                                else earlier = world.source.numeric(candidate_id) < world.source.numeric(selected_id);
                            }
                            if (earlier) selected_charter = charter;
                        }
                    }
                }
                if (selected_charter != missing) {
                    Row sponsor = field_or_attribute(world, selected_charter, "sponsor_id");
                    uint64_t sponsor_id = sponsor == missing ? UINT64_MAX : world.source.integer(sponsor);
                    Row owner = field_or_attribute(world, trader, "owner");
                    auto owner_row = owner == missing || world.source.is_null(owner) ? actor_rows.end() :
                                     actor_rows.find(world.resolve(owner));
                    bool authorized = world.actors.ids[actor] == sponsor_id ||
                        (owner_row != actor_rows.end() && world.actors.ids[owner_row->second] == sponsor_id);
                    if (!authorized) {
                        double enforcement = std::clamp(numeric_or(world, selected_charter, "enforcement", .65), 0.0, 1.0);
                        permitted_quantity = static_cast<int64_t>(quantity * (1.0 - enforcement));
                        double opposition = numeric_or(world, selected_charter, "opposition", 0.0) +
                                            std::max(1.0, double(quantity - permitted_quantity) / 3.0);
                        world.dictionary_put(selected_charter, "opposition", world.source.add_number(opposition));
                    }
                }
                int64_t export_quantity = quantity;
                if (good == food) {
                    if (food_fraction < 1) {
                        export_quantity = static_cast<int64_t>(quantity * food_fraction);
                        int64_t retained = quantity - export_quantity;
                        remove_export_stock(retained);
                        Row granary = field_or_attribute(world, region, "granary_stock");
                        double current = granary == missing ? 0 : world.source.numeric(granary);
                        world.set_attribute(region, "granary_stock", world.source.add_number(current + retained));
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
                double unit_cost = costs != missing && index < world.source.nodes[costs].count ?
                    world.source.numeric(world.source.child(costs, index)) : 0;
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
                    world.actors.cash[actor] -= total;
                    world.actors.cash_floating[actor] = 1;
                    world.source.set_number(world.field(trader, "cash"), world.actors.cash[actor]);

                    Row carrier_cash = world.field(carrier, "cash");
                    auto carrier_row = actor_rows.find(carrier);
                    if (carrier_row == actor_rows.end()) {
                        world.source.set_number(carrier_cash, world.source.numeric(carrier_cash) + total);
                    } else {
                        Row recipient = carrier_row->second;
                        world.actors.cash[recipient] += total;
                        world.actors.cash_floating[recipient] = 1;
                        world.source.set_number(carrier_cash, world.actors.cash[recipient]);
                    }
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
}
