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
                world.flag(object, "is_trader") || world.flag(object, "business_closed")) continue;
            double cash_left = number(world, object, "remainingCash", world.actors.cash[actor]);
            double deposit = banks.deposit_balance(bank, object);
            if (deposit > 0 && cash_left < reference * desired) {
                double withdrawal = std::min(deposit, reference * desired - cash_left);
                banks.withdraw(world, bank, object, withdrawal);
                cash_left += withdrawal;
            }
            auto inputs = rules.inputs(world, consumption, actor, good, reference, food_price,
                                      cash_left, desired);
            int64_t bid = integer_quantity(goods_bid(inputs));
            if (bid > 0) {
                Row remaining = world.attribute(object, "remainingCash");
                double reserved = std::max(0.0, cash_left - bid * reference);
                if (remaining == missing) world.set_attribute(object, "remainingCash", world.source.add_number(reserved));
                else world.source.set_number(remaining, reserved);
                total_bids += bid;
                buyers.push_back({actor, world.actors.ids[actor], bid,
                                  market_base_bid_limit(reference, 2, 0, false), cash_left});
            }
            int64_t offer = integer_quantity(goods_offer(inputs));
            if (offer > 0) {
                double ask = reference;
                if (inputs.output_good)
                    ask = market_ask_terms(reference, inputs.stock,
                        dict_number(world, current_recipe, "maxinv", 10),
                        nutrition.hunger(actor), lower, upper).price;
                total_asks += offer;
                sellers.push_back({actor, world.actors.ids[actor], offer, ask});
            }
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
        WorldMarketSettlement settlement(world, commodity_id(world, good), false, false);
        auto cleared = clear_local_live(std::move(sellers), std::move(buyers), total_bids,
            [&](Row actor) { return std::max(0.0, world.actors.cash[actor]); },
            [&](const MarketFill& fill) {
                double before = world.actors.cash[fill.seller];
                settlement.settle(fill);
                sales.record(region, turn, good, fill.buyer_id, fill.quantity);
                results.sale(world, fill.buyer, fill.seller, fill.quantity * fill.unit_price,
                             world.actors.cash[fill.seller] - before, true);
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
}
}
