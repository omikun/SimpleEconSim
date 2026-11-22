#include "institution_food.hpp"
#include "ordered_arithmetic.hpp"
#include "trace_writer.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
double InstitutionFood::settle_fiscal_reserve(World& world, BankSettlement& banks, Row row,
                                              uint64_t turn, CoreHistories& histories, Wealth& wealth,
                                              RecordWriter& evidence) {
    const auto& region = regions[row];
    Row bank = world.regions.banks[row];
    if (!region.fiscal_seat || bank == missing) return 0;

    double debt = banks.service_public_debt(world, bank, region.treasury_object, row, turn);
    int64_t food_milli = government_unmapped_milli.at(region.government);
    for (const auto& site : regions)
        if (site.government == region.government) food_milli += std::llround(site.food * 1000);
    double price = world.region_opening_value(row, RegionOpeningValue::FoodPrice);
    double reserve = region.reserve_target * price * 2;
    double net_worth = funds.cash(region.treasury) + banks.deposit_balance(bank, region.treasury_object)
                      + food_milli / 1000.0 * price - debt;
    double gap = std::max(0.0, reserve - net_worth);

    // Income tax is assessed against the wealthiest decile's cash and deposit
    // income for this turn. Keep the ranked rows stable so ties follow the
    // imported actor order, matching the Python reference.
    double tax_collected = 0;
    if (world.taxation_enabled && gap > 0) {
        wealth.clear_region(world, row);
        wealth.refresh_loan_principles(world, row);
        std::vector<Row> ranked;
        for (Row position = world.regions.actor_offsets[row];
             position < world.regions.actor_offsets[row + 1]; ++position) {
            Row actor = world.regions.actor_roster[position];
            if (world.actors.alive[actor]) ranked.push_back(actor);
        }
        if (ranked.size() > 10) {
            std::stable_sort(ranked.begin(), ranked.end(), [&](Row left, Row right) {
                return wealth.value(world, banks, left) > wealth.value(world, banks, right);
            });
            const size_t selected = std::max<size_t>(1, ranked.size() / 10);
            OrderedArithmetic taxable_total;
            std::vector<double> taxable(selected, 0);
            std::vector<double> incomes(selected, 0);
            for (size_t i = 0; i < selected; ++i) {
                Row object = world.actors.objects[ranked[i]];
                Row loss = world.attribute(object, "tax_loss_carryforward");
                incomes[i] = histories.net_income(ranked[i]);
                taxable[i] = std::max(0.0, incomes[i] +
                    (loss == missing ? 0.0 : world.source.numeric(loss)));
                taxable_total.add(taxable[i], true);
            }
            const double base = taxable_total.value();
            Row rate_cell = world.field(region.government, "tax_rate");
            const double statutory_rate = world.source.numeric(rate_cell);
            const double effective_rate = base > 0 ? std::min(statutory_rate, gap / base) : 0;
            for (size_t i = 0; i < selected; ++i) {
                Row actor = ranked[i];
                Row object = world.actors.objects[actor];
                Row loss = world.attribute(object, "tax_loss_carryforward");
                if (taxable[i] <= 0) {
                    if (loss == missing) world.set_attribute(object, "tax_loss_carryforward",
                        world.source.add_number(incomes[i]));
                    else world.source.set_number(loss, world.source.numeric(loss) + incomes[i]);
                    continue;
                }
                if (loss != missing) world.source.set_number(loss, 0);
                const double assessed = taxable[i] * effective_rate;
                const double cash = std::max(0.0, world.actors.cash[actor]);
                const double deposit = banks.deposit_balance(bank, object);
                const double paid = std::min(assessed, cash + deposit);
                const double cash_paid = std::min(cash, paid);
                const double deposit_paid = paid - cash_paid;
                Row account = funds.bind(object);
                if (cash_paid > 0) funds.change(account, -cash_paid);
                double withdrawn = 0;
                if (deposit_paid > 0) {
                    withdrawn = banks.withdraw(world, bank, object, deposit_paid,
                        {row, turn, "income_tax_payment"});
                    funds.change(account, -withdrawn);
                }
                const double received = cash_paid + withdrawn;
                tax_collected += received;
                if (received > 0) funds.change(region.treasury, received);
            }
        }
    }

    Row tax_log = world.attribute(world.regions.objects[row], "tax_distribution_log");
    if (tax_log == missing || world.source.is_null(tax_log)) {
        tax_log = world.new_list({});
        world.set_attribute(world.regions.objects[row], "tax_distribution_log", tax_log);
    }
    Row tax_items = world.source.field(world.resolve(tax_log), "items");
    Row distribution = world.new_dictionary();
    world.dictionary_put(distribution, "total", world.source.add_number(tax_collected));
    world.dictionary_put(distribution, "municipal", world.source.add_number(tax_collected));
    world.dictionary_put(distribution, "provincial", world.source.add_number(0));
    world.dictionary_put(distribution, "national", world.source.add_number(0));
    world.source.append_child(tax_items, distribution);
    gap = std::max(0.0, gap - tax_collected);
    wealth.clear_region(world, row);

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
    if (interval == 0 || turn % interval != 0 || count < interval) return tax_collected;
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
    return tax_collected;
}
}
