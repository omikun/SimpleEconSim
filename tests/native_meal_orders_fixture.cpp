#include "meal_orders.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 4 && argc != 5) return 1;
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
    if (argc == 5) {
        uint32_t food = 0;
        auto goods = world.source.field(world.source.root, "goods");
        for (uint32_t g = 0; g < world.source.nodes[goods].count; ++g) {
            auto item = world.source.child(goods, g);
            if (world.source.string(world.source.field(item, "name")) == "food")
                food = world.source.integer(world.source.field(item, "value"));
        }
        coc::WorldMarketSettlement settlement(world, food, true, true);
        auto result = coc::clear_meal_orders(world, orders, settlement);
        settlement.save();
        std::cout << "T " << result.units << ' ' << result.paid << '\n';
        for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
            auto actor = order.rows[i], object = world.actors.objects[actor];
            auto costs = world.source.field(world.resolve(world.field(object, "cost_basis")), "items");
            auto purchased = world.attribute(object, "food_purchased");
            std::cout << "A " << world.actors.ids[actor] << ' ' << world.actors.cash[actor] << ' '
                      << world.actors.inventory[world.actors.inventory_offsets[actor] + food] << ' '
                      << world.source.numeric(world.source.child(costs, food)) << ' '
                      << (purchased == coc::missing ? 0 : world.source.numeric(purchased)) << '\n';
        }
        return 0;
    }
    for (auto& buy : orders.buyers) std::cout << "B " << buy.actor_id << ' ' << buy.quantity << ' ' << buy.limit << '\n';
    for (auto& sell : orders.sellers) std::cout << "S " << sell.actor_id << ' ' << sell.quantity << ' ' << sell.limit << '\n';
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        auto actor = order.rows[i];
        std::cout << "C " << world.actors.ids[actor] << ' ' << world.actors.cash[actor] << ' '
                  << banks.deposit_balance(world.regions.banks[region], world.actors.objects[actor]) << '\n';
    }
}
