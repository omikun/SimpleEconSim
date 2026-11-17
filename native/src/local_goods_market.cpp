#include "local_goods_market.hpp"
#include "market_clearing.hpp"
#include "market_goods_orders.hpp"
#include "market_metrics.hpp"
#include "market_quotes.hpp"
#include "market_settlement.hpp"
#include "world_goods_orders.hpp"
#include "world_market_price.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace coc {
namespace {
std::string_view name_of(const World& world, Row value) {
    if (value == missing || world.source.is_null(value)) return {};
    if (world.source.nodes[value].tag == 's') return world.source.string(value);
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    return name == missing ? std::string_view{} : world.source.string(name);
}
double number(const World& world, Row object, std::string_view key, double fallback = 0) {
    Row value = world.attribute(object, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
uint32_t commodity_id(const World& world, std::string_view name) {
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row entry = world.source.child(goods, i);
        if (world.source.string(world.source.field(entry, "name")) == name)
            return world.source.integer(world.source.field(entry, "value"));
    }
    throw std::runtime_error("Unknown market commodity");
}
int64_t integer_quantity(double value) {
    if (!std::isfinite(value) || value <= 0) return 0;
    if (value >= double(std::numeric_limits<int64_t>::max())) throw std::runtime_error("Market order quantity overflow");
    return static_cast<int64_t>(value);
}
Row recipe_for(const World& world, Row region, std::string_view good) {
    Row recipes = world.source.field(world.resolve(world.field(world.regions.objects[region], "recipes")), "items");
    for (uint32_t i = 0; i < world.source.nodes[recipes].count; ++i) {
        Row pair = world.source.child(recipes, i);
        if (name_of(world, world.source.child(pair, 0)) == good) return world.source.child(pair, 1);
    }
    return missing;
}
Row recipe_for_tile(const World& world, Row tile, std::string_view good) {
    Row recipes = world.source.field(world.resolve(world.field(tile, "recipes")), "items");
    for (uint32_t i = 0; i < world.source.nodes[recipes].count; ++i) {
        Row pair = world.source.child(recipes, i);
        if (name_of(world, world.source.child(pair, 0)) == good) return world.source.child(pair, 1);
    }
    return missing;
}
double wallet_good(const World& world, Row actor, std::string_view wallet, uint32_t good) {
    Row field = world.field(world.actors.objects[actor], wallet);
    if (field == missing || world.source.is_null(field)) return 0;
    Row values = world.source.field(world.resolve(field), "items");
    return good < world.source.nodes[values].count ? world.source.numeric(world.source.child(values, good)) : 0;
}
bool is_neighbor(const World& world, Row tile, Row other) {
    Row neighbors = world.field(tile, "neighbors");
    if (neighbors == missing || world.source.is_null(neighbors)) return false;
    Row items = world.source.field(world.resolve(neighbors), "items");
    auto other_name = name_of(world, world.field(other, "name"));
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row key = world.source.child(world.source.child(items, i), 0);
        if (name_of(world, key) == other_name) return true;
    }
    return false;
}
Row trader_destination(const World& world, Row object, Row tile) {
    Row destination = world.attribute(object, "destination_region");
    if (destination == missing || world.source.is_null(destination)) destination = world.attribute(tile, "destination_region");
    return destination == missing || world.source.is_null(destination) ? missing : world.resolve(destination);
}
double destination_fx_rate(const World& world, Row source, Row destination) {
    auto home_currency = name_of(world, world.attribute(source, "home_currency"));
    auto foreign_currency = name_of(world, world.attribute(destination, "home_currency"));
    if (home_currency.empty() || foreign_currency.empty() || home_currency == foreign_currency) return 1;
    Row desks = world.attribute(source, "forex_desks");
    auto destination_name = name_of(world, world.field(destination, "name"));
    Row desk = desks == missing || world.source.is_null(desks)
        ? missing : world.dictionary_find(desks, destination_name);
    if (desk == missing) return number(world, source, "exchange_rate", 1);
    double mid = number(world, desk, "mid", number(world, source, "exchange_rate", 1));
    double spread = number(world, desk, "spread", 0);
    return std::max(0.0, mid * (1 - spread / 2));
}
double destination_trade_fee(const World& world, Row destination, Row seller) {
    Row configured = world.attribute(destination, "_trade_fee_mult");
    if (configured != missing && !world.source.is_null(configured))
        return std::max(0.0, world.source.numeric(configured));
    double fee = number(world, destination, "_trade_fee_mult", .95);
    Row institutions = world.field(destination, "_institutions");
    Row government = world.attribute(institutions, "gov");
    if (government != missing && !world.source.is_null(government)) {
        government = world.resolve(government);
        if (world.flag(government, "trader_recycling_enabled"))
            fee *= 1 - std::clamp(number(world, government, "trader_recycling_rate"), 0.0, 1.0);
        auto seller_currency = name_of(world, world.attribute(seller, "home_currency"));
        auto destination_currency = name_of(world, world.attribute(destination, "home_currency"));
        if (!seller_currency.empty() && seller_currency != destination_currency &&
            world.flag(government, "import_tariff_enabled")) {
            double tariff = std::max(0.0, number(world, government, "import_tariff_rate"));
            double drawback = std::clamp(number(world, government, "import_drawback_rate"), 0.0, 1.0);
            fee *= 1 - tariff * (1 - drawback);
        }
    }
    return std::max(0.0, fee);
}
double dict_number(const World& world, Row object, std::string_view key, double fallback = 0) {
    Row value = world.dictionary_find(object, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
void ensure_reference(World& world, Row region, std::string_view good, double price) {
    Row tile = world.regions.objects[region], references = world.attribute(tile, "_price_ref");
    if (references == missing || world.source.is_null(references)) {
        references = world.new_dictionary();
        world.set_attribute(tile, "_price_ref", references);
    }
    Row items = world.source.field(world.resolve(references), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row key = world.source.child(world.source.child(items, i), 0);
        if ((world.source.nodes[key].tag == 's' && world.source.string(key) == good) ||
            (world.source.nodes[key].tag == 'o' && name_of(world, world.source.find(key, "name")) == good)) return;
    }
    world.dictionary_put(references, good, world.source.add_number(std::max(.1, price)));
}
Row enum_cell(World& world, Row dictionary, std::string_view name) {
    if (dictionary == missing || world.source.is_null(dictionary)) return missing;
    Row items = world.source.field(world.resolve(dictionary), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row pair = world.source.child(items, i);
        if (name_of(world, world.source.child(pair, 0)) == name) return world.source.child(pair, 1);
    }
    return missing;
}
void clear_transport(World& world, MarketResults& results, MarketSales& sales,
                     Row region, uint64_t turn, RecordWriter* evidence) {
    Row tile = world.regions.objects[region], recipe = recipe_for(world, region, "transport");
    if (recipe == missing) return;
    uint32_t transport = commodity_id(world, "transport");
    double price = dict_number(world, recipe, "price", 1);
    double capacity = std::max(1.0, dict_number(world, recipe, "capacity", 1));
    double max_inventory = dict_number(world, recipe, "maxinv", 1);
    int64_t bids_total = 0, asks_total = 0;
    std::vector<MarketBuyOrder> buyers;
    std::vector<MarketSellOrder> sellers;
    for (Row actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
        Row object = world.actors.objects[actor];
        if (!world.actors.alive[actor]) continue;
        if (world.flag(object, "is_trader")) {
            double cargo = 0;
            Row goods = world.source.field(world.source.root, "goods");
            for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
                Row entry = world.source.child(goods, i);
                auto good = world.source.string(world.source.field(entry, "name"));
                if (good == "none" || good == "gov" || good == "transport") continue;
                cargo += wallet_good(world, actor, "inventory_export",
                    world.source.integer(world.source.field(entry, "value")));
            }
            double needed = cargo > 0 ? std::max(1.0, std::ceil(cargo / capacity)) : 0;
            double remaining = number(world, object, "remainingCash", world.actors.cash[actor]);
            double spendable = std::max(0.0, remaining - number(world, tile, "cost_of_living") * 5);
            int64_t bid = int64_t(std::max(0.0, std::min({needed, max_inventory,
                std::floor(spendable / std::max(.001, price))})));
            if (bid > 0) {
                bids_total += bid;
                buyers.push_back({actor, world.actors.ids[actor], bid, price, world.actors.cash[actor]});
                Row cash = world.attribute(object, "remainingCash");
                double reserved = std::max(0.0, remaining - bid * price);
                if (cash == missing) world.set_attribute(object, "remainingCash", world.source.add_number(reserved));
                else world.source.set_number(cash, reserved);
            }
        } else if (name_of(world, world.field(object, "output")) == "transport") {
            int64_t offer = integer_quantity(world.actors.inventory[world.actors.inventory_offsets[actor] + transport]);
            if (offer > 0) { asks_total += offer; sellers.push_back({actor, world.actors.ids[actor], offer, price}); }
        }
    }
    double ratio = asks_total > 0 ? double(bids_total) / asks_total : bids_total > 0 ? 5.0 : 1.0;
    Row food_recipe = recipe_for(world, region, "food");
    double food_price = food_recipe == missing ? 1 : dict_number(world, food_recipe, "price", 1);
    double input_units = dict_number(world, recipe, "numInput");
    double output_units = std::max(1.0, dict_number(world, recipe, "production", 1));
    double fundamental = input_units > 0
        ? input_units * (name_of(world, world.dictionary_find(recipe, "input")) == "food" ? food_price : 1) / output_units : 1;
    double floor = input_units > 0 ? fundamental * 1.10 : std::max(4 * food_price / output_units, .10);
    double before = price;
    if (bids_total == 0 && asks_total == 0) price = std::max(floor, price > fundamental * 1.05 ? price * .95 : price);
    else if (ratio >= 1) price *= 1.01 + .19 * std::min(1.0, (ratio - 1) / 5);
    else if (ratio < .2) price *= .90 + .05 * ratio / .2;
    else if (ratio < .5) price *= .95 + .05 * (ratio - .2) / .3;
    price = std::max({floor, price, .1});
    world.source.set_number(world.dictionary(recipe, "price"), price);
    Row reference = enum_cell(world, world.attribute(tile, "_price_ref"), "transport");
    if (reference != missing) world.source.set_number(reference, price);
    for (auto& order : buyers) order.limit = price;
    for (auto& order : sellers) order.limit = price;
    WorldMarketSettlement settlement(world, transport, false, false);
    auto cleared = clear_local_live(std::move(sellers), std::move(buyers), bids_total,
        [&](Row actor) { return std::max(0.0, world.actors.cash[actor]); },
        [&](const MarketFill& fill) {
            double before_cash = world.actors.cash[fill.seller];
            settlement.settle(fill);
            sales.record(region, turn, "transport", fill.buyer_id, fill.quantity);
            results.sale(world, fill.buyer, fill.seller, fill.quantity * fill.unit_price,
                         world.actors.cash[fill.seller] - before_cash, true);
            if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"market_sale\",\"region\":"
                << region << ",\"good\":\"transport\",\"purpose\":\"transport\",\"buyer_id\":"
                << fill.buyer_id << ",\"seller_id\":" << fill.seller_id << ",\"quantity\":" << fill.quantity
                << ",\"unit_price\":" << fill.unit_price << ",\"paid\":" << fill.quantity * fill.unit_price << "}\n";
        });
    settlement.save();
    record_market_metrics(world, region, "transport", turn, bids_total, asks_total,
                          cleared.units, cleared.units ? cleared.paid : price);
    (void)before;
}
}

void clear_local_goods(World& world, BankSettlement& banks, const Consumption& consumption,
                       const Nutrition& nutrition,
                       MarketResults& results, MarketSales& sales, Row region, uint64_t turn,
                       RecordWriter* evidence) {
    Row tile = world.regions.objects.at(region), bank = world.regions.banks.at(region);
    if (bank == missing) throw std::runtime_error("Local goods market requires a bank");
    WorldGoodsOrders rules(world, region);
    double food_price = number(world, tile, "food_price", 1);
    double lower = number(world, tile, "ASK_URGENCY_MIN", .7);
    double upper = number(world, tile, "ASK_URGENCY_MAX", 1.8);
    for (const auto& name : rules.market_goods()) {
        std::string_view good = name;
        if (good == "food" || good == "transport" || good == "none" || good == "gov") continue;
        Row current_recipe = recipe_for(world, region, good);
        if (current_recipe == missing) continue;
        Row import_only = world.dictionary_find(current_recipe, "import_only");
        if (import_only != missing && world.source.nodes[import_only].tag == 't') continue;
        bool active = false;
        for (Row actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
            if (!world.actors.alive[actor]) continue;
            Row object = world.actors.objects[actor];
            if (name_of(world, world.field(object, "output")) == good ||
                world.actors.inventory[world.actors.inventory_offsets[actor] + commodity_id(world, good)] > 0) {
                active = true; break;
            }
            Row output_recipe = recipe_for(world, region, name_of(world, world.field(object, "output")));
            if (output_recipe != missing && name_of(world, world.dictionary_find(output_recipe, "input")) == good) {
                active = true; break;
            }
        }
        if (!active) continue;
        ensure_reference(world, region, good, dict_number(world, current_recipe, "price", 1));
        WorldMarketPrice price(world, region, good);
        double reference = price.displayed();
        if (!std::isfinite(reference) || reference <= 0) continue;
        int64_t desired = good == "wood" ? 10 : good == "furniture"
            ? std::max<int64_t>(1, int64_t(16 / std::max(1.0, reference)))
            : std::max<int64_t>(1, int64_t(12 / std::max(1.0, reference)));
        std::vector<MarketBuyOrder> buyers;
        std::vector<MarketSellOrder> sellers;
        int64_t total_bids = 0, total_asks = 0;
        for (Row actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
            Row object = world.actors.objects[actor];
            if (!world.actors.alive[actor] || world.flag(object, "military_unit_id") ||
                world.flag(object, "business_closed")) continue;
            double cash_left = number(world, object, "remainingCash", world.actors.cash[actor]);
            double deposit = banks.deposit_balance(bank, object);
            if (deposit > 0 && cash_left < reference * desired) {
                double withdrawal = std::min(deposit, reference * desired - cash_left);
                banks.withdraw(world, bank, object, withdrawal);
                cash_left += withdrawal;
            }
            bool trader = world.flag(object, "is_trader");
            GoodsOrderInputs inputs{};
            int64_t bid = 0, offer = 0;
            double trader_limit = std::numeric_limits<double>::infinity();
            Row destination = missing;
            double foreign_net = 0, freight = 0;
            if (trader) {
                Row chosen = world.attribute(object, "trade_good");
                if (chosen != missing && !world.source.is_null(chosen) && name_of(world, chosen) != good) continue;
                destination = trader_destination(world, object, tile);
                if (destination != missing) {
                    Row remote_recipe = recipe_for_tile(world, destination, good);
                    double fx = destination_fx_rate(world, tile, destination);
                    foreign_net = remote_recipe == missing ? 0 : dict_number(world, remote_recipe, "price") * fx;
                    trader_limit = remote_recipe == missing ? 0 : foreign_net *
                        destination_trade_fee(world, destination, object);
                    Row transport = recipe_for(world, region, "transport");
                    freight = transport == missing ? 0 : dict_number(world, transport, "price") /
                        std::max(1.0, dict_number(world, transport, "capacity", 10));
                    trader_limit = std::max(0.0, trader_limit - freight);
                }
                double max_inventory = dict_number(world, current_recipe, "maxinv", 10);
                uint32_t id = commodity_id(world, good);
                double holding = world.actors.inventory[world.actors.inventory_offsets[actor] + id] +
                                 wallet_good(world, actor, "inventory_export", id) +
                                 wallet_good(world, actor, "inventory_foreign", id);
                double space = std::max(0.0, max_inventory - holding);
                double spendable = std::max(0.0, cash_left - number(world, tile, "cost_of_living") * 5);
                double margin = number(world, tile, "IMPORT_MARGIN_MIN", .05);
                if (space > 0 && spendable >= reference &&
                    (destination == missing || foreign_net > (reference + freight) * (1 + margin))) {
                    bid = integer_quantity(std::min(space, std::floor(spendable / reference)));
                }
                offer = integer_quantity(wallet_good(world, actor, "inventory_export", id));
                if (destination != missing && reference <= foreign_net * destination_trade_fee(world, destination, object)) offer = 0;
            } else {
                inputs = rules.inputs(world, consumption, actor, good, reference, food_price,
                                      cash_left, desired);
                bid = integer_quantity(goods_bid(inputs));
                offer = integer_quantity(goods_offer(inputs));
            }
            if (bid > 0) {
                Row remaining = world.attribute(object, "remainingCash");
                double reserved = std::max(0.0, cash_left - bid * reference);
                if (remaining == missing) world.set_attribute(object, "remainingCash", world.source.add_number(reserved));
                else world.source.set_number(remaining, reserved);
                total_bids += bid;
                buyers.push_back({actor, world.actors.ids[actor], bid,
                                  std::min(trader_limit, market_base_bid_limit(reference, 2, 0, false)), cash_left});
            }
            if (offer > 0) {
                double ask = reference;
                if (!trader && inputs.output_good)
                    ask = market_ask_terms(reference, inputs.stock,
                        dict_number(world, current_recipe, "maxinv", 10),
                        nutrition.hunger(actor), lower, upper).price;
                total_asks += offer;
                sellers.push_back({actor, world.actors.ids[actor], offer, ask});
            }
        }
        // Cargo already delivered to this tile joins the same price-sorted
        // local auction as household and producer stock. Cross-currency cargo
        // is left for the full FX/tariff settlement layer.
        Row local_currency = world.attribute(tile, "home_currency");
        for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
            if (!world.actors.alive[actor] || !world.flag(world.actors.objects[actor], "is_trader") ||
                world.actors.regions[actor] == region) continue;
            Row object = world.actors.objects[actor];
            Row destination = trader_destination(world, object, tile);
            if (destination != tile || !is_neighbor(world, tile,
                    world.regions.objects[world.actors.regions[actor]])) continue;
            Row home_currency = world.attribute(object, "home_currency");
            if (local_currency == missing || home_currency == missing) continue;
            uint32_t id = commodity_id(world, good);
            int64_t quantity = integer_quantity(wallet_good(world, actor, "inventory_foreign", id));
            if (quantity <= 0) continue;
            Row basis = world.source.field(world.resolve(world.field(object, "cost_basis")), "items");
            double source_cost = id < world.source.nodes[basis].count
                ? world.source.numeric(world.source.child(basis, id)) : 0;
            Row source_tile = world.regions.objects[world.actors.regions[actor]];
            Row source_recipe = recipe_for_tile(world, source_tile, good);
            double source_reference = source_recipe == missing ? reference :
                dict_number(world, source_recipe, "price", reference);
            double landed_cost = std::max(.05, source_cost > 0 ? source_cost : source_reference) *
                destination_fx_rate(world, source_tile, tile);
            Row transport_recipe = recipe_for(world, region, "transport");
            if (transport_recipe != missing) landed_cost += dict_number(world, transport_recipe, "price") /
                std::max(1.0, dict_number(world, transport_recipe, "capacity", 10));
            double effective_tariff = 0;
            Row institutions = world.field(tile, "_institutions");
            Row government = world.attribute(institutions, "gov");
            if (name_of(world, local_currency) != name_of(world, home_currency) &&
                government != missing && !world.source.is_null(government) &&
                world.flag(government, "import_tariff_enabled")) {
                double tariff = std::max(0.0, number(world, government, "import_tariff_rate"));
                double drawback = world.flag(government, "import_drawback_enabled")
                    ? std::clamp(number(world, government, "import_drawback_rate"), 0.0, 1.0) : 0;
                effective_tariff = tariff * (1 - drawback);
            }
            double ask = landed_cost / std::max(.05, 1 - effective_tariff) *
                (1 + number(world, tile, "IMPORT_MARGIN_MIN", .05));
            total_asks += quantity;
            sellers.push_back({actor, world.actors.ids[actor], quantity, ask, true});
        }
        double ratio = total_asks > 0 ? double(total_bids) / total_asks : total_bids > 0 ? 5.0 : 1.0;
        for (auto& buyer : buyers) {
            Row object = world.actors.objects[buyer.actor];
            auto output = name_of(world, world.field(object, "output"));
            Row output_recipe = recipe_for(world, region, output);
            Row input = output_recipe == missing ? missing : world.dictionary_find(output_recipe, "input");
            if (name_of(world, input) == good && output_recipe != missing) {
                double units = dict_number(world, output_recipe, "numInput");
                double output_units = dict_number(world, output_recipe, "production");
                if (units > 0 && output_units > 0) {
                    double payroll = number(world, object, "wage") *
                        world.source.nodes[world.source.field(world.resolve(world.field(object, "employees")), "items")].count;
                    double ceiling = std::max(0.0, (output_units * dict_number(world, output_recipe, "price") - payroll) / units);
                    buyer.limit = std::min(buyer.limit, ceiling);
                }
            }
            buyer.limit = std::min({buyer.limit, world.actors.cash[buyer.actor] / buyer.quantity,
                                    market_base_bid_limit(reference, ratio, 0, false)});
        }
        WorldMarketSettlement settlement(world, commodity_id(world, good), false, false, region);
        auto cleared = clear_local_live(std::move(sellers), std::move(buyers), total_bids,
            [&](Row actor) { return std::max(0.0, world.actors.cash[actor]); },
            [&](const MarketFill& fill) {
                double before = world.actors.cash[fill.seller];
                settlement.settle(fill);
                sales.record(region, turn, good, fill.buyer_id, fill.quantity);
                results.sale(world, fill.buyer, fill.seller, fill.quantity * fill.unit_price,
                             fill.imported ? settlement.seller_receipt(fill.seller)
                                           : world.actors.cash[fill.seller] - before,
                             true, fill.imported);
                if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"market_sale\",\"region\":"
                    << region << ",\"good\":\"" << good << "\",\"purpose\":\"local_goods\",\"buyer_id\":"
                    << fill.buyer_id << ",\"seller_id\":" << fill.seller_id << ",\"quantity\":" << fill.quantity
                    << ",\"unit_price\":" << fill.unit_price << ",\"paid\":" << fill.quantity * fill.unit_price << "}\n";
            });
        settlement.save();
        price.record(turn, cleared.units, cleared.paid);
        record_market_metrics(world, region, good, turn, total_bids, total_asks,
                              cleared.units, cleared.units ? cleared.paid : reference);
        if (total_bids == 0 && total_asks == 0) price.decay();
        else price.update(turn, ratio);
        price.save();
    }
    clear_transport(world, results, sales, region, turn, evidence);
}
}
