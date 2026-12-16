#include "local_goods_market.hpp"
#include "corporate_governance.hpp"
#include "tool_durability.hpp"
#include "graph_helpers.hpp"
#include "market_clearing.hpp"
#include "market_goods_orders.hpp"
#include "market_metrics.hpp"
#include "market_quotes.hpp"
#include "market_settlement.hpp"
#include "market_imports.hpp"
#include "ordering.hpp"
#include "python_floor_divide.hpp"
#include "world_goods_orders.hpp"
#include "world_market_price.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace coc {
namespace {
std::string_view name_of(const World& world, Row value) {
    return graph_enum_name(world, value);
}
double number(const World& world, Row object, std::string_view key, double fallback = 0) {
    return graph_region_or_attr_number(world, object, key, fallback);
}
uint32_t commodity_id(const World& world, std::string_view name) {
    Row id = world.commodity_id(name);
    if (id == missing) throw std::runtime_error("Unknown market commodity");
    return id;
}
int64_t integer_quantity(double value) {
    if (!std::isfinite(value) || value <= 0) return 0;
    if (value >= double(std::numeric_limits<int64_t>::max())) throw std::runtime_error("Market order quantity overflow");
    return static_cast<int64_t>(value);
}
Row recipe_for(const World& world, Row region, std::string_view good) {
    return world.region_recipe(region, world.commodity_id(good));
}
Row recipe_for_tile(const World& world, Row tile, std::string_view good) {
    return world.region_recipe(world.region_row(tile), world.commodity_id(good));
}
Row trader_destination(const World& world, Row object, Row tile) {
    const Row actor = world.actor_row(object);
    if (actor != missing && world.actors.destination_regions[actor] != missing)
        return world.regions.objects[world.actors.destination_regions[actor]];
    Row destination = world.attribute(tile, "destination_region");
    return destination == missing || world.source.is_null(destination) ? missing : world.resolve(destination);
}
double destination_fx_rate(const World& world, Row source, Row destination, double fallback) {
    Row desks = world.attribute(source, "forex_desks");
    auto destination_name = name_of(world, world.field(destination, "name"));
    Row desk = desks == missing || world.source.is_null(desks)
        ? missing : world.dictionary_find(desks, destination_name);
    if (desk == missing || world.source.is_null(desk)) {
        auto src_cur = name_of(world, world.attribute(source, "home_currency"));
        auto dst_cur = name_of(world, world.attribute(destination, "home_currency"));
        if (!src_cur.empty() && src_cur == dst_cur) return 1.0;
        if (desks != missing && !world.source.is_null(desks) && !dst_cur.empty()) {
            Row items = world.source.field(world.resolve(desks), "items");
            for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
                Row d = world.resolve(world.source.child(world.source.child(items, k), 1));
                if (name_of(world, world.attribute(d, "other")) == dst_cur) { desk = d; break; }
            }
        }
    }
    if (desk == missing || world.source.is_null(desk)) desk = world.attribute(source, "forex");
    if (desk == missing || world.source.is_null(desk)) return fallback;
    double mid = number(world, desk, "mid", fallback);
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
void clear_transport(World& world, MarketResults& results, const ActorOrder& order,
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
    for (Row member = world.regions.actor_offsets[region]; member < world.regions.actor_offsets[region + 1]; ++member) {
        Row actor = order.rows[member];
        Row object = world.actors.objects[actor];
        if (!world.actors.alive[actor]) continue;
        if (world.flag(object, "is_trader")) {
            double cargo = 0;
            Row goods = world.source.field(world.source.root, "goods");
            for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
                Row entry = world.source.child(goods, i);
                auto good = world.source.string(world.source.field(entry, "name"));
                if (good == "none" || good == "gov" || good == "transport") continue;
                cargo += world.actors.inventory_export[world.actors.inventory_offsets[actor] +
                    world.source.integer(world.source.field(entry, "value"))];
            }
            double needed = cargo > 0 ? std::max(1.0, std::ceil(cargo / capacity)) : 0;
            double remaining = world.actor_remaining_cash(actor, world.actors.cash[actor]);
            double spendable = std::max(0.0, remaining - number(world, tile, "cost_of_living") * 2);
            int64_t bid = int64_t(std::max(0.0, std::min({needed, max_inventory,
                std::floor(spendable / std::max(.001, price))})));
            if (bid > 0) {
                bids_total += bid;
                buyers.push_back({actor, world.actors.ids[actor], bid, price, world.actors.cash[actor]});
                double reserved = std::max(0.0, remaining - bid * price);
                world.set_attribute(object, "remainingCash", world.source.add_number(reserved));
            }
        } else if (world.actor_output_name(actor) == "transport") {
            int64_t offer = integer_quantity(world.actors.inventory[world.actors.inventory_offsets[actor] + transport]);
            if (offer > 0) { asks_total += offer; sellers.push_back({actor, world.actors.ids[actor], offer, price}); }
        }
    }
    WorldMarketPrice observations(world, region, "transport");
    if (bids_total == 0 && asks_total == 0) {
        observations.decay();
        observations.save();
        record_market_chart_ratio(world, region, "transport", turn, 5.0);
        return;
    }
    double ratio = asks_total > 0 ? double(bids_total) / asks_total : 5.0;
    double food_price = number(world, tile, "food_price", 1);
    double input_units = dict_number(world, recipe, "numInput");
    double output_units = dict_number(world, recipe, "production", 1);
    double fundamental = 1;
    if (input_units > 0 && output_units > 0) {
        auto input_name = name_of(world, world.dictionary_find(recipe, "input"));
        Row input = recipe_for(world, region, input_name);
        if (input != missing) fundamental = input_units * dict_number(world, input, "price") / output_units;
    }
    const bool low_floor = world.flag(tile, "era1_2_tech_enabled");
    double floor = low_floor
        ? (input_units > 0 ? std::max(0.01, fundamental * 1.10) : 0.01)
        : (input_units > 0 ? fundamental * 1.10 : std::max(4 * food_price / std::max(1.0, output_units), .10));
    if (ratio >= 1) price *= 1.01 + .19 * std::min(1.0, (ratio - 1) / 5);
    else if (ratio < .2) price *= .90 + .05 * ratio / .2;
    else if (ratio < .5) price *= .95 + .05 * (ratio - .2) / .3;
    price = std::max({floor, price, low_floor ? 0.01 : 0.1});
    const double cap_scale = low_floor ? world.region_cpi(region) : std::max(1.0, food_price);
    const double transport_cap = std::max(floor, (low_floor ? 50.0 : 25.0) * std::max(1.0, cap_scale));
    price = std::min(price, transport_cap);
    world.source.set_number(world.dictionary(recipe, "price"), price);
    for (auto& order : buyers) order.limit = price;
    for (auto& order : sellers) order.limit = price;
    WorldMarketSettlement settlement(world, transport, false, false);
    auto cleared = clear_local_live(std::move(sellers), std::move(buyers), bids_total,
        [&](Row actor) { return std::max(0.0, world.actors.cash[actor]); },
        [&](const MarketFill& fill) {
            double receipt = settlement.settle(fill, turn);
            results.sale(world, fill.buyer, fill.seller, fill.quantity * fill.unit_price,
                         receipt, true);
            if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"market_sale\",\"region\":"
                << region << ",\"good\":\"transport\",\"purpose\":\"transport\",\"buyer_id\":"
                << fill.buyer_id << ",\"seller_id\":" << fill.seller_id << ",\"quantity\":" << fill.quantity
                << ",\"unit_price\":" << fill.unit_price << ",\"paid\":" << fill.quantity * fill.unit_price << "}\n";
        });
    settlement.save();
    observations.record(turn, cleared.units, cleared.paid);
    observations.save();
    record_market_metrics(world, region, "transport", turn, bids_total, asks_total,
                          cleared.units, cleared.paid, MarketSamples::Volume);
}
}

