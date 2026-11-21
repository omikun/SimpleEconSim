#include "market_outlook.hpp"
#include "work_allocation.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3 && argc != 4) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    auto id = std::stoull(argv[2]);
    coc::Row actor = coc::missing;
    for (coc::Row i = 0; i < world.actors.ids.size(); ++i) if (world.actors.ids[i] == id) actor = i;
    if (actor == coc::missing) return 2;
    uint64_t turn = argc == 4 ? std::stoull(argv[3]) : 1;
    coc::Households households(world); households.prepare(world, turn);
    coc::Nutrition nutrition(world); coc::Funds funds(world); coc::BankSettlement banks(world, funds);
    coc::MarketSales sales(world);
    coc::WorkAllocation work(world);
    auto value = coc::household_credit_outlook(world, banks, households, nutrition, work, actor, turn, 1, &sales);
    std::cout << std::setprecision(17) << value.available << ' ' << value.known << ' ' << value.value << '\n';
}
