#include "world_goods_orders.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    auto region = static_cast<coc::Row>(std::stoul(argv[2]));
    coc::Consumption consumption(world); coc::WorldGoodsOrders orders(world, region);
    std::cout << std::setprecision(17);
    for (auto actor = world.regions.actor_offsets[region]; actor < world.regions.actor_offsets[region + 1]; ++actor) {
        if (world.flag(world.actors.objects[actor], "is_trader")) continue;
        for (auto good : {"wood", "furniture"}) {
            auto input = orders.inputs(world, consumption, actor, good, 2.0, 1.0, world.actors.cash[actor], 10);
            std::cout << world.actors.ids[actor] << ' ' << good << ' ' << coc::goods_bid(input) << ' ' << coc::goods_offer(input) << '\n';
        }
    }
}
