#include "market_imports.hpp"
#include "ordering.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
namespace {
Row object_property(const World& world, Row object, std::string_view key) {
    if (object == missing || world.source.is_null(object)) return missing;
    object = world.resolve(object);
    if (world.source.nodes[object].tag != 'o') return missing;
    Row direct = world.source.find(object, key);
    if (direct != missing) return direct;
    Row fields = world.source.find(object, "fields");
    return fields == missing ? missing : world.attribute(object, key);
}
Row value(const World& world, Row object, std::string_view key) {
    if (object == missing || world.source.is_null(object)) return missing;
    Row direct = object_property(world, object, key);
    if (direct != missing) return direct;
    object = world.resolve(object);
    Row type = world.source.find(object, "type");
    return type != missing && world.source.string(type) == "builtins.dict" ?
        world.dictionary_find(object, key) : missing;
}
Row sequence(const World& world, Row object) {
    if (object == missing || world.source.is_null(object)) return missing;
    object = world.resolve(object);
    return world.source.nodes[object].tag == 'l' ? object : world.source.field(object, "items");
}
std::string_view string_value(const World& world, Row object, std::string_view key) {
    Row row = value(world, object, key);
    return row == missing || world.source.is_null(row) ? std::string_view{} :
           world.source.string(row);
}
double number_value(const World& world, Row object, std::string_view key, double fallback = 0) {
    Row row = value(world, object, key);
    return row == missing || world.source.is_null(row) ? fallback : world.source.numeric(row);
}
bool bool_value(const World& world, Row object, std::string_view key) {
    Row row = value(world, object, key);
    return row != missing && !world.source.is_null(row) &&
        world.source.nodes[row].tag != 'f' && world.source.nodes[row].tag != 'n';
}
Row recipe(const World& world, Row region, std::string_view name) {
    Row recipes = value(world, region, "recipes");
    if (recipes == missing) return missing;
    Row entries = sequence(const_cast<World&>(world), recipes);
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i);
        Row key = world.resolve(world.source.child(pair, 0));
        Row good_name = object_property(world, key, "name");
        if (good_name == missing && world.source.nodes[key].tag == 's') good_name = key;
        if (good_name != missing && world.source.string(good_name) == name)
            return world.source.child(pair, 1);
    }
    return missing;
}
double buy_rate(const World& world, Row desk) {
    double mid = number_value(world, desk, "mid");
    double spread = number_value(world, desk, "spread");
    return mid * (1.0 - spread / 2.0);
}
double import_margin(uint64_t actor_id, uint32_t good) {
    constexpr uint64_t prime1 = 11400714785074694791ULL;
    constexpr uint64_t prime2 = 14029467366897019727ULL;
    constexpr uint64_t prime5 = 2870177450012600261ULL;
    uint64_t acc = prime5;
    for (uint64_t lane : {actor_id, uint64_t(good)}) {
        acc += lane * prime2;
        acc = (acc << 31) | (acc >> 33);
        acc *= prime1;
    }
    acc += 2 ^ (prime5 ^ 3527539ULL);
    int64_t signed_hash = static_cast<int64_t>(acc);
    uint64_t magnitude = signed_hash < 0 ? uint64_t(0) - acc : acc;
    return .05 + .05 * double(magnitude % 1000) / 1000.0;
}
double source_to_destination(const World& world, Row destination, Row source,
                             std::string_view source_name, std::string_view source_currency,
                             std::string_view destination_currency) {
    if (source_currency.empty() || destination_currency.empty()) return 1;
    if (source_currency == destination_currency) return 1;
    Row source_desks = value(world, source, "forex_desks");
    Row desk = source_desks == missing ? missing : world.dictionary_find(source_desks,
        string_value(world, destination, "name"));
    if (desk == missing) {
        Row legacy = value(world, source, "forex");
        if (legacy != missing && string_value(world, legacy, "other") == destination_currency)
            desk = legacy;
    }
    if (desk != missing && string_value(world, desk, "home") == source_currency &&
        string_value(world, desk, "other") == destination_currency) {
        double rate = buy_rate(world, desk);
        if (rate > 0) return 1.0 / rate;
    }
    Row destination_desks = value(world, destination, "forex_desks");
    desk = destination_desks == missing ? missing : world.dictionary_find(destination_desks, source_name);
    if (desk != missing && string_value(world, desk, "home") == destination_currency &&
        string_value(world, desk, "other") == source_currency) {
        double rate = buy_rate(world, desk);
        if (rate > 0) return rate;
    }
    return 1;
}
double import_ask(const World& world, Row destination, Row source, Row trader, Row lot,
                  uint32_t good_index, std::string_view good, double reference) {
    Row source_name_row = lot == missing ? missing : value(world, lot, "source_region");
    std::string_view source_name = source_name_row == missing || world.source.is_null(source_name_row) ?
        string_value(world, trader, "home_region") : world.source.string(source_name_row);
    if (source_name.empty()) source_name = string_value(world, source, "name");
    Row source_currency_row = lot == missing ? missing : value(world, lot, "source_currency");
    std::string_view source_currency = source_currency_row == missing || world.source.is_null(source_currency_row) ?
        string_value(world, trader, "home_currency") : world.source.string(source_currency_row);
    if (source_currency.empty()) source_currency = string_value(world, source, "home_currency");
    double source_cost = lot == missing ? -1 : number_value(world, lot, "unit_cost", -1);
    if (source_cost < 0) {
        Row actor = world.actor_row(trader);
        if (actor != missing && good_index < world.actors.inventory_offsets[actor + 1] -
                world.actors.inventory_offsets[actor])
            source_cost = world.actors.cost_basis[world.actors.inventory_offsets[actor] + good_index];
        else source_cost = 0;
    }
    if (source_cost <= .05) {
        Row source_recipe = recipe(world, source, good);
        source_cost = source_recipe == missing ? .05 : number_value(world, source_recipe, "price", .05);
    }
    double freight = lot == missing ? 0 : std::max(0.0, number_value(world, lot, "freight_per_unit", 0));
    double fx = source_to_destination(world, destination, source, source_name,
        source_currency, string_value(world, destination, "home_currency"));
    double landed = std::max(.05, source_cost) * fx + freight * fx;

    double statutory = 0, drawback = 0;
    Row institutions = value(world, destination, "_institutions");
    Row government = value(world, institutions, "gov");
    if (government != missing && !world.source.is_null(government) && world.flag(government, "import_tariff_enabled")) {
        statutory = std::max(0.0, number_value(world, government, "import_tariff_rate"));
        if (world.flag(government, "import_drawback_enabled"))
            drawback = std::clamp(number_value(world, government, "import_drawback_rate"), 0.0, 1.0);
    }
    std::string_view seller_currency = string_value(world, trader, "home_currency");
    if (seller_currency.empty()) seller_currency = source_currency;
    double effective = seller_currency ==
        string_value(world, destination, "home_currency") ? 0 : statutory * (1 - drawback);
    double break_even = landed / std::max(.05, 1 - effective);
    double margin = import_margin(world.source.integer(world.field(trader, "id")), good_index);
    Row dest_recipe = recipe(world, destination, good);
    double price = dest_recipe == missing ? reference : number_value(world, dest_recipe, "price", reference);
    double ask = break_even * (1 + margin);
    if (price > 0) ask = std::max(break_even, std::min(ask, price * 1.05));
    return std::max(.05, ask);
}
}

