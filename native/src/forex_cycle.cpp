#include "forex_cycle.hpp"
#include "forex_ledger.hpp"
#include "ordering.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace coc {
namespace {
Row items(World& world, Row row) {
    if (row == missing || world.source.is_null(row)) return missing;
    row = world.resolve(row);
    if (world.source.nodes[row].tag == 'l') return row;
    Row values = world.source.find(row, "items");
    if (values != missing) return values;
    return world.source.find(row, "tuple");
}
std::string_view text(const World& world, Row row) {
    return row == missing || world.source.is_null(row) ? std::string_view{} : world.source.string(row);
}
}

ForexCycle::ForexCycle(World& state, const ActorOrder& order) : world(state), actor_order(order) {
    actor_row_by_object.resize(world.source.nodes.size(), missing);
    region_row_by_object.resize(world.source.nodes.size(), missing);
    region_by_name.reserve(world.regions.objects.size());
    for (Row i = 0; i < world.actors.objects.size(); ++i)
        actor_row_by_object[world.actors.objects[i]] = i;
    for (Row i = 0; i < world.regions.objects.size(); ++i) {
        Row object = world.regions.objects[i];
        region_row_by_object[object] = i;
        region_by_name.emplace(std::string(text(world, get(object, "name"))), i);
    }
}

void ForexCycle::append_actor(Row actor) {
    const Row object = world.actors.objects.at(actor);
    if (actor_row_by_object.size() < world.source.nodes.size())
        actor_row_by_object.resize(world.source.nodes.size(), missing);
    actor_row_by_object[object] = actor;
}

