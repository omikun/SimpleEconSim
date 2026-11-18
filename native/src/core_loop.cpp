#include "core_loop.hpp"
#include "market_finance.hpp"
#include "market_journal.hpp"
#include "local_goods_market.hpp"
#include "market_metrics.hpp"
#include "market_quotes.hpp"
#include <cmath>
#include <algorithm>
#include <stdexcept>
#include <limits>
#include <unordered_map>

namespace coc {
CoreLoop::CoreLoop(World& state, bool market_preview) : world(state), random(world), cache(world, random),
    opening(world), nutrition(world), consumption(world), order(world), schedule(world),
    funds(world), banks(world, funds), institutions(world, funds), water(world), farms(world), households(world), wealth(world), charity(world, schedule), occupation(world),
    social(world), histories(world, schedule), closeout(world, schedule), work(world), actor_trace(world), market_results(world), market_sales(world),
    trade_market_sales(world),
    meal_market_preview(market_preview) {
    if (meal_market_preview) {
        Row goods = world.source.field(world.source.root, "goods");
        for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
            Row item = world.source.child(goods, i);
            Row name = world.source.field(item, "name");
            if (world.source.string(name) == "food") {
                food_good = world.source.integer(world.source.field(item, "value"));
                food_name = name;
            }
        }
        if (food_good == UINT32_MAX) throw std::runtime_error("Missing market food commodity");
    }
    turn = world.source.integer(world.source.field(world.source.root, "turn"));
    if (turn > uint64_t(INT64_MAX)) throw std::runtime_error("Native turn exceeds supported signed clock");
    Row previous = world.source.find(world.source.root, "native_execution");
    if (previous != missing && world.source.integer(world.source.field(previous, "version")) != 1)
        throw std::runtime_error("Unsupported native execution-cache version");
    if (previous == missing) previous = world.source.find(world.source.root, "native_core_preview");
    if (previous != missing) {
        Row values = world.source.find(previous, "wealth_cache_by_id");
        if (values == missing) throw std::runtime_error("Unsupported prototype wealth-cache layout");
        if (world.source.nodes[values].count != wealth.cached.size()) throw std::runtime_error("Wealth cache count mismatch");
        std::unordered_map<uint64_t, Row> rows;
        for (Row row = 0; row < world.actors.ids.size(); ++row) rows.emplace(world.actors.ids[row], row);
        std::vector<bool> assigned(rows.size());
        for (Row i = 0; i < wealth.cached.size(); ++i) {
            Row entry = world.source.child(values, i);
            auto found = rows.find(world.source.integer(world.source.child(entry, 0)));
            if (found == rows.end() || assigned[found->second]) throw std::runtime_error("Invalid wealth-cache actor identity");
            Row value = world.source.child(entry, 1);
            wealth.cached[found->second] = world.source.is_null(value) ? std::numeric_limits<double>::quiet_NaN() : world.source.numeric(value);
            assigned[found->second] = true;
        }
    }
    if (world.regional_trade_enabled) {
        try { trade_routes = std::make_unique<TradeRoutes>(world, funds, institutions, order); }
        catch (const std::exception& error) {
            throw std::runtime_error("Native route setup failed: " + std::string(error.what()));
        }
    }
    if (world.forex_enabled) forex_cycle = std::make_unique<ForexCycle>(world, order);
    for (Row region : world.regions.objects) settled.push_back(!world.flag(region, "wilderness"));
    for (const auto& group : schedule.groups) if (group.province != missing)
        for (Row region : group.regions) settled[region] = true;
    for (Row actor : world.actors.objects) update_multiplier.push_back(world.flag(actor, "alive") && !world.flag(actor, "is_corporation"));
    group_members.reserve(world.actors.ids.size());
}
void CoreLoop::step(RecordWriter& evidence) {
    if (turn == uint64_t(INT64_MAX)) throw std::runtime_error("Native turn clock exhausted");
    ++turn;
    if (meal_market_preview) market_results.begin();
    if (trade_routes) trade_routes->open_turn();
    water.allocate(turn);
    households.prepare(world, turn);
    farms.initialize(world, turn, water);
    std::unique_ptr<FarmMarketView> market_farms;
    if (meal_market_preview) {
        farms.save(world);
        market_farms = std::make_unique<FarmMarketView>(world, farms, turn);
        for (Row actor : world.actors.objects)
            world.set_attribute(actor, "food_purchased", world.source.add_integer(0));
    }
    opening.advance(world, turn);
    if (trade_routes) trade_routes->repoint_traders();
    actor_trace.begin(world, banks, nutrition, turn);
    for (const auto& need : opening.dependent_needs)
        if (settled[world.actors.regions[need.first]]) nutrition.set_need(need.first, need.second);
    nutrition.begin_records();
    institutions.flows.clear();
    for (size_t group_index = 0; group_index < schedule.groups.size(); ++group_index) {
        const auto& group = schedule.groups[group_index];
        group_members.clear();
        for (Row region : group.regions)
            for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i)
                group_members.push_back(order.rows[i]);
        charity.collect(world, banks, wealth, nutrition, order, institutions, group_index);
        for (Row region : group.regions) {
            if (!settled[region]) {
                histories.sample(world, nutrition, banks, order, opening, social, region, turn);
                continue;
            }
            cache.reset();
            std::unique_ptr<WorldMarketPrice> market_price;
            std::vector<int64_t> food_bids;
            std::vector<double> food_before_first_auction;
            int64_t local_food_bought = 0;
            int64_t food_market_bids = 0, food_market_asks = 0, public_food_bought = 0;
            double food_market_paid = 0, food_market_reference = 0;
            wealth.clear_region(world, region);
            histories.begin_region(world, banks, order, region);
            if (meal_market_preview) {
                prepare_market_finance(world, banks, order, households, nutrition, consumption, region, turn,
                                       opening.costs[region], &evidence, &market_results, &market_sales);
                wealth.refresh_loan_principles(world, region);
                market_price = std::make_unique<WorldMarketPrice>(world, region, "food");
                food_market_reference = market_price->displayed();
                auto orders = generate_meal_orders(world, order, households, nutrition, *market_farms,
                    banks, region, food_market_reference, food_good, FoodAuction::BeforePayroll);
                Row first_actor = world.regions.actor_offsets[region];
                food_bids.resize(world.regions.actor_offsets[region + 1] - first_actor);
                food_before_first_auction.resize(food_bids.size());
                for (const auto& bid : orders.buyers) {
                    food_bids[bid.actor - first_actor] = bid.quantity;
                    food_before_first_auction[bid.actor - first_actor] = nutrition.food_units(world, bid.actor);
                }
                for (const auto& row : orders.sellers) food_market_asks += row.quantity;
                WorldMarketSettlement settlement(world, food_good, true, false, region, &trade_market_sales, &banks);
                auto sale = clear_meal_orders(world, std::move(orders), settlement, &evidence, turn, &market_results);
                for (Row i = 0; i < food_bids.size(); ++i) if (food_bids[i] > 0)
                    food_before_first_auction[i] = std::max(0.0,
                        nutrition.food_units(world, first_actor + i) - food_before_first_auction[i]);
                local_food_bought = sale.units;
                food_market_paid = sale.paid;
                auto public_orders = institutions.food_market_orders(world, banks, region, 16,
                                                                      food_market_reference, turn);
                Row food_recipe = missing;
                Row recipe_items = world.source.field(world.resolve(world.field(world.regions.objects[region], "recipes")), "items");
                for (uint32_t i = 0; i < world.source.nodes[recipe_items].count; ++i) {
                    Row pair = world.source.child(recipe_items, i);
                    if (world.source.string(world.source.field(world.source.child(pair, 0), "name")) == "food")
                        food_recipe = world.source.child(pair, 1);
                }
                double max_food_inventory = food_recipe == missing ? 10 :
                    world.source.numeric(world.dictionary_find(food_recipe, "maxinv"));
                struct FoodSeller { Row actor; double ask; };
                std::vector<FoodSeller> sellers;
                for (Row member = world.regions.actor_offsets[region]; member < world.regions.actor_offsets[region + 1]; ++member) {
                    Row actor = order.rows[member];
                    double surplus = public_food_surplus(world, households, nutrition, *market_farms, actor);
                    if (surplus <= 0) continue;
                    Row object = world.actors.objects[actor];
                    double ask = food_market_reference;
                    if (world.source.string(world.source.field(world.field(object, "output"), "name")) == "food")
                        ask = market_ask_terms(food_market_reference,
                            world.actors.inventory[world.actors.inventory_offsets[actor] + food_good],
                            max_food_inventory, nutrition.hunger(actor), .7, 1.8).price;
                    sellers.push_back({actor, ask});
                }
                std::stable_sort(sellers.begin(), sellers.end(), [](const auto& a, const auto& b) { return a.ask > b.ask; });
                for (const auto& public_order : public_orders) {
                    int64_t remaining = public_order.quantity;
                    double public_cash = banks.liquid_cash(world, world.regions.banks[region], public_order.object);
                    for (const auto& seller : sellers) {
                        if (!remaining) break;
                        int64_t available = int64_t(public_food_surplus(world, households, nutrition, *market_farms, seller.actor));
                        int64_t affordable = food_market_reference > 0 ? int64_t(std::max(0.0, public_cash) / food_market_reference) : 0;
                        int64_t bought = std::min({remaining, available, affordable});
                        if (bought <= 0) continue;
                        double receipt = bought * food_market_reference;
                        institutions.settle_food_purchase(world, region, public_order, seller.actor,
                                                          bought, food_market_reference);
                        public_cash -= receipt;
                        market_results.public_income(seller.actor, receipt);
                        record_public_food_sale(world, turn, seller.actor,
                            public_order.charity ? std::nullopt : std::optional{public_order.buyer_id},
                            food_name, bought, food_market_reference, false);
                        public_food_bought += bought;
                        remaining -= bought;
                        evidence << "{\"turn\":" << turn << ",\"kind\":\"public_food_purchase\",\"region\":"
                            << region << ",\"buyer_id\":" << public_order.buyer_id << ",\"seller_id\":"
                            << world.actors.ids[seller.actor] << ",\"quantity\":" << bought
                            << ",\"unit_price\":" << food_market_reference << ",\"paid\":" << receipt << "}\n";
                    }
                }
                institutions.deposit_market_cash(world, banks, region);
                market_price->record(turn, sale.units, sale.paid);
                settlement.save();
                clear_local_goods(world, banks, consumption, nutrition, order, market_results,
                                  region, turn, &evidence, &trade_market_sales);
            }
            work.prepare(world, nutrition, occupation, order, region, turn);
            institutions.release_granary(world, nutrition, region, turn);
            if (trade_routes) trade_routes->post_exports(region, turn, &market_results);
            if (meal_market_preview) {
                // The meal auction happens after income and dispatch, before residents eat.
                auto orders = generate_meal_orders(world, order, households, nutrition, *market_farms,
                                                  banks, region, food_market_reference, food_good);
                Row first_actor = world.regions.actor_offsets[region];
                for (const auto& bid : orders.buyers) {
                    Row i = bid.actor - first_actor;
                    food_bids[i] = std::max(food_bids[i], bid.quantity + int64_t(food_before_first_auction[i]));
                }
                for (int64_t bid : food_bids) food_market_bids += bid;
                int64_t late_asks = 0;
                for (const auto& row : orders.sellers) if (!row.imported) late_asks += row.quantity;
                food_market_asks = std::max(food_market_asks, late_asks);
                WorldMarketSettlement settlement(world, food_good, true, true, region, &trade_market_sales, &banks);
                auto sale = clear_meal_orders(world, std::move(orders), settlement, &evidence, turn, &market_results);
                local_food_bought += sale.units;
                food_market_paid += sale.paid;
                market_price->record(turn, sale.units, sale.paid);
                double ratio = food_market_asks > 0 ? double(food_market_bids) / food_market_asks
                                                    : food_market_bids > 0 ? 5.0 : 1.0;
                if (food_market_asks == 0 && food_market_bids == 0) market_price->decay();
                else market_price->update(turn, ratio);
                market_price->save();
                settlement.save();
                record_market_metrics(world, region, "food", turn, food_market_bids,
                                      food_market_asks, local_food_bought + public_food_bought,
                                      local_food_bought ? food_market_paid : food_market_reference,
                                      true, local_food_bought);
                world.set_attribute(world.regions.objects[region], "_food_after_payroll_turn", world.source.add_integer(turn));
                world.set_attribute(world.regions.objects[region], "food_after_payroll_units", world.source.add_integer(sale.units));
            }
            histories.capture_deltas(world, banks, region);
            if (turn % 10 == 0) {
                for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
                    Row actor = order.rows[i];
                    if (!update_multiplier[actor]) continue;
                    double funds = wealth.value(world, banks, actor);
                    double cost = opening.costs[region];
                    consumption.set_multiplier(actor, funds > cost ? std::clamp(std::sqrt(funds / cost), 1.0, 10.0) : 1.0);
                }
            }
            institutions.provide_aid(world, nutrition, order, random, region, turn);
            emit_flows(evidence);
            order.shuffle_region(world, region, random);
            cache.reset();
            auto begin = world.regions.actor_offsets[region];
            auto end = world.regions.actor_offsets[region + 1];
            for (auto i = begin; i < end; ++i) {
                Row actor = order.rows[i];
                for (const auto& use : consumption.consume_nonfood(world, actor, cache)) {
                    evidence << "{\"turn\":" << turn << ",\"kind\":\"nonfood\",\"actor_id\":" << use.actor
                             << ",\"good\":" << use.good << ",\"before\":" << use.before << ",\"after\":" << use.after << "}\n";
                }
                if (const Meal* meal = nutrition.consume_person(world, actor, turn))
                    evidence << "{\"turn\":" << turn << ",\"kind\":\"meal\",\"actor_id\":" << meal->actor_id
                             << ",\"eaten\":" << meal->eaten << ",\"deficit_after\":" << meal->deficit_after << "}\n";
                occupation.enter(world, actor, turn, evidence);
            }
            institutions.distribute_welfare(world, nutrition, order, region);
            emit_flows(evidence);
            households.rebuild(world, region, turn);
            histories.sample(world, nutrition, banks, order, opening, social, region, turn);
            if (meal_market_preview) histories.set_food_purchased(world, region, local_food_bought);
        }
        // Province captures its membership before tiles shuffle and settles
        // interest before advancing the next province. Independent tiles only
        // settle through their market path, which the core profile disables.
        if (group.province != missing && !group.regions.empty())
            for (const auto& payment : banks.pay_interest(world, world.regions.banks[group.regions.front()], group_members))
                evidence << "{\"turn\":" << turn << ",\"kind\":\"deposit_interest\",\"actor_id\":" << payment.actor_id
                         << ",\"amount\":" << payment.amount << "}\n";
        closeout.seal_group(world, group_index, turn);
    }
    if (trade_routes) {
        try {
            trade_routes->resolve_parked(turn);
            trade_routes->settle_away_trader_food(turn, evidence);
        }
        catch (const std::exception& error) {
            throw std::runtime_error("Native route dispatch failed: " + std::string(error.what()));
        }
    }
    if (forex_cycle) {
        try { forex_cycle->settle(turn); }
        catch (const std::exception& error) {
            throw std::runtime_error("Native FX settlement failed: " + std::string(error.what()));
        }
    }
    // Cross-region import sales may pay a trader whose source tile was
    // processed earlier. Seal all regional operating results after every
    // local market has cleared so those receipts enter the right turn.
    if (meal_market_preview)
        for (Row region = 0; region < settled.size(); ++region)
            if (settled[region]) market_results.seal(world, region, turn, &evidence);
    if (world.regional_trade_enabled) trade_market_sales.seal(world, histories);
    if (forex_cycle) forex_cycle->update_quotes(turn);
    histories.close_world(world);
    closeout.advance_world(world, turn);
    if (meal_market_preview) market_sales.refresh(world, turn);
    actor_trace.save(world, banks, nutrition, work, turn, evidence);
    evidence << "{\"turn\":" << turn << ",\"kind\":\"native_turn_completed\"}\n";
    // Financing can add per-actor attributes at any turn. Materialize each
    // completed turn so a fresh-process continuation sees the same attribute
    // creation order and persisted loan state as an uninterrupted run.
    if (meal_market_preview) save();
}
void CoreLoop::emit_flows(RecordWriter& evidence) {
    for (const auto& flow : institutions.flows) {
        evidence << "{\"turn\":" << turn << ",\"kind\":\"" << flow.kind << "\",\"region\":" << flow.region << ",\"actor_id\":";
        if (flow.actor == missing) evidence << "null";
        else evidence << world.actors.ids[flow.actor];
        evidence << ",\"amount\":" << flow.units << "}\n";
    }
    institutions.flows.clear();
}
void CoreLoop::save() {
    opening.save(world, &settled, meal_market_preview);
    institutions.save(world);
    water.save(world);
    farms.save(world);
    work.save(world);
    households.save(world, order);
    charity.save(world);
    occupation.save(world);
    social.save(world);
    histories.save(world);
    nutrition.save(world);
    consumption.save(world);
    banks.save(world);
    order.save(world);
    cache.save(world);
    random.save(world);
    funds.save();
    Row state = world.source.add_collection('o', {});
    Row progress = world.source.add_number(0);
    world.source.set_integer(progress, turn);
    world.source.put(state, "iterations", progress);
    std::vector<Row> cache_order;
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) cache_order.push_back(actor);
    std::sort(cache_order.begin(), cache_order.end(), [&](Row a, Row b) { return world.actors.ids[a] < world.actors.ids[b]; });
    std::vector<Row> cached;
    for (Row actor : cache_order) {
        Row id = world.source.add_number(0);
        world.source.set_integer(id, world.actors.ids[actor]);
        Row value;
        if (std::isnan(wealth.cached[actor])) { value = world.source.nodes.size(); world.source.nodes.push_back({}); }
        else value = world.source.add_number(wealth.cached[actor]);
        cached.push_back(world.source.add_collection('l', {id, value}));
    }
    world.source.put(state, "wealth_cache_by_id", world.source.add_collection('l', cached));
    world.source.put(state, "version", world.source.add_integer(1));
    world.source.put(world.source.root, "native_execution", state);
    state = world.source.add_collection('o', {});
    world.source.put(state, "iterations", progress);
    world.source.set_integer(world.source.field(world.source.root, "turn"), turn);
    Row extra = world.dictionary(world.graph_root(), "extra");
    world.dictionary_put(extra, "turn", progress);
    world.source.put(state, "status", world.source.add_text(meal_market_preview ? "incomplete meal-market preview" : "incomplete core integration"));
    world.source.put(world.source.root, "native_core_preview", state);
}
}
