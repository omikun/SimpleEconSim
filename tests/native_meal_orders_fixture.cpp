#include "meal_orders.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 4) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    auto region = static_cast<coc::Row>(std::stoul(argv[2]));
    double reference = std::stod(argv[3]);
    coc::ActorOrder order(world); coc::Households households(world); households.prepare(world, 1);
    coc::Water water(world); water.allocate(1);
    coc::FarmOpening opening(world); opening.initialize(world, 1, water); opening.save(world);
    coc::FarmMarketView farms(world, opening, 1);
    coc::Nutrition nutrition(world); coc::Funds funds(world); coc::BankSettlement banks(world, funds);
    auto orders = coc::generate_meal_orders(world, order, households, nutrition, farms, banks, region, reference);
    std::cout << std::setprecision(17);
    for (auto& buy : orders.buyers) std::cout << "B " << buy.actor_id << ' ' << buy.quantity << ' ' << buy.limit << '\n';
    for (auto& sell : orders.sellers) std::cout << "S " << sell.actor_id << ' ' << sell.quantity << ' ' << sell.limit << '\n';
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        auto actor = order.rows[i];
        std::cout << "C " << world.actors.ids[actor] << ' ' << world.actors.cash[actor] << ' '
                  << banks.deposit_balance(world.regions.banks[region], world.actors.objects[actor]) << '\n';
    }
}
