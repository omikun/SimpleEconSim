#include "market_results.hpp"
#include <fstream>
#include <cmath>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    coc::Row region = 0;
    while (region < world.regions.objects.size() && world.regions.actor_offsets[region + 1] - world.regions.actor_offsets[region] < 2) ++region;
    if (region == world.regions.objects.size()) return 2;
    coc::Row actor = world.regions.actor_offsets[region], other = actor + 1;
    auto object = world.actors.objects[actor];
    world.set_attribute(object, "credit_unprofitable_borrow_turns", world.source.add_integer(19));
    coc::MarketResults results(world);
    for (auto turn : {1, 2, 3, 5}) {
        results.begin();
        if (turn == 1) results.expense(actor, .004);
        if (turn == 2) results.sale(world, other, actor, 10, 10);
        if (turn == 3) results.expense(actor, .02);
        results.seal(world, region, turn);
        results.seal(world, region, turn);
        results.save(world);
        auto recent = results.recent(actor);
        double expected = turn == 1 ? 0 : turn == 2 ? 5 : turn == 3 ? 9.98 / 3 : 9.98 / 3;
        if (!recent.first || std::abs(recent.second - expected) > 1e-12) return 3;
        std::cout << turn << ' ' << world.source.numeric(world.attribute(object, "credit_loss_turns")) << '\n';
    }
}