std::vector<double> in_transit_inventory(const World& world, Row region) {
    Row tile = world.regions.objects[region];
    Row routes = sequence(world, value(world, tile, "routes"));
    auto first_actor = world.actors.objects.begin() + world.regions.actor_offsets[region];
    auto end_actor = world.actors.objects.begin() + world.regions.actor_offsets[region + 1];
    auto first_stock = world.actors.inventory_offsets[world.regions.actor_offsets[region]];
    auto end_stock = world.actors.inventory_offsets[world.regions.actor_offsets[region + 1]];
    Row catalog = world.source.field(world.source.root, "goods");
    std::vector<double> holdings;
    auto add_route = [&](Row route) {
        Row shipments = sequence(world, value(world, route, "in_transit"));
        if (shipments == missing) return;
        for (uint32_t i = 0; i < world.source.nodes[shipments].count; ++i) {
            Row parts = sequence(world, world.source.child(shipments, i));
            Row trader = world.resolve(world.source.child(parts, 0));
            auto found = std::find(first_actor, end_actor, trader);
            if (found == end_actor) continue;
            Row good = world.source.child(parts, 1);
            auto name = string_value(world, good, "name");
            for (uint32_t g = 0; g < world.source.nodes[catalog].count; ++g) {
                Row entry = world.source.child(catalog, g);
                if (world.source.string(world.source.field(entry, "name")) != name) continue;
                auto commodity = world.source.integer(world.source.field(entry, "value"));
                auto actor = found - world.actors.objects.begin();
                auto offset = world.actors.inventory_offsets[actor] + commodity;
                if (offset < world.actors.inventory_offsets[actor + 1]) {
                    if (holdings.empty()) holdings.resize(end_stock - first_stock);
                    holdings[offset - first_stock] += world.source.numeric(world.source.child(parts, 2));
                }
                break;
            }
        }
    };
    if (routes == missing || !world.source.nodes[routes].count) {
        add_route(value(world, tile, "route"));
    } else {
        for (uint32_t i = 0; i < world.source.nodes[routes].count; ++i) {
            Row pair = world.source.child(routes, i);
            add_route(world.source.child(pair, 1));
        }
    }
    return holdings;
}

