#include "market_finance.hpp"
#include "farm_opening.hpp"
#include "opening.hpp"
#include "work_allocation.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    auto region = static_cast<coc::Row>(std::stoul(argv[2]));
    coc::ActorOrder order(world); coc::Households households(world); households.prepare(world, 1);
    coc::Water water(world); water.allocate(1);
    coc::FarmOpening farms(world); farms.initialize(world, 1, water);
    coc::Opening opening(world); opening.advance(world, 1);
    coc::Nutrition nutrition(world); coc::Consumption consumption(world);
    for (const auto& need : opening.dependent_needs) nutrition.set_need(need.first, need.second);
    coc::Funds funds(world); coc::BankSettlement banks(world, funds);
    coc::WorkAllocation work(world);
    coc::prepare_market_finance(world, banks, order, households, nutrition, consumption, work,
                                region, 1, opening.costs[region]);
    banks.save(world); funds.save();
    auto bank = world.bank_objects[world.regions.banks[region]];
    std::cout << std::setprecision(17) << "B " << world.source.numeric(world.field(bank, "total_liabilities")) << ' '
              << world.source.numeric(world.field(bank, "capital")) << ' ' << world.source.numeric(world.field(bank, "total_deposits")) << '\n';
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        auto actor = order.rows[i], object = world.actors.objects[actor];
        auto loans = world.source.field(world.resolve(world.field(object, "loans")), "items");
        auto remaining = world.attribute(object, "remainingCash");
        std::cout << "A " << world.actors.ids[actor] << ' ' << world.actors.cash[actor] << ' '
                  << banks.deposit_balance(world.regions.banks[region], object) << ' '
                  << world.source.nodes[loans].count << ' ' << banks.loan_due(world, object) << ' '
                  << (remaining == coc::missing ? 0 : world.source.numeric(remaining)) << '\n';
    }
}