Row ForexCycle::actor_row(Row object) const {
    object = world.resolve(object);
    return object < actor_row_by_object.size() ? actor_row_by_object[object] : missing;
}
Row ForexCycle::region_row(Row object) const {
    object = world.resolve(object);
    return object < region_row_by_object.size() ? region_row_by_object[object] : missing;
}
Row ForexCycle::get(Row object, std::string_view key) const {
    if (object == missing || world.source.is_null(object)) return missing;
    object = world.resolve(object);
    Row fields = world.source.find(object, "fields");
    if (fields != missing) {
        Row result = world.source.find(fields, key);
        if (result != missing) return result;
        Row extras = world.source.find(fields, "_extra_attrs");
        if (extras != missing && !world.source.is_null(extras))
            return world.dictionary_find(extras, key);
        return missing;
    }
    Row type = world.source.find(object, "type");
    return type != missing && world.source.string(type) == "builtins.dict" ?
        world.dictionary_find(object, key) : missing;
}
double ForexCycle::number(Row object, std::string_view key, double fallback) const {
    Row value = get(object, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
void ForexCycle::set(Row object, std::string_view key, Row value) {
    object = world.resolve(object);
    if (world.source.find(object, "fields") != missing) world.set_attribute(object, key, value);
    else world.dictionary_put(object, key, value);
}
void ForexCycle::write_number(Row object, std::string_view key, double value) {
    set(object, key, world.source.add_number(value));
}
double ForexCycle::wallet(Row actor, std::string_view currency) const {
    return world.wallet_balance(actor, currency);
}
void ForexCycle::wallet_set(Row actor, std::string_view currency, double amount) {
    world.set_wallet_balance(actor, currency, amount);
}

double ForexCycle::sell_fx(Row region, Row bank, Row actor, std::string_view currency,
                           double amount, double rate, uint64_t turn, bool trader_revenue) {
    if (amount <= 0 || rate <= 0) return 0;
    const double held = wallet(actor, currency);
    amount = std::min(amount, held);
    double home = amount * rate;
    double pool = std::max(0.0, number(bank, "fx_pool"));
    if (home > pool) {
        home = pool;
        amount = home / rate;
    }
    if (amount <= 0) return 0;
    wallet_set(actor, currency, held - amount);
    Row reserves = get(bank, "foreign_reserves");
    if (reserves == missing || world.source.is_null(reserves)) {
        reserves = world.new_dictionary();
        set(bank, "foreign_reserves", reserves);
    }
    double old_reserves = 0;
    Row old = world.dictionary_find(reserves, currency);
    if (old != missing && !world.source.is_null(old)) old_reserves = world.source.numeric(old);
    world.dictionary_put(reserves, currency, world.source.add_number(old_reserves + amount));
    write_number(bank, "fx_pool", number(bank, "fx_pool") - home);
    Row row = actor_row(actor);
    world.change_actor_cash(row, home);
    record_fx_bank_conversion(world, region, turn, world.actors.ids[row], currency, false, {amount, rate, home});
    if (trader_revenue)
        write_number(actor, "_trader_revenue", number(actor, "_trader_revenue") + home);
    return home;
}

double ForexCycle::buy_fx(Row region, Row bank, Row actor, std::string_view currency,
                          double amount, double rate, uint64_t turn) {
    if (amount <= 0 || rate <= 0) return 0;
    Row reserves = get(bank, "foreign_reserves");
    Row reserve_row = reserves == missing ? missing : world.dictionary_find(reserves, currency);
    double available = reserve_row == missing || world.source.is_null(reserve_row) ? 0 :
                       world.source.numeric(reserve_row);
    amount = std::min(amount, available);
    const Row row = actor_row(actor);
    double home = amount * rate;
    if (world.actors.cash[row] < home) {
        home = world.actors.cash[row];
        amount = home / rate;
    }
    if (amount <= 0) return 0;
    wallet_set(actor, currency, wallet(actor, currency) + amount);
    world.dictionary_put(reserves, currency, world.source.add_number(available - amount));
    write_number(bank, "fx_pool", number(bank, "fx_pool") + home);
    world.change_actor_cash(row, -home);
    record_fx_bank_conversion(world, region, turn, world.actors.ids[row], currency, true, {amount, rate, home});
    return amount;
}

void ForexCycle::update_quotes(const std::vector<double>& living_costs) {
    for (size_t region_index = 0; region_index < world.regions.objects.size(); ++region_index) {
        Row region = world.regions.objects[region_index];
        Row neighbors = get(region, "neighbors");
        Row desks = get(region, "forex_desks");
        Row entries = items(world, desks);
        if (entries == missing || world.source.nodes[entries].tag != 'l') continue;
        Row bank_index = world.regions.banks[region_index];
        Row bank = bank_index == missing ? missing : world.bank_objects[bank_index];
        for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
            Row pair = world.source.child(entries, i);
            Row partner_name = world.resolve(world.source.child(pair, 0));
            if (neighbors != missing && world.dictionary_find(neighbors, text(world, partner_name)) == missing)
                continue;
            auto found_partner = region_by_name.find(std::string(text(world, partner_name)));
            if (found_partner == region_by_name.end()) continue;
            const Row partner_index = found_partner->second;
            Row partner = world.regions.objects[partner_index];
            Row desk = world.resolve(world.source.child(pair, 1));
            double mid = number(desk, "mid", 1);
            double target_reserves = number(desk, "target_reserves", 2500);
            Row reserves_map = bank == missing ? missing : get(bank, "foreign_reserves");
            std::string_view currency = text(world, get(desk, "other"));
            Row reserve_row = reserves_map == missing ? missing : world.dictionary_find(reserves_map, currency);
            double reserves = reserve_row == missing || world.source.is_null(reserve_row) ? 0 :
                              world.source.numeric(reserve_row);
            double ratio = target_reserves > 0 ? reserves / target_reserves : 1;
            double next_mid = mid;
            double ppp = std::max(.1, living_costs[region_index]) / std::max(.1, living_costs[partner_index]);
            write_number(desk, "ppp_target", ppp);
            double speed = number(desk, "adj_speed", .05);
            double pressure = 0;
            Row partner_desks = get(partner, "forex_desks");
            Row partner_desk = partner_desks == missing || world.source.is_null(partner_desks)
                ? missing : world.dictionary_find(partner_desks, world.region_name(region_index));
            const Row partner_bank_index = world.regions.banks[partner_index];
            Row partner_bank = partner_bank_index == missing ? missing : world.bank_objects[partner_bank_index];
            if (partner_desk != missing && !world.source.is_null(partner_desk) && partner_bank != missing) {
                partner_desk = world.resolve(partner_desk);
                double p_target = number(partner_desk, "target_reserves", 2500);
                Row p_res_map = get(partner_bank, "foreign_reserves");
                std::string_view p_curr = text(world, get(partner_desk, "other"));
                Row p_res_row = p_res_map == missing ? missing : world.dictionary_find(p_res_map, p_curr);
                double p_res = p_res_row == missing || world.source.is_null(p_res_row) ? 0 : world.source.numeric(p_res_row);
                double p_ratio = p_target > 0 ? p_res / p_target : 1;
                pressure = std::clamp(speed * (p_ratio - ratio) / std::max(.25, ratio + p_ratio), -.02, .02);
            } else {
                pressure = std::clamp(speed * (1 / std::max(.05, ratio) - 1), -.02, .02);
            }
            double ppp_gap = std::log(ppp / std::max(.01, mid));
            next_mid = mid * std::exp(pressure) * std::exp(.08 * ppp_gap);
            Row band = items(world, get(desk, "band"));
            double lower = .4, upper = 2.5;
            if (band != missing && world.source.nodes[band].count >= 2) {
                lower = world.source.numeric(world.source.child(band, 0));
                upper = world.source.numeric(world.source.child(band, 1));
            }
            next_mid = std::clamp(next_mid, lower, upper);
            write_number(desk, "mid", next_mid);
            Row legacy_destination = get(region, "destination_region");
            if (legacy_destination != missing && !world.source.is_null(legacy_destination) &&
                world.resolve(legacy_destination) == partner)
                write_number(region, "exchange_rate", next_mid);
        }
    }
}

void ForexCycle::cycle_desk(Row region, Row desk, std::string other, uint64_t turn) {
    const Row region_index = region_row(region);
    if (region_index == missing) return;
    const Row bank_index = world.regions.banks[region_index];
    const Row bank = bank_index == missing ? missing : world.bank_objects[bank_index];
    if (bank == missing) return;
    const double mid = number(desk, "mid", 1.0);
    const double spread = number(desk, "spread", .02);
    const double buy_rate = mid * (1 - spread / 2);
    const double sell_rate = mid * (1 + spread / 2);

    // Python desks retain orders between turns. Replenish trader working
    // capital, clear existing crossing book orders, then use bank reserves
    // for remaining bids and the bank's FX pool for trader residual asks.
    struct Order { Row object, actor; bool bid; double qty, rate; };
    std::vector<Order> book;
    Row book_row = get(desk, "book");
    if (book_row == missing || world.source.is_null(book_row)) {
        book_row = world.new_list({});
        set(desk, "book", book_row);
    }
    Row book_items = items(world, book_row);
    if (book_items != missing) for (uint32_t i = 0; i < world.source.nodes[book_items].count; ++i) {
        Row order = world.source.child(book_items, i);
        Row trader_ref = get(order, "trader");
        Row actor = trader_ref == missing ? missing : world.resolve(trader_ref);
        if (actor_row(actor) == missing) continue;
        book.push_back({order, actor, text(world, get(order, "kind")) == "bid",
                        number(order, "qty"), number(order, "rate")});
    }
    std::vector<Row> home_traders;
    const std::string_view region_name = text(world, get(region, "name"));
    Row trader_list = items(world, get(region, "trader_agents"));
    if (trader_list != missing && world.source.nodes[trader_list].tag == 'l') {
        home_traders.reserve(world.source.nodes[trader_list].count);
        for (uint32_t ti = 0; ti < world.source.nodes[trader_list].count; ++ti) {
            Row actor = world.resolve(world.source.child(trader_list, ti));
            Row row = actor_row(actor);
            if (row == missing || !world.actors.alive[row]) continue;
            if (text(world, get(actor, "home_region")) != region_name) continue;
            home_traders.push_back(row);
        }
    } else {
        const auto begin = world.regions.actor_offsets[region_index];
        const auto end = world.regions.actor_offsets[region_index + 1];
        for (Row member = begin; member < end; ++member) {
            Row row = actor_order.rows[member];
            Row actor = world.actors.objects[row];
            if (!world.flag(actor, "is_trader") || text(world, get(actor, "home_region")) != region_name) continue;
            home_traders.push_back(row);
        }
    }
    for (Row row : home_traders) {
        Row actor = world.actors.objects[row];
        const double balance = wallet(actor, other);
        if (balance <= 1e-9) continue;
        Row order = world.new_dictionary({{world.source.add_text("kind"), world.source.add_text("ask")},
            {world.source.add_text("trader"), world.reference(actor)},
            {world.source.add_text("qty"), world.source.add_number(balance)},
            {world.source.add_text("rate"), world.source.add_number(buy_rate)}});
        book.push_back({order, actor, false, balance, buy_rate});
    }
    for (Row row : home_traders) {
        Row actor = world.actors.objects[row];
        const double shortfall = std::max(0.0, 100.0 - wallet(actor, other));
        const double cash = std::max(0.0, world.actors.cash[row]);
        const double quantity = std::min(shortfall, sell_rate > 0 ? cash / sell_rate : 0);
        if (quantity <= 1e-9) continue;
        Row order = world.new_dictionary({{world.source.add_text("kind"), world.source.add_text("bid")},
            {world.source.add_text("trader"), world.reference(actor)},
            {world.source.add_text("qty"), world.source.add_number(quantity)},
            {world.source.add_text("rate"), world.source.add_number(sell_rate)}});
        book.push_back({order, actor, true, quantity, sell_rate});
    }
    std::vector<size_t> bids, asks;
    for (size_t i = 0; i < book.size(); ++i) (book[i].bid ? bids : asks).push_back(i);
    std::stable_sort(bids.begin(), bids.end(), [&](size_t a, size_t b) { return book[a].rate > book[b].rate; });
    std::stable_sort(asks.begin(), asks.end(), [&](size_t a, size_t b) { return book[a].rate < book[b].rate; });
    size_t i = 0, j = 0;
    size_t match_index = 0;
    size_t matches_left = bids.size() + asks.size() + 1;
    while (i < bids.size() && j < asks.size() && matches_left-- > 0) {
        Order& bid = book[bids[i]]; Order& ask = book[asks[j]];
        if (bid.rate < ask.rate) { ++i; continue; }
        const double price = ask.rate;
        const Row buyer_row = actor_row(bid.actor), seller_row = actor_row(ask.actor);
        if (buyer_row == seller_row) { ++j; continue; }
        double held = wallet(ask.actor, other);
        double quantity = std::min({bid.qty, ask.qty, held});
        if (quantity <= 1e-9) { ++j; continue; }
        double home_paid = quantity * price;
        if (world.actors.cash[buyer_row] < home_paid) {
            home_paid = world.actors.cash[buyer_row];
            quantity = price > 0 ? home_paid / price : 0;
        }
        if (quantity <= 1e-9 || home_paid <= 1e-9) { ++i; continue; }
        world.change_actor_cash(buyer_row, -home_paid);
        world.change_actor_cash(seller_row, home_paid);
        wallet_set(ask.actor, other, held - quantity);
        double moved = held - wallet(ask.actor, other);
        wallet_set(bid.actor, other, wallet(bid.actor, other) + moved);
        record_fx_match(world, region, desk, turn, match_index++, world.actors.ids[buyer_row],
                        world.actors.ids[seller_row], {moved, price, home_paid});
        bid.qty -= moved; ask.qty -= moved;
        if (ask.qty <= 1e-9 || wallet(ask.actor, other) <= 1e-9) ++j;
        if (bid.qty <= 1e-9) ++i;
    }
    // Repatriate residual foreign currency before funding new working capital.
    for (Row row : home_traders) {
        Row actor = world.actors.objects[row];
        const double bal = wallet(actor, other);
        if (bal > 1e-9) sell_fx(region, bank, actor, other, bal, buy_rate, turn, true);
    }
    for (auto& order : book) {
        if (order.bid && order.qty > 1e-9)
            order.qty -= buy_fx(region, bank, order.actor, other, order.qty, sell_rate, turn);
        world.dictionary_put(order.object, "qty", world.source.add_number(std::max(0.0, order.qty)));
    }
    std::vector<Row> remaining;
    for (const auto& order : book)
        if (order.qty > 1e-9 && !order.bid && wallet(order.actor, other) > 1e-9)
            remaining.push_back(order.object);
    if (book_row != missing) world.source.replace_children(items(world, book_row), remaining);
}

void ForexCycle::convert_resident_wallets(Row region, Row bank, uint64_t turn) {
    const Row region_index = region_row(region);
    if (region_index == missing) return;
    const auto begin = world.regions.actor_offsets[region_index], end = world.regions.actor_offsets[region_index + 1];
    const std::string home(text(world, get(region, "home_currency")));
    if (home.empty()) return;
    Row desks = get(region, "forex_desks"), desk_entries = items(world, desks);
    Row desk_keys = desk_entries != missing && world.source.nodes[desk_entries].count > 0 ?
        world.source.field(world.resolve(desks), "insertion_keys") : missing;
    for (Row member = begin; member < end; ++member) {
        Row row = actor_order.rows[member];
        Row actor = world.actors.objects[row];
        if (world.flag(actor, "is_trader") || world.flag(actor, "is_government")) continue;
        for (size_t wallet_index = 0; wallet_index < world.wallet_order_size(row); ++wallet_index) {
            const Row currency_row = world.wallet_order_at(row, wallet_index);
            const auto& currency = world.actors.wallet_currencies[currency_row];
            const double amount = world.wallet_balance_column(actor, currency_row);
            if (amount <= 0) continue;
            if (currency == home) {
                double before = world.actors.cash[row];
                world.set_wallet_balance_column(actor, currency_row, 0);
                world.change_actor_cash(row, amount);
                record_fx_home_wallet_conversion(world, region, turn, world.actors.ids[row], currency,
                                                  amount, before, world.actors.cash[row]);
                continue;
            }
            Row desk = missing;
            if (desk_keys != missing) {
                for (uint32_t i = 0; i < world.source.nodes[desk_keys].count; ++i) {
                    Row key = world.source.child(desk_keys, i);
                    Row candidate = world.dictionary_find(desks, text(world, key));
                    if (text(world, get(candidate, "other")) == currency) { desk = candidate; break; }
                }
            } else {
                Row legacy = get(region, "forex");
                if (text(world, get(legacy, "other")) == currency) desk = legacy;
            }
            double rate = desk == missing ? .99 : number(desk, "mid", 1) * (1 - number(desk, "spread", .02) / 2);
            sell_fx(region, bank, actor, currency, amount, rate, turn);
        }
    }
}

void ForexCycle::convert_claim_resident_wallets(Row region, uint64_t turn) {
    const Row index = region_row(region);
    if (index == missing) return;
    const Row bank_index = world.regions.banks[index];
    if (bank_index == missing) return;
    convert_resident_wallets(region, world.bank_objects[bank_index], turn);
}

void ForexCycle::settle(uint64_t turn) {
    for (size_t region_index = 0; region_index < world.regions.objects.size(); ++region_index) {
        Row region = world.regions.objects[region_index];
        Row bank_index = world.regions.banks[region_index];
        if (bank_index == missing) continue;
        Row desks = get(region, "forex_desks");
        Row entries = items(world, desks);
        if (entries != missing && world.source.nodes[entries].count > 0) {
            Row keys = world.source.field(world.resolve(desks), "insertion_keys");
            for (uint32_t i = 0; i < world.source.nodes[keys].count; ++i) {
                Row partner_name = world.source.child(keys, i);
                Row desk = world.dictionary_find(desks, text(world, partner_name));
                auto partner_index = region_by_name.find(std::string(text(world, partner_name)));
                if (partner_index != region_by_name.end()) {
                    Row partner = world.regions.objects[partner_index->second];
                    cycle_desk(region, desk, std::string(text(world, get(partner, "home_currency"))), turn);
                }
            }
        } else {
            Row desk = get(region, "forex");
            Row partner = get(region, "destination_region");
            if (desk != missing && !world.source.is_null(desk) && partner != missing && !world.source.is_null(partner))
                cycle_desk(region, desk, std::string(text(world, get(partner, "home_currency"))), turn);
        }
    }
    for (Row region_index = 0; region_index < world.regions.objects.size(); ++region_index) {
        Row region = world.regions.objects[region_index], bank_index = world.regions.banks[region_index];
        Row owner_nation = get(region, "owner_nation");
        if (bank_index != missing && owner_nation != missing && !world.source.is_null(owner_nation))
            convert_resident_wallets(region, world.bank_objects[bank_index], turn);
    }
}
}