std::vector<MarketSellOrder> delivered_import_orders(const World& world, const ActorOrder& order, Row destination,
                                                      uint32_t good, std::string_view name,
                                                      double reference) {
    std::vector<MarketSellOrder> result;
    Row destination_name = world.attribute(destination, "name");
    std::string_view destination_text = destination_name == missing ? std::string_view{} :
        world.source.string(destination_name);
    Row neighbors = value(world, destination, "neighbors");
    if (neighbors == missing || world.source.is_null(neighbors)) return result;
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row source = world.regions.objects[region];
        if (source == destination || world.dictionary_find(neighbors,
                string_value(world, source, "name")) == missing) continue;
        for (Row member = world.regions.actor_offsets[region]; member < world.regions.actor_offsets[region + 1]; ++member) {
            Row actor = order.rows[member], trader = world.actors.objects[actor];
            if (!world.actors.alive[actor] || !world.flag(trader, "is_trader")) continue;
            Row assigned = value(world, trader, "destination_region");
            bool active_destination = assigned != missing && !world.source.is_null(assigned) &&
                                      world.resolve(assigned) == destination;
            std::vector<std::pair<int64_t, bool>> pools;
            if (active_destination) {
                if (good < world.actors.inventory_offsets[actor + 1] - world.actors.inventory_offsets[actor]) {
                    int64_t stock = static_cast<int64_t>(world.actors.inventory_foreign[
                        world.actors.inventory_offsets[actor] + good]);
                    if (stock > 0) pools.push_back({stock, false});
                }
            }
            Row parked_map = value(world, trader, "parked_foreign");
            if (parked_map != missing && !world.source.is_null(parked_map)) {
                Row bucket = world.dictionary_find(parked_map, destination_text);
                Row parked_items = bucket == missing ? missing : sequence(world, bucket);
                if (parked_items != missing && good < world.source.nodes[parked_items].count) {
                    int64_t stock = static_cast<int64_t>(world.source.numeric(world.source.child(parked_items, good)));
                    if (stock > 0) pools.push_back({stock, true});
                }
            }
            if (pools.empty()) continue;
            Row lots = sequence(world, value(world, trader, "import_lots"));
            for (const auto& pool : pools) {
                int64_t remaining = pool.first;
                if (lots != missing) {
                    for (uint32_t i = 0; i < world.source.nodes[lots].count && remaining > 0; ++i) {
                        Row lot = world.resolve(world.source.child(lots, i));
                        if (string_value(world, lot, "good") != name ||
                            string_value(world, lot, "destination") != destination_text ||
                            bool_value(world, lot, "parked") != pool.second) continue;
                        int64_t quantity = std::min<int64_t>(remaining,
                            static_cast<int64_t>(number_value(world, lot, "quantity")));
                        if (quantity <= 0) continue;
                        double ask = 0;
                        try { ask = import_ask(world, destination, source, trader, lot, good, name, reference); }
                        catch (const std::exception& error) {
                            throw std::runtime_error("Import quote failed for trader " +
                                std::to_string(world.actors.ids[actor]) + ": " + error.what());
                        }
                        result.push_back({actor, world.actors.ids[actor], quantity, ask, true, false, lot, pool.second});
                        remaining -= quantity;
                    }
                }
                if (remaining > 0) {
                    double ask = 0;
                    try { ask = import_ask(world, destination, source, trader, missing, good, name, reference); }
                    catch (const std::exception& error) {
                        throw std::runtime_error("Unlinked import quote failed for trader " +
                            std::to_string(world.actors.ids[actor]) + ": " + error.what());
                    }
                    result.push_back({actor, world.actors.ids[actor], remaining, ask, true, false,
                                      missing, pool.second});
                }
            }
        }
    }
    return result;
}
}
