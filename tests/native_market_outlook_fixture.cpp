#include "market_outlook.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    auto id = std::stoull(argv[2]);
    coc::Row actor = coc::missing;
    for (coc::Row i = 0; i < world.actors.ids.size(); ++i) if (world.actors.ids[i] == id) actor = i;
    if (actor == coc::missing) return 2;
    coc::Households households(world); households.prepare(world, 1);
    coc::Nutrition nutrition(world); coc::Funds funds(world); coc::BankSettlement banks(world, funds);
    auto value = coc::household_credit_outlook(world, banks, households, nutrition, actor, 1, 1);
    std::cout << std::setprecision(17) << value.available << ' ' << value.known << ' ' << value.value << '\n';
}