double market_foreign_sale_value(const World& world, Row region, Row actor, std::string_view good) {
    Row tile = world.regions.objects[region];
    Row destination = trader_destination(world, actor, tile);
    if (destination == missing) return 0;
    Row recipe = recipe_for_tile(world, destination, good);
    if (recipe == missing) return 0;
    return dict_number(world, recipe, "price") * destination_fx_rate(world, tile, destination,
        number(world, tile, "exchange_rate", 1)) *
        destination_trade_fee(world, destination, actor);
}

double market_resale_limit(const World& world, Row region, Row actor, std::string_view good) {
    if (trader_destination(world, actor, world.regions.objects[region]) == missing)
        return std::numeric_limits<double>::infinity();
    Row transport = recipe_for(world, region, "transport");
    double freight = transport == missing ? 0 : dict_number(world, transport, "price") /
        std::max(1.0, dict_number(world, transport, "capacity", 10));
    return std::max(0.0, market_foreign_sale_value(world, region, actor, good) - freight);
}

std::vector<LocalGoodsOrders> prepare_local_goods(World& world, BankSettlement& banks,
    const Consumption& consumption, const Nutrition& nutrition, const ActorOrder& order, Row region, uint64_t turn) {
    Row tile = world.regions.objects.at(region), bank = world.regions.banks.at(region);
    if (bank == missing) throw std::runtime_error("Local goods market requires a bank");
    WorldGoodsOrders rules(world, region);
    double food_price = number(world, tile, "food_price", 1);
    double lower = number(world, tile, "ASK_URGENCY_MIN", .7);
    double upper = number(world, tile, "ASK_URGENCY_MAX", 1.8);
    const auto transit_stock = in_transit_inventory(world, region);
    std::vector<LocalGoodsOrders> markets;
    std::vector<std::string> names;
    if (world.flag(tile, "era1_2_tech_enabled")) {
        names = {"iron_ore", "iron", "coal", "tools", "wood", "furniture"};
    } else {
        names = {"wood", "furniture"};
    }
    for (const auto& name : rules.market_goods())
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    for (const auto& name : names) {
        std::string_view good = name;
        if (good == "food" || good == "transport" || good == "none" || good == "gov") continue;
        Row current_recipe = recipe_for(world, region, good);
        if (current_recipe == missing) continue;
        Row import_only = world.dictionary_find(current_recipe, "import_only");
        if (import_only != missing && world.source.nodes[import_only].tag == 't') continue;
        uint32_t commodity = commodity_id(world, good);
        double reference = dict_number(world, current_recipe, "price", 1);
        if (!std::isfinite(reference) || reference <= 0) continue;
        bool active = good == "wood" || good == "furniture";
        for (Row member = world.regions.actor_offsets[region]; !active && member < world.regions.actor_offsets[region + 1]; ++member) {
            Row actor = order.rows[member];
            if (!world.actors.alive[actor]) continue;
            if (world.actor_output_name(actor) == good ||
                world.actors.inventory[world.actors.inventory_offsets[actor] + commodity] > 0) {
                active = true; break;
            }
            Row output_recipe = recipe_for(world, region, world.actor_output_name(actor));
            if (output_recipe != missing && name_of(world, world.dictionary_find(output_recipe, "input")) == good) {
                active = true; break;
            }
        }
        std::vector<MarketSellOrder> imports;
        if (world.regional_trade_enabled)
            imports = delivered_import_orders(world, order, tile, commodity, good, reference);
        active = active || !imports.empty();
        if (!active) continue;
        ensure_reference(world, region, good, reference);
        int64_t desired = good == "wood" ? 10 : good == "furniture"
            ? std::max<int64_t>(1, int64_t(16 / std::max(1.0, reference)))
            : std::max<int64_t>(1, int64_t(12 / std::max(1.0, reference)));
        auto& market = markets.emplace_back(LocalGoodsOrders{name, commodity, reference, 0, 0, {}, {}});
        const bool tech_en = world.flag(tile, "era1_2_tech_enabled");
        for (Row member = world.regions.actor_offsets[region]; member < world.regions.actor_offsets[region + 1]; ++member) {
            Row actor = order.rows[member];
            Row object = world.actors.objects[actor];
            if (!world.actors.alive[actor] || world.flag(object, "military_unit_id")) continue;
            // Dependent children (< 14) live in their parents' households and do not bid in non-food auctions
            if (tech_en && world.has_actor_role(actor, NativeChildRole)
                    && double(turn) - world.actors.birth_round[actor] < 14.0) continue;
            double cash_left = world.actor_remaining_cash(actor, world.actors.cash[actor]);
            double deposit = banks.deposit_balance(bank, object);
            if (deposit > 0 && cash_left < reference * desired) {
                double withdrawal = std::min(deposit, reference * desired - cash_left);
                banks.withdraw(world, bank, object, withdrawal, {region, turn, "fund_market_bid"});
            }
            bool trader = world.flag(object, "is_trader");
            GoodsOrderInputs inputs{};
            int64_t bid = 0, offer = 0;
            double trader_limit = std::numeric_limits<double>::infinity();
            Row destination = missing;
            double foreign_net = 0, freight = 0;
            if (trader) {
                if (world.actors.trade_good_present[actor] &&
                    world.actors.trade_good_ids[actor] != commodity_id(world, good)) continue;
                trader_limit = market_resale_limit(world, region, object, good);
                const Row destination_row = world.actors.destination_regions[actor];
                destination = destination_row == missing ? missing : world.regions.objects[destination_row];
                if (destination != missing) {
                    Row remote_recipe = recipe_for_tile(world, destination, good);
                    double fx = destination_fx_rate(world, tile, destination, 1);
                    foreign_net = remote_recipe == missing ? 0 : dict_number(world, remote_recipe, "price") * fx;
                    Row transport = recipe_for(world, region, "transport");
                    freight = transport == missing ? 0 : dict_number(world, transport, "price") /
                        std::max(1.0, dict_number(world, transport, "capacity", 10));
                }
                double base_maxinv = dict_number(world, current_recipe, "maxinv", 10);
                if (good == "wood") base_maxinv = std::max(base_maxinv, 25.0);
                else if (good == "furniture") base_maxinv = std::max(base_maxinv, 12.0);
                const double cpi_scale = tech_en ? world.region_cpi(region) : std::max(0.01, food_price);
                int max_cap_mult = 5;
                if (tech_en) {
                    Row ul = world.attribute(tile, "unlocked_techs");
                    if (ul != missing && !world.source.is_null(ul)) {
                        Row uobj = world.resolve(ul);
                        Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
                        for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                            Row r = world.resolve(world.source.child(uitems, k));
                            if (world.source.nodes[r].tag != 's') continue;
                            auto ts = world.source.string(r);
                            if (ts == "railroads") max_cap_mult = std::max(max_cap_mult, 20);
                            else if (ts == "canals") max_cap_mult = std::max(max_cap_mult, 12);
                            else if (ts == "turnpikes") max_cap_mult = std::max(max_cap_mult, 8);
                        }
                    }
                }
                int cap_mult = std::clamp(1 + int(std::floor(std::max(0.0, cash_left) / std::max(20.0 * cpi_scale, 5.0 * std::max(0.01, reference)))), 1, max_cap_mult);
                double max_inventory = base_maxinv * cap_mult;
                auto stock_cell = world.actors.inventory_offsets[actor] + commodity;
                double holding = world.actors.inventory[stock_cell] +
                                 world.actors.inventory_export[stock_cell] +
                                 world.actors.inventory_foreign[stock_cell];
                if (!transit_stock.empty()) holding += transit_stock[stock_cell];
                double space = std::max(0.0, max_inventory - holding);
                const uint32_t fg = uint32_t(world.commodity_id("food"));
                const double trader_food_inv = std::max(0.0, world.actors.inventory[world.actors.inventory_offsets[actor] + fg]);
                const double meal_reserve = std::max(0.0, 4.0 - trader_food_inv) * std::max(0.01, food_price);
                double spendable = std::max(0.0, cash_left - meal_reserve);
                double margin = number(world, tile, "IMPORT_MARGIN_MIN", .05);
                double max_fill_price = reference * 1.25;
                // Short-term trade credit (Bills of Exchange): borrowing cap doubles every 4 turns of clean payment (1x -> 2x -> 4x -> 8x)
                if (tech_en && bank != missing && !banks.is_frozen(bank) && space >= 1.0
                        && foreign_net > max_fill_price * (1.0 + margin) + freight) {
                    const double cur_rev = number(world, object, "_trader_revenue", 0.0);
                    const double prev_rev = number(world, object, "_trade_credit_prev_rev", 0.0);
                    int streak = int(number(world, object, "_trade_credit_streak", 0.0));
                    const double cur_debt = banks.loan_principal(object);
                    if (cur_rev > prev_rev + 1e-6) {
                        streak = std::min(12, streak + 1);
                    } else if (cur_debt > 0.0) {
                        streak = 0;
                    }
                    world.set_attribute(object, "_trade_credit_prev_rev", world.source.add_number(cur_rev));
                    world.set_attribute(object, "_trade_credit_streak", world.source.add_number(double(streak)));
                    const double credit_mult = std::pow(2.0, std::min(3, streak / 4));
                    const double equity_base = std::max(10.0 * cpi_scale, std::max(0.0, world.actors.cash[actor]) + banks.deposit_balance(bank, object));
                    const double max_credit = equity_base * credit_mult;
                    const double target_spend = space * max_fill_price;
                    if (spendable + 1e-6 < target_spend && cur_debt < max_credit && banks.lending_capacity(bank) > 0.0) {
                        const double need = target_spend - spendable;
                        const double allowed = std::min({need, max_credit - cur_debt, banks.lending_capacity(bank)});
                        if (allowed >= max_fill_price) {
                            const double borrowed = banks.issue_loan(world, bank, object, allowed, allowed, turn, region);
                            if (borrowed > 0.0) {
                                cash_left += borrowed;
                                spendable = std::max(0.0, cash_left - meal_reserve);
                                cap_mult = std::clamp(1 + int(std::floor(std::max(0.0, cash_left) / std::max(20.0 * cpi_scale, 5.0 * std::max(0.01, reference)))), 1, max_cap_mult);
                                space = std::max(0.0, base_maxinv * cap_mult - holding);
                            }
                        }
                    }
                }
                if (space > 0 && spendable >= max_fill_price && max_fill_price > 0 &&
                    (destination == missing || foreign_net > (reference + freight) * (1 + margin))) {
                    bid = integer_quantity(std::min(space, python_floor_divide(spendable, max_fill_price)));
                }
            } else {
                inputs = rules.inputs(world, consumption, actor, good, reference, food_price,
                                      cash_left, desired);
                bid = integer_quantity(goods_bid(inputs));
                offer = integer_quantity(goods_offer(inputs));
                if (tech_en && good == "tools" && bid == 0 && cash_left >= reference
                        && tool_durability::needs_tool_purchase(world, region, actor)) {
                    bid = 1;
                }
                // Smiths & smelters always bid for their core raw input (iron / iron_ore) when affordable
                if (tech_en && bid == 0 && cash_left >= reference) {
                    const auto a_out = world.actor_output_name(actor);
                    if ((good == "iron" && a_out == "tools") || (good == "iron_ore" && a_out == "iron")) {
                        bid = 1;
                    }
                }
                // Make-or-buy rule: vertically integrated corps skip open-market bids for
                // upstream inputs they can produce more cheaply in-house (unless stock is empty).
                if (tech_en && bid > 0 && world.has_actor_role(actor, CorporationRole)
                        && corporate_governance::prefers_internal_production(world, region, actor, good, reference)) {
                    const double have_g = world.actors.inventory[world.actors.inventory_offsets[actor] + commodity];
                    if (have_g >= 1.0) bid = 0;
                }
            }
            if (bid > 0 && !world.flag(object, "business_closed")) {
                double reserved = std::max(0.0, cash_left - bid * reference);
                world.set_attribute(object, "remainingCash", world.source.add_number(reserved));
                market.bids += bid;
                market.buyers.push_back({actor, world.actors.ids[actor], bid, trader_limit, cash_left});
            }
            if (offer > 0) {
                double ask = std::max(.05, reference);
                if (!trader && inputs.output_good)
                    ask = market_ask_terms(reference, inputs.stock,
                        dict_number(world, current_recipe, "maxinv", 10),
                        nutrition.hunger(actor), lower, upper).price;
                market.asks += offer;
                market.sellers.push_back({actor, world.actors.ids[actor], offer, ask});
            }
        }
        for (const auto& imported : imports) {
            if (imported.quantity > INT64_MAX - market.asks)
                throw std::runtime_error("Imported market ask total overflow");
            market.asks += imported.quantity;
            market.sellers.push_back(imported);
        }
    }
    return markets;
}

