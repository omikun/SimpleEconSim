#include "trade_routes.hpp"
#include <algorithm>
#include <cmath>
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
    Row transit_ref = field_or_attribute(world, route, "in_transit");
    Row transit = items(world, transit_ref);
    if (transit == missing) return;
    bool frozen = world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded") ||
                  world.flag(route, "is_quarantined");
    std::vector<Row> keep;
    const uint32_t count = world.source.nodes[transit].count;
    keep.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        Row shipment = world.resolve(world.source.child(transit, i));
        Row fields = world.source.field(shipment, "items");
        if (world.source.nodes[fields].count < 4) throw std::runtime_error("Malformed route shipment");
        Row turns = world.source.child(fields, 3);
        if (!frozen) world.source.set_integer(turns, static_cast<int64_t>(world.source.integer(turns)) - 1);
        if (!frozen && static_cast<int64_t>(world.source.integer(turns)) <= 0) arrive(route, shipment);
        else keep.push_back(world.source.child(transit, i));
    }
    world.source.replace_children(transit, keep);
}

void TradeRoutes::arrive(Row route, Row shipment) {
    Row parts = world.source.field(shipment, "items");
    Row trader = world.resolve(world.source.child(parts, 0));
    Row good = world.resolve(world.source.child(parts, 1));
    Row quantity = world.source.child(parts, 2);
    Row destination = world.resolve(field_or_attribute(world, route, "dst"));
    auto trader_it = actor_rows.find(trader);
    if (trader_it == actor_rows.end()) throw std::runtime_error("Route trader is outside the world");
    Row index = good_property(world, good, "value");
    uint64_t good_index = world.source.integer(index);
    Row dest_name = world.attribute(destination, "name");
    Row trader_destination = field_or_attribute(world, trader, "destination_region");
    bool active = trader_destination != missing && !world.source.is_null(trader_destination) &&
                  world.resolve(trader_destination) == destination;
    Row lots = field_or_attribute(world, trader, "import_lots");
    std::vector<Row> lot_rows;
    Row lot_items = items(world, lots);
    if (lot_items != missing)
        for (uint32_t i = 0; i < world.source.nodes[lot_items].count; ++i)
            lot_rows.push_back(world.source.child(lot_items, i));
    if (active) {
        Row foreign = items(world, field_or_attribute(world, trader, "inventory_foreign"));
        Row cell = world.source.child(foreign, good_index);
        world.source.set_number(cell, world.source.numeric(cell) + world.source.numeric(quantity));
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
    Row lot = world.new_dictionary();
    auto copy_field = [&](std::string_view name, size_t index, Row fallback) {
        Row value = world.source.nodes[parts].count > index ? world.source.child(parts, index) : fallback;
        world.dictionary_put(lot, name, value);
    };
    copy_field("shipment_id", 5, world.source.add_null());
    copy_field("source_shipment_id", 9, world.source.add_null());
    world.dictionary_put(lot, "good", world.source.add_text(text_or_empty(world, good_property(world, good, "name"))));
    world.dictionary_put(lot, "destination",
                         world.source.add_text(std::string(text_or_empty(world, dest_name))));
    world.dictionary_put(lot, "quantity", world.source.add_integer(world.source.integer(quantity)));
    copy_field("unit_cost", 6, world.source.add_null());
    copy_field("freight_per_unit", 7, world.source.add_number(0));
    copy_field("source_currency", 8, world.source.add_null());
    copy_field("source_region", 10, world.source.add_null());
    copy_field("source_cost_status", 11, world.source.add_text("unknown_cost_basis"));
    copy_field("route_history", 12, world.source.add_collection('l', {}));
    copy_field("source_acquisitions", 13, world.source.add_collection('l', {}));
    world.dictionary_put(lot, "parked", world.source.add_boolean(!active));
    lot_rows.push_back(lot);
    if (lot_rows.size() > 500) lot_rows.erase(lot_rows.begin(), lot_rows.begin() + (lot_rows.size() - 500));
    set_list(trader, "import_lots", lot_rows);
}

void TradeRoutes::load_pending(Row route) {
    if (world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded") ||
        world.flag(route, "is_quarantined")) return;
    Row pending_ref = field_or_attribute(world, route, "pending");
    Row transit_ref = field_or_attribute(world, route, "in_transit");
    Row pending = items(world, pending_ref), transit = items(world, transit_ref);
    if (pending == missing || transit == missing) return;
    uint64_t depth = world.source.nodes[transit].count;
    int64_t base = static_cast<int64_t>(numeric_or(world, route, "base_delay", 1));
    int64_t capacity = std::max<int64_t>(1, static_cast<int64_t>(numeric_or(world, route, "capacity_per_unit", 10)));
    std::vector<Row> arrivals;
    for (uint32_t i = 0; i < world.source.nodes[pending].count; ++i) {
        Row posted = world.resolve(world.source.child(pending, i));
        Row values = world.source.field(posted, "items");
        std::vector<Row> entry;
        for (uint32_t j = 0; j < world.source.nodes[values].count; ++j)
            entry.push_back(world.source.child(values, j));
        while (entry.size() < 5) entry.push_back(world.source.add_null());
        int64_t delay = base + static_cast<int64_t>(depth / capacity);
        entry.insert(entry.begin() + 3, world.source.add_integer(delay));
        arrivals.push_back(world.new_list(entry));
        ++depth;
    }
    for (uint32_t i = 0; i < world.source.nodes[transit].count; ++i)
        arrivals.push_back(world.source.child(transit, i));
    world.source.replace_children(transit, arrivals);
    world.source.replace_children(pending, {});
}

void TradeRoutes::post_exports(uint64_t turn) {
    Row food = good_named("food");
    for (Row region_index = 0; region_index < world.regions.objects.size(); ++region_index) {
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
        Row gov = field_or_attribute(world, region, "gov");
        Row carrier = gov == missing || world.source.is_null(gov) ? missing :
            world.resolve(field_or_attribute(world, gov, "agent"));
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
            std::vector<Row> posted;
            for (uint32_t i = 0; i < world.source.nodes[pending].count; ++i)
                posted.push_back(world.source.child(pending, i));
            Row route_name = world.attribute(route, "name");
            for (Row good : goods) {
                auto good_name = text_or_empty(world, good_property(world, good, "name"));
                if (good_name.empty() || good_name == "none" || good_name == "gov" || good_name == "transport") continue;
                uint64_t index = world.source.integer(good_property(world, good, "value"));
                if (index >= world.source.nodes[exports].count) continue;
                Row cell = world.source.child(exports, index);
                int64_t quantity = static_cast<int64_t>(world.source.numeric(cell));
                if (quantity <= 0) continue;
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
                if (food != missing && world.resolve(good) == food && food_fraction < 1) {
                    export_quantity = static_cast<int64_t>(quantity * food_fraction);
                    world.source.set_integer(cell, quantity - export_quantity);
                    if (export_quantity < quantity) {
                        Row granary = field_or_attribute(world, region, "granary_stock");
                        double current = granary == missing ? 0 : world.source.numeric(granary);
                        world.set_attribute(region, "granary_stock", world.source.add_number(current + quantity - export_quantity));
                    }
                    export_quantity = std::min(permitted_quantity, export_quantity);
                } else export_quantity = permitted_quantity;
                if (export_quantity <= 0) continue;
                bool frozen = world.flag(route, "is_blocked_by_strike") || world.flag(route, "is_blockaded") ||
                              world.flag(route, "is_quarantined");
                if (frozen) continue;
                Row next_id_row = field_or_attribute(world, route, "_next_shipment_id");
                uint64_t next_id = next_id_row == missing ? 1 : world.source.integer(next_id_row);
                Row shipment_id = world.source.add_text(std::string(text_or_empty(world, route_name)) + ":" + std::to_string(next_id));
                world.set_attribute(route, "_next_shipment_id", world.source.add_integer(static_cast<int64_t>(next_id + 1)));
                double freight = carrier != missing && freight_unit > 0 ? freight_unit : 0;
                if (freight > 0) {
                    export_quantity = std::min<int64_t>(export_quantity,
                        static_cast<int64_t>(std::max(0.0, world.actors.cash[actor]) / freight));
                    if (export_quantity <= 0) continue;
                    double total = freight * export_quantity;
                    world.actors.cash[actor] -= total;
                    world.actors.cash_floating[actor] = 1;
                    auto carrier_row = actor_rows.find(carrier);
                    if (carrier_row != actor_rows.end()) {
                        world.actors.cash[carrier_row->second] += total;
                        world.actors.cash_floating[carrier_row->second] = 1;
                        world.source.set_number(world.field(carrier, "cash"), world.actors.cash[carrier_row->second]);
                    }
                    world.source.set_number(world.field(trader, "cash"), world.actors.cash[actor]);
                }
                world.source.set_number(cell, world.source.numeric(cell) - export_quantity);
                double unit_cost = costs != missing && index < world.source.nodes[costs].count ?
                    world.source.numeric(world.source.child(costs, index)) : 0;
                std::vector<Row> history{route_name};
                Row acquisitions = world.new_list({});
                Row entry = world.new_list({world.reference(trader), good,
                    world.source.add_integer(export_quantity), region_name, shipment_id,
                    world.source.add_number(unit_cost), world.source.add_number(freight), currency,
                    shipment_id, region_name, world.source.add_text(unit_cost > 0 ? "trader_cost_basis" : "unknown_cost_basis"),
                    world.new_list(history), acquisitions});
                posted.push_back(entry);
            }
            world.source.replace_children(pending, posted);
        }
    } catch (const std::exception& error) {
        throw std::runtime_error("Native route export phase failed in region " +
            std::to_string(region_index) + ": " + error.what());
      }
    }
}
}
