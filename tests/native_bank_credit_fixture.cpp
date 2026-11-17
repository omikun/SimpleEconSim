#include "bank_settlement.hpp"
#include <cmath>
#include <fstream>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream input(argv[1], std::ios::binary);
    coc::World world(coc::Snapshot::load(input));
    coc::Row actor = coc::missing, bank = coc::missing;
    for (coc::Row row = 0; row < world.actors.ids.size(); ++row) {
        auto candidate = world.regions.banks[world.actors.regions[row]];
        auto loans = world.source.field(world.resolve(world.field(world.actors.objects[row], "loans")), "items");
        if (candidate != coc::missing && world.source.nodes[loans].count == 0) { actor = row; bank = candidate; break; }
    }
    if (actor == coc::missing) throw std::runtime_error("No bank borrower without loans");
    auto borrower = world.actors.objects[actor];
    coc::Funds funds(world);
    coc::BankSettlement bank_state(world, funds);
    double initial_cash = world.actors.cash[actor];
    double initial_liabilities = world.source.numeric(world.field(world.bank_objects[bank], "total_liabilities"));
    double rate = world.source.numeric(world.field(world.bank_objects[bank], "interest_rate"));
    if (bank_state.issue_loan(world, bank, borrower, 100, 100, 1) != 100) return 2;
    if (std::abs(bank_state.loan_due(world, borrower) - (100 * rate + 1)) > 1e-10) return 3;
    if (std::abs(bank_state.repay_loans(world, bank, borrower) - (100 * rate + 1)) > 1e-10) return 4;
    bank_state.save(world); funds.save();
    std::ofstream output(argv[2], std::ios::binary); world.source.save(output); output.close();
    std::ifstream in(argv[2], std::ios::binary);
    coc::World loaded(coc::Snapshot::load(in));
    if (std::abs(loaded.actors.cash[actor] - (initial_cash + 99 - 100 * rate)) > 1e-9) return 5;
    if (std::abs(loaded.source.numeric(loaded.field(loaded.bank_objects[bank], "total_liabilities")) - initial_liabilities - 99) > 1e-9) return 6;
    coc::Funds resumed_funds(loaded); coc::BankSettlement resumed(loaded, resumed_funds);
    if (std::abs(resumed.loan_due(loaded, loaded.actors.objects[actor]) - (99 * rate + 1)) > 1e-9) return 7;
}
