#include "households.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    coc::Households households(world); coc::Nutrition nutrition(world);
    households.prepare(world, 1);
    std::cout << std::setprecision(17);
    for (coc::Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        auto object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "is_corporation") || world.flag(object, "is_government")) continue;
        auto d = households.demand(world, nutrition, actor, 1);
        std::cout << world.actors.ids[actor] << ' ' << d.meal_gap << ' ' << d.target << ' '
                  << d.desired << ' ' << d.ordinary << ' ' << d.available << ' ' << d.dependent_order << '\n';
    }
}
