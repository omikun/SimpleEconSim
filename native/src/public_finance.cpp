#include "institution_food.hpp"
#include "ordered_arithmetic.hpp"
#include "trace_writer.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
void InstitutionFood::settle_fiscal_reserve(World& world, BankSettlement& banks, Row row,
                                           uint64_t turn, RecordWriter& evidence) {
    const auto& region = regions[row];
    Row bank = world.regions.banks[row];
    if (!region.fiscal_seat || bank == missing) return;

    double debt = banks.service_public_debt(world, bank, region.treasury_object, row, turn);
    int64_t food_milli = government_unmapped_milli.at(region.government);
    for (const auto& site : regions)
        if (site.government == region.government) food_milli += std::llround(site.food * 1000);
    double price = world.source.numeric(world.field(world.regions.objects[row], "food_price"));
    double reserve = region.reserve_target * price * 2;
    double net_worth = funds.cash(region.treasury) + banks.deposit_balance(bank, region.treasury_object)
                      + food_milli / 1000.0 * price - debt;
    double gap = std::max(0.0, reserve - net_worth);

    auto& source = world.source;
    Row history = source.field(world.resolve(world.field(region.government, "borrow_log")), "items");
    source.append_child(history, source.add_number(gap));
    if (gap > .01) {
        double amount = banks.issue_loan(world, bank, region.treasury_object, gap,
                                         banks.lending_capacity(bank), turn, row);
        if (amount > 0)
            evidence << "{\"turn\":" << turn << ",\"kind\":\"bank_loan\",\"actor_id\":"
                     << source.integer(world.field(region.treasury_object, "id"))
                     << ",\"amount\":" << amount << "}\n";
    }

    auto interval = source.integer(world.field(region.government, "tax_adjust_interval"));
    uint32_t count = source.nodes[history].count;
    if (interval == 0 || turn % interval != 0 || count < interval) return;
    OrderedArithmetic recent;
    for (uint32_t i = count - interval; i < count; ++i)
        recent.add(source.numeric(source.child(history, i)), true);
    double average = recent.value() / interval;
    Row tax_rate = world.field(region.government, "tax_rate");
    double rate = source.numeric(tax_rate);
    if (average > reserve * .1) rate *= 1.5;
    else if (average == 0 && net_worth > reserve * 2) rate *= .7;
    rate = std::clamp(rate, .05, .75);
    source.set_number(tax_rate, rate);
    Row point = source.add_collection('o', {});
    source.put(point, "tuple", source.add_collection('l', {source.add_integer(turn), source.add_number(rate)}));
    Row rate_history = source.field(world.resolve(world.field(region.government, "tax_rate_log")), "items");
    source.append_child(rate_history, point);
}
}
