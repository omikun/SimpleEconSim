#include "market_results.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace coc {
MarketResults::MarketResults(const World& world) {
    income.resize(world.actors.ids.size()); costs.resize(world.actors.ids.size());
    for (Row object : world.actors.objects) company.push_back(world.flag(object, "is_corporation"));
}
void MarketResults::begin() {
    std::fill(income.begin(), income.end(), 0);
    std::fill(costs.begin(), costs.end(), 0);
}
void MarketResults::sale(const World& world, Row buyer, Row seller, double paid, double receipt) {
    if (buyer >= income.size() || seller >= income.size() ||
        world.actors.regions[buyer] != world.actors.regions[seller])
        throw std::runtime_error("Unsupported market result parties");
    income[seller] += receipt;
    if (!company[buyer]) costs[buyer] += paid;
}
void MarketResults::interest(Row actor, double amount) { costs.at(actor) += std::max(0.0, amount); }
void MarketResults::seal(World& world, Row region, uint64_t turn, RecordWriter* evidence) {
    for (Row actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
        Row object = world.actors.objects[actor];
        char decimal[64]; std::snprintf(decimal, sizeof(decimal), "%.2f", income[actor] - costs[actor]);
        double result = std::strtod(decimal, nullptr);
        Row last = world.attribute(object, "credit_result_turn");
        if (last != missing && !world.source.is_null(last) && world.source.numeric(last) == double(turn)) continue;
        Row count = world.attribute(object, "credit_loss_turns");
        if (count == missing) count = world.attribute(object, "credit_unprofitable_borrow_turns");
        double previous = count == missing ? 0 : std::max(0.0, world.source.numeric(count));
        if (last != missing && !world.source.is_null(last) && world.source.numeric(last) != double(turn - 1)) previous = 0;
        int64_t losses = result > 1e-9 ? 0 : static_cast<int64_t>(previous) + 1;
        world.set_attribute(object, "credit_loss_turns", world.source.add_integer(losses));
        world.set_attribute(object, "credit_unprofitable_borrow_turns", world.source.add_integer(losses));
        world.set_attribute(object, "credit_result_turn", world.source.add_integer(turn));
        world.set_attribute(object, "credit_loss_clock_version", world.source.add_integer(2));
        if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"credit_operating_result\",\"actor_id\":"
                                << world.actors.ids[actor] << ",\"operating_result\":" << result
                                << ",\"loss_turns\":" << losses << "}\n";
    }
}
}
