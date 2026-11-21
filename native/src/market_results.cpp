#include "market_results.hpp"
#include "gameplay_schema.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <map>
#include <unordered_map>

namespace coc {
MarketResults::MarketResults(const World& world) {
    income.resize(world.actors.ids.size()); costs.resize(world.actors.ids.size());
    history.resize(world.actors.ids.size());
    credit_loss_turns.resize(world.actors.ids.size());
    credit_result_turn.resize(world.actors.ids.size());
    has_credit_result.resize(world.actors.ids.size());
    credit_state_dirty.resize(world.actors.ids.size());
    for (Row object : world.actors.objects) company.push_back(world.flag(object, "is_corporation"));
    for (Row actor = 0; actor < world.actors.objects.size(); ++actor) {
        Row object = world.actors.objects[actor];
        Row losses = world.attribute(object, "credit_loss_turns");
        if (losses == missing) losses = world.attribute(object, "credit_unprofitable_borrow_turns");
        if (losses != missing && !world.source.is_null(losses))
            credit_loss_turns[actor] = std::max<int64_t>(0, static_cast<int64_t>(world.source.numeric(losses)));
        Row last = world.attribute(object, "credit_result_turn");
        if (last != missing && !world.source.is_null(last) && world.source.numeric(last) >= 0) {
            credit_result_turn[actor] = static_cast<uint64_t>(world.source.numeric(last));
            has_credit_result[actor] = true;
        }
    }
    std::unordered_map<uint64_t, Row> actors;
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) actors.emplace(world.actors.ids[actor], actor);
    std::vector<std::map<uint64_t, double>> loaded(history.size());
    for (Row region : world.regions.objects) for (auto field : {"actor_account_history", "actor_turn_accounts"}) {
        Row list = world.attribute(region, field);
        if (list == missing || world.source.is_null(list)) continue;
        Row items = world.source.field(world.resolve(list), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row row = world.source.child(items, i);
            Row id = world.dictionary_find(row, "actor_id"), at = world.dictionary_find(row, "turn");
            if (id == missing || at == missing || world.source.numeric(at) < 0) continue;
            auto found = actors.find(world.source.integer(id));
            if (found == actors.end()) continue;
            Row value = world.dictionary_find(row, "credit_operating_result");
            loaded[found->second][world.source.integer(at)] = value == missing ? 0 : world.source.numeric(value);
        }
    }
    for (Row actor = 0; actor < history.size(); ++actor) {
        Row native = world.attribute(world.actors.objects[actor], "native_credit_history");
        if (native != missing && !world.source.is_null(native)) {
            loaded[actor].clear();
            Row items = world.source.field(world.resolve(native), "items");
            for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
                Row pair = world.source.field(world.resolve(world.source.child(items, i)), "items");
                loaded[actor][world.source.integer(world.source.child(pair, 0))] = world.source.numeric(world.source.child(pair, 1));
            }
        }
        for (const auto& entry : loaded[actor]) history[actor].push_back(entry);
        if (history[actor].size() > profitability_lookback_turns)
            history[actor].erase(history[actor].begin(), history[actor].end() - profitability_lookback_turns);
    }
}
void MarketResults::append_actor(const World& world, Row actor) {
    if (actor != company.size()) throw std::runtime_error("Market result actors must append in slot order");
    const Row object = world.actors.objects.at(actor);
    income.push_back(0);
    costs.push_back(0);
    company.push_back(world.flag(object, "is_corporation"));
    history.emplace_back();
    Row losses = world.attribute(object, "credit_loss_turns");
    if (losses == missing) losses = world.attribute(object, "credit_unprofitable_borrow_turns");
    credit_loss_turns.push_back(losses == missing || world.source.is_null(losses)
        ? 0 : std::max<int64_t>(0, int64_t(world.source.numeric(losses))));
    Row last = world.attribute(object, "credit_result_turn");
    const bool has_result = last != missing && !world.source.is_null(last) && world.source.numeric(last) >= 0;
    credit_result_turn.push_back(has_result ? uint64_t(world.source.numeric(last)) : 0);
    has_credit_result.push_back(has_result);
    credit_state_dirty.push_back(0);
    Row native = world.attribute(object, "native_credit_history");
    if (native != missing && !world.source.is_null(native)) {
        Row items = world.source.field(world.resolve(native), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row pair = world.source.field(world.resolve(world.source.child(items, i)), "items");
            history.back().push_back({uint64_t(world.source.integer(world.source.child(pair, 0))),
                                      world.source.numeric(world.source.child(pair, 1))});
        }
        if (history.back().size() > profitability_lookback_turns)
            history.back().erase(history.back().begin(), history.back().end() - profitability_lookback_turns);
    }
}
void MarketResults::begin() {
    std::fill(income.begin(), income.end(), 0);
    std::fill(costs.begin(), costs.end(), 0);
}
void MarketResults::sale(const World& world, Row buyer, Row seller, double paid, double receipt,
                         bool charge_buyer, bool imported) {
    if (buyer >= income.size() || seller >= income.size() ||
        (!imported && world.actors.regions[buyer] != world.actors.regions[seller]))
        throw std::runtime_error("Unsupported market result parties");
    income[seller] += receipt;
    if (!company[buyer] || charge_buyer) costs[buyer] += paid;
}
void MarketResults::public_income(Row seller, double receipt) {
    income.at(seller) += receipt;
}
void MarketResults::expense(Row actor, double amount) { costs.at(actor) += std::max(0.0, amount); }
std::pair<bool, double> MarketResults::recent(Row actor) const {
    const auto& values = history.at(actor);
    if (values.empty()) return {false, 0};
    OrderedArithmetic total;
    for (const auto& item : values) total.add(item.second, true);
    return {true, total.value() / values.size()};
}
void MarketResults::seal(World& world, Row region, uint64_t turn, RecordWriter* evidence) {
    std::vector<Row> regional_actors;
    const Row begin = world.regions.actor_offsets[region], end = world.regions.actor_offsets[region + 1];
    regional_actors.reserve(end - begin);
    for (Row position = begin; position < end; ++position)
        regional_actors.push_back(world.regions.actor_roster[position]);
    std::sort(regional_actors.begin(), regional_actors.end(), [&](Row left, Row right) {
        return world.actors.ids[left] < world.actors.ids[right];
    });
    for (Row actor : regional_actors) {
        char decimal[64]; std::snprintf(decimal, sizeof(decimal), "%.2f", income[actor] - costs[actor]);
        double result = std::strtod(decimal, nullptr);
        if (has_credit_result[actor] && credit_result_turn[actor] == turn) continue;
        int64_t previous = credit_loss_turns[actor];
        if (has_credit_result[actor] && credit_result_turn[actor] != turn - 1) previous = 0;
        int64_t losses = result > 1e-9 ? 0 : previous + 1;
        credit_loss_turns[actor] = losses;
        credit_result_turn[actor] = turn;
        has_credit_result[actor] = true;
        credit_state_dirty[actor] = true;
        auto& recent_values = history[actor];
        recent_values.push_back({turn, result});
        if (recent_values.size() > profitability_lookback_turns) recent_values.erase(recent_values.begin());
        if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"credit_operating_result\",\"actor_id\":"
                                << world.actors.ids[actor] << ",\"operating_result\":" << result
                                << ",\"loss_turns\":" << losses << "}\n";
    }
}
void MarketResults::save(World& world) {
    for (Row actor = 0; actor < credit_state_dirty.size(); ++actor) {
        if (!credit_state_dirty[actor]) continue;
        Row object = world.actors.objects[actor];
        int64_t losses = credit_loss_turns[actor];
        world.set_attribute(object, "credit_loss_turns", world.source.add_integer(losses));
        world.set_attribute(object, "credit_unprofitable_borrow_turns", world.source.add_integer(losses));
        world.set_attribute(object, "credit_result_turn", world.source.add_integer(credit_result_turn[actor]));
        world.set_attribute(object, "credit_loss_clock_version", world.source.add_integer(2));
        std::vector<Row> saved;
        for (const auto& entry : history[actor])
            saved.push_back(world.new_list({world.source.add_integer(entry.first), world.source.add_number(entry.second)}));
        world.set_attribute(object, "native_credit_history", world.new_list(saved));
        credit_state_dirty[actor] = false;
    }
}
}
