#include "market_outlook.hpp"
#include "cash_obligations.hpp"
#include "work_allocation.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    if (argc < 3 || argc > 5) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    auto id = std::stoull(argv[2]);
    coc::Row actor = coc::missing;
    for (coc::Row i = 0; i < world.actors.ids.size(); ++i) if (world.actors.ids[i] == id) actor = i;
    if (actor == coc::missing) return 2;
    const bool corporate = argc >= 4 && std::string_view(argv[3]) == "corporate";
    uint64_t turn = argc == 5 ? std::stoull(argv[4])
                    : argc == 4 && !corporate ? std::stoull(argv[3]) : 1;
    coc::Funds funds(world); coc::BankSettlement banks(world, funds);
    coc::CashObligations obligations(world);
    coc::MarketSales sales(world);
    coc::Nutrition nutrition(world);
    coc::ActorOrder order(world);
    coc::OccupationEntry occupation(world);
    coc::WorkAllocation work(world);
    coc::MarketOutlook value;
    if (corporate) {
        coc::Row region = world.actors.regions[actor];
        work.prepare(world, funds, nutrition, occupation, order, region, turn);
        value = coc::corporate_credit_outlook(world, banks, work, sales, actor, turn);
    } else {
        coc::Households households(world); households.prepare(world, turn);
        value = coc::household_credit_outlook(world, banks, obligations, households, nutrition,
                                               work, actor, turn, 1, &sales);
    }
    std::cout << std::setprecision(17) << value.available << ' ' << value.known << ' ' << value.value << '\n';
}
