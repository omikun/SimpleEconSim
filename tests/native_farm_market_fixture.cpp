#include "farm_market_view.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    uint64_t turn = std::stoull(argv[2]);
    coc::Water water(world); water.allocate(turn);
    coc::FarmOpening farms(world); farms.initialize(world, turn, water); farms.save(world);
    coc::FarmMarketView view(world, farms, turn);
    std::cout << std::setprecision(17);
    for (coc::Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        auto object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "is_corporation") || world.flag(object, "is_government")) continue;
        std::cout << world.actors.ids[actor] << ' ' << view.seed_gap(actor) << ' ' << view.reserve_turns(actor) << '\n';
    }
}
