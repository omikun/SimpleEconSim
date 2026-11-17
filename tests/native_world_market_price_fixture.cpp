#include "world_market_price.hpp"
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    coc::Row region = 0;
    while (region < world.regions.objects.size() && world.regions.actor_offsets[region] == world.regions.actor_offsets[region + 1]) ++region;
    if (region == world.regions.objects.size()) throw std::runtime_error("No populated region");
    coc::WorldMarketPrice price(world, region, "food");
    coc::WorldMarketPrice wood(world, region, "wood");
    price.record(1, 2, 4); price.record(1, 3, 9);
    wood.record(1, 1, 3);
    double first = price.update(1, 2);
    price.save(); wood.save(); price.save();
    std::ofstream output(argv[2], std::ios::binary); world.source.save(output); output.close();
    std::ifstream checkpoint(argv[2], std::ios::binary);
    coc::World loaded(coc::Snapshot::load(checkpoint));
    coc::WorldMarketPrice continued(loaded, region, "food");
    coc::WorldMarketPrice wood_continued(loaded, region, "wood");
    if (continued.reference() != first || continued.displayed() != first) return 2;
    price.record(2, 1, 4); continued.record(2, 1, 4);
    double second = price.update(2, 1.2);
    if (std::abs(second - continued.update(2, 1.2)) > 1e-12) return 3;
    if (std::abs(wood.update(2, 1.2) - wood_continued.update(2, 1.2)) > 1e-12) return 4;
    price.save(); continued.save();
    std::cout << region << ' ' << std::setprecision(17) << first << ' ' << second << '\n';
    return 0;
}
