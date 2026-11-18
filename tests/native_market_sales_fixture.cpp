#include "market_sales.hpp"
#include "economic_ledger.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    coc::Row region = 0;
    while (region < world.regions.objects.size() &&
           (world.regions.banks[region] == coc::missing || world.regions.actor_offsets[region + 1] - world.regions.actor_offsets[region] < 3)) ++region;
    if (region == world.regions.objects.size()) return 2;
    auto seller = world.regions.actor_offsets[region], buyer1 = seller + 1, buyer2 = seller + 2;
    coc::Funds funds(world); coc::BankSettlement banks(world, funds); coc::MarketSales sales(world);
    auto record = [&](uint64_t turn, coc::Row buyer, double quantity) {
        coc::EconomicEvent event{};
        event.kind = "spot_sale";
        event.turn = turn;
        event.payer = world.actors.ids[buyer];
        event.good = world.source.add_text("food");
        event.quantity = quantity;
        coc::record_economic_event(world, world.regions.objects[region], event);
    };
    record(1, buyer1, 6);
    record(2, buyer1, 3);
    record(2, buyer2, 4);
    sales.refresh(world, 2);
    double deposit = std::min(5.0, world.actors.cash[buyer2]);
    if (deposit > 0) banks.deposit(world, world.regions.banks[region], world.actors.objects[buyer2], deposit);
    auto value = sales.funded(world, banks, region, seller, "food", 3, 2);
    banks.save(world); funds.save();
    std::ofstream output(argv[2], std::ios::binary); world.source.save(output); output.close();
    std::ifstream checkpoint(argv[2], std::ios::binary); coc::World loaded(coc::Snapshot::load(checkpoint));
    coc::Funds restored_funds(loaded); coc::BankSettlement restored_banks(loaded, restored_funds); coc::MarketSales restored(loaded);
    auto resumed = restored.funded(loaded, restored_banks, region, seller, "food", 3, 2);
    if (value.units != resumed.units || value.budget != resumed.budget) return 3;
    auto expired = restored.funded(loaded, restored_banks, region, seller, "food", 7, 2);
    std::cout << std::setprecision(17) << region << ' ' << value.units << ' ' << value.budget << ' '
              << expired.units << ' ' << expired.budget << '\n';
}
