#include "market_settlement.hpp"
#include <fstream>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    coc::Row buyer = coc::missing, seller = coc::missing;
    for (coc::Row a = 0; a < world.actors.ids.size(); ++a) {
        if (world.flag(world.actors.objects[a], "is_trader")) continue;
        if (buyer == coc::missing) buyer = a;
        else if (world.actors.regions[a] == world.actors.regions[buyer]) { seller = a; break; }
    }
    if (seller == coc::missing) throw std::runtime_error("Need two local actors");
    uint32_t food = 0;
    auto goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        auto entry = world.source.child(goods, i);
        if (world.source.string(world.source.field(entry, "name")) == "food")
            food = world.source.integer(world.source.field(entry, "value"));
    }
    world.actors.cash[buyer] = 20; world.actors.cash[seller] = 5;
    world.actors.inventory[world.actors.inventory_offsets[buyer] + food] = 1;
    world.actors.inventory[world.actors.inventory_offsets[seller] + food] = 8;
    coc::WorldMarketSettlement settlement(world, food, true);
    settlement.settle({buyer, seller, world.actors.ids[buyer], world.actors.ids[seller], 2, 3});
    settlement.save();
    std::ofstream output(argv[2], std::ios::binary); world.source.save(output); output.close();
    std::ifstream checkpoint(argv[2], std::ios::binary);
    coc::World loaded(coc::Snapshot::load(checkpoint));
    if (loaded.actors.cash[buyer] != 14 || loaded.actors.cash[seller] != 11 ||
        loaded.actors.inventory[loaded.actors.inventory_offsets[buyer] + food] != 3 ||
        loaded.actors.inventory[loaded.actors.inventory_offsets[seller] + food] != 6) return 2;
    auto object = loaded.actors.objects[buyer];
    auto costs = loaded.source.field(loaded.resolve(loaded.field(object, "cost_basis")), "items");
    if (loaded.source.numeric(loaded.source.child(costs, food)) < 2) return 3;
    return 0;
}