void clear_local_goods(World& world, BankSettlement& banks, const ActorOrder& order,
                       MarketResults& results, Row region, uint64_t turn, std::vector<LocalGoodsOrders> markets,
                       RecordWriter* evidence, TradeMarketSales* trade_sales) {
    for (auto& market : markets) {
        const auto& good = market.good;
        double reference = market.reference;
        int64_t total_bids = market.bids, total_asks = market.asks;
        WorldMarketPrice price(world, region, good);
        double ratio = total_asks > 0 ? double(total_bids) / total_asks : total_bids > 0 ? 5.0 : 1.0;
        const bool tech_en = world.flag(world.regions.objects[region], "era1_2_tech_enabled");
        auto compute_afford_cap = [&]() -> double {
            if (ratio <= 1.0 || total_bids <= 0) return 0.0;
            const bool is_consumer = (good == "wood" || good == "coal" || good == "furniture"
                                      || good == "cloth" || good == "tools");
            const bool is_industrial = (good == "wool" || good == "iron_ore" || good == "iron"
                                        || good == "cotton" || good == "nitrates");
            Row food_rec = recipe_for(world, region, "food");
            const double food_p = food_rec != missing ? std::max(0.01, dict_number(world, food_rec, "price", 1.0)) : 1.0;
            const double consumer_share = tech_en ? (good == "furniture" ? 0.25 : 0.15) : 1.0;
            const double luxury_share = tech_en ? 0.25 : 1.0;
            std::vector<double> caps;
            const Row rbegin = world.regions.actor_offsets[region];
            const Row rend = world.regions.actor_offsets[region + 1];
            if (is_consumer) {
                for (Row pos = rbegin; pos < rend; ++pos) {
                    Row a = world.regions.actor_roster[pos];
                    if (!world.actors.alive[a] || world.has_actor_role(a, GovernmentRole)
                        || world.has_actor_role(a, CorporationRole) || world.has_actor_role(a, TraderRole)) continue;
                    if (tech_en && world.has_actor_role(a, NativeChildRole)
                        && double(turn) - world.actors.birth_round[a] < 14.0) continue;
                    caps.push_back(std::max(0.0, world.actors.cash[a] - 2.0 * food_p) * consumer_share);
                }
            } else if (is_industrial) {
                for (Row pos = rbegin; pos < rend; ++pos) {
                    Row a = world.regions.actor_roster[pos];
                    if (!world.actors.alive[a] || world.has_actor_role(a, GovernmentRole)
                        || world.has_actor_role(a, TraderRole)) continue;
                    Row out_rec = recipe_for(world, region, world.actor_output_name(a));
                    Row in_node = out_rec == missing ? missing : world.dictionary_find(out_rec, "input");
                    if (name_of(world, in_node) != good) continue;
                    double cap = std::max(0.0, world.actors.cash[a]);
                    double units = dict_number(world, out_rec, "numInput");
                    double out_u = dict_number(world, out_rec, "production");
                    if (units > 0 && out_u > 0) {
                        double payroll = std::max(0.0, world.actor_wage(a) * world.employee_count(a));
                        double ceiling = std::max(0.0, (out_u * dict_number(world, out_rec, "price") - payroll) / units);
                        cap = std::min(cap, ceiling);
                    }
                    caps.push_back(cap);
                }
                if (caps.empty()) {
                    for (const auto& buyer : market.buyers)
                        caps.push_back(std::max(0.0, world.actors.cash[buyer.actor]) * consumer_share);
                }
            } else {
                // Luxury consumer goods: affluent households & lords on the tile
                for (Row pos = rbegin; pos < rend; ++pos) {
                    Row a = world.regions.actor_roster[pos];
                    if (!world.actors.alive[a] || world.has_actor_role(a, GovernmentRole)
                        || world.has_actor_role(a, CorporationRole) || world.has_actor_role(a, TraderRole)) continue;
                    if (tech_en && world.has_actor_role(a, NativeChildRole)
                        && double(turn) - world.actors.birth_round[a] < 14.0) continue;
                    if (world.actors.consumption_multiplier[a] <= 1.05 && !world.has_actor_role(a, LordRole)) continue;
                    caps.push_back(std::max(0.0, world.actors.cash[a] - 2.0 * food_p) * luxury_share);
                }
            }
            if (caps.empty()) return 0.0;
            std::sort(caps.begin(), caps.end());
            size_t idx = caps.size() < 4 ? caps.size() - 1 : (caps.size() * 3) / 4;
            if (idx >= caps.size()) idx = caps.size() - 1;
            return std::max(0.5, caps[idx]);
        };
        if (total_bids == 0 || total_asks == 0) {
            if (total_bids == 0 && total_asks == 0) {
                price.decay();
                record_market_chart_ratio(world, region, good, turn, ratio);
            } else {
                const double acap = compute_afford_cap();
                if (tech_en && total_asks == 0 && total_bids > 0) {
                    const double empty_cap = acap > 0.0
                        ? std::min(reference * 1.03, std::max(reference, acap * 0.85))
                        : reference * 1.03;
                    price.update(turn, std::min(ratio, 1.5), empty_cap);
                } else {
                    price.update(turn, ratio, acap);
                }
                record_market_metrics(world, region, good, turn, total_bids, total_asks, 0, reference,
                                      MarketSamples::None);
            }
            price.save();
            continue;
        }
        for (auto& buyer : market.buyers) {
            auto output = world.actor_output_name(buyer.actor);
            Row output_recipe = recipe_for(world, region, output);
            Row input = output_recipe == missing ? missing : world.dictionary_find(output_recipe, "input");
            double eff_base_limit = market_base_bid_limit(reference, ratio, 0, false);
            if (name_of(world, input) == good && output_recipe != missing) {
                double units = dict_number(world, output_recipe, "numInput");
                double output_units = dict_number(world, output_recipe, "production");
                if (units > 0 && output_units > 0) {
                    double payroll = std::max(0.0, world.actor_wage(buyer.actor) *
                        world.employee_count(buyer.actor));
                    double ceiling = std::max(0.0, (output_units * dict_number(world, output_recipe, "price") - payroll) / units);
                    buyer.limit = std::min(buyer.limit, ceiling);
                    // Allow profitable smiths/smelters to bid up scarce inputs (iron, iron_ore) up to +35%
                    if (tech_en && ceiling > reference * 1.15) {
                        eff_base_limit = std::max(eff_base_limit, std::min(ceiling * 0.85, reference * 1.35));
                    }
                }
            }
            buyer.limit = std::min({buyer.limit, world.actors.cash[buyer.actor] / buyer.quantity,
                                    eff_base_limit});
        }
        WorldMarketSettlement settlement(world, market.commodity, false, false, region, trade_sales, &banks);
        auto cleared = clear_local_live(std::move(market.sellers), std::move(market.buyers), total_bids,
            [&](Row actor) { return std::max(0.0, world.actors.cash[actor]); },
            [&](const MarketFill& fill) {
                double receipt = settlement.settle(fill, turn);
                results.sale(world, fill.buyer, fill.seller, fill.quantity * fill.unit_price,
                             receipt, true, fill.imported);
                if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"market_sale\",\"region\":"
                    << region << ",\"good\":\"" << good << "\",\"purpose\":\"local_goods\",\"buyer_id\":"
                    << fill.buyer_id << ",\"seller_id\":" << fill.seller_id << ",\"quantity\":" << fill.quantity
                    << ",\"unit_price\":" << fill.unit_price << ",\"paid\":" << fill.quantity * fill.unit_price << "}\n";
            });
        settlement.save();
        price.record(turn, cleared.units, cleared.paid);
        record_market_metrics(world, region, good, turn, total_bids, total_asks,
                              cleared.units, cleared.units ? cleared.paid : reference);
        // Under tech_en, if asks were posted but 0 units cleared, lower price so market can clear
        const double eff_ratio = (tech_en && total_asks > 0 && cleared.units == 0) ? 0.40 : ratio;
        price.update(turn, eff_ratio, compute_afford_cap());
        price.save();
    }
    clear_transport(world, results, order, region, turn, evidence);
}
}
