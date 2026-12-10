#include "occupation.hpp"
#include "gameplay_schema.hpp"
#include "market_credit.hpp"
#include "market_outlook.hpp"
#include "ordering.hpp"
#include "reproduction.hpp"
#include "wage_claims.hpp"
#include "work_allocation.hpp"
#include "funds.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace coc {
namespace {
Row integer(World& world, uint64_t value) {
    Row node = world.source.add_number(0); world.source.set_integer(node, value); return node;
}
double number(World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
Row agreement(World& world, Row worker, Row firm, uint64_t turn, double hours) {
    Row current = world.attribute(worker, "labor_agreement");
    if (current != missing && !world.source.is_null(current)) {
        current = world.resolve(current);
        const double firm_id = number(world, current, "firm_id", -1);
        const Row active = world.attribute(current, "active");
        if (firm_id == double(world.source.integer(world.field(firm, "id")))
                && active != missing && world.flag(current, "active")) {
            world.set_attribute(current, "hours", world.source.add_number(hours));
            return current;
        }
    }
    Row fields = world.source.add_collection('o', {});
    world.source.put(fields, "worker_id", world.source.add_integer(
        world.source.integer(world.field(worker, "id"))));
    world.source.put(fields, "firm_id", world.source.field(firm, "id"));
    world.source.put(fields, "regime", world.source.add_text("wage"));
    world.source.put(fields, "start_turn", world.source.add_integer(int64_t(turn)));
    world.source.put(fields, "term_turns", world.source.add_integer(0));
    world.source.put(fields, "hours", world.source.add_number(hours));
    world.source.put(fields, "pay_mode", world.source.add_text("cash"));
    world.source.put(fields, "pay_rate", world.source.add_number(number(world, firm, "wage", 0)));
    world.source.put(fields, "deduction_rule", world.source.add_text("none"));
    world.source.put(fields, "exit_rule", world.source.add_text("voluntary"));
    world.source.put(fields, "active", world.source.add_boolean(true));
    world.source.put(fields, "pace", world.source.add_number(1));
    world.source.put(fields, "piece_rate", world.source.add_number(0));
    world.source.put(fields, "quota", world.source.add_number(0));
    Row object = world.resolve(world.new_instance("micro.labor_institutions.LaborAgreement", fields));
    world.set_attribute(worker, "labor_agreement", world.reference(object));
    return object;
}
double contracted_pay(World& world, Row firm, Row worker) {
    double wage = world.actor_wage(world.actor_row(firm), 0);
    Row contract = world.attribute(worker, "labor_agreement");
    if (contract != missing && !world.source.is_null(contract)) {
        contract = world.resolve(contract);
        if (world.flag(contract, "active") && number(world, contract, "firm_id", -1)
                == double(world.source.integer(world.field(firm, "id"))))
            wage = number(world, contract, "pay_rate", wage);
    }
    return std::max(0.0, wage);
}
double contractual_payroll(World& world, Row firm_row) {
    Row firm = world.actors.objects[firm_row];
    double total = 0;
    for (size_t i = 0; i < world.employee_count(firm_row); ++i) {
        Row worker_row = world.employee_at(firm_row, i);
        if (world.actors.alive[worker_row] && world.actors.employers[worker_row] == firm_row)
            total += contracted_pay(world, firm, world.actors.objects[worker_row]);
    }
    return total;
}
void append_labor_status(World& world, Row region, Row worker, Row firm, uint64_t turn,
                         RecordWriter& evidence) {
    Row values = world.new_dictionary();
    world.dictionary_put(values, "turn", integer(world, turn));
    world.dictionary_put(values, "person_id", integer(world, world.actors.ids[worker]));
    world.dictionary_put(values, "before", world.source.add_text("employed"));
    world.dictionary_put(values, "after", world.source.add_text("independent"));
    world.dictionary_put(values, "reason", world.source.add_text("payroll_layoff"));
    world.dictionary_put(values, "employer_before", integer(world, world.actors.ids[firm]));
    world.dictionary_put(values, "employer_after", world.source.add_null());
    Row log = world.attribute(world.regions.objects[region], "labor_status_events");
    std::vector<Row> rows;
    if (log != missing && !world.source.is_null(log)) {
        Row items = world.source.field(world.resolve(log), "items");
        const uint32_t count = world.source.nodes[items].count;
        const uint32_t start = count > 499 ? count - 499 : 0;
        for (uint32_t i = start; i < count; ++i) rows.push_back(world.source.child(items, i));
    }
    rows.push_back(values);
    world.set_attribute(world.regions.objects[region], "labor_status_events", world.new_list(rows));
    evidence << "{\"turn\":" << turn << ",\"kind\":\"labor_status_change\",\"person_id\":"
             << world.actors.ids[worker] << ",\"before\":\"employed\",\"after\":\"independent\","
             << "\"reason\":\"payroll_layoff\",\"employer_before\":"
             << world.actors.ids[firm] << ",\"employer_after\":null}\n";
}
void close_insolvent_firm(World& world, BankSettlement& banks, Funds& funds,
                          Row region, Row firm_row, uint64_t turn, RecordWriter& evidence) {
    const Row firm = world.actors.objects[firm_row];
    wage_claims::liquidate_firm_wage_arrears(world, funds, region, firm_row);
    Row recipient = missing;
    Row owner = world.attribute(firm, "owner");
    if (owner != missing && !world.source.is_null(owner)) {
        const Row candidate = world.actor_row(world.resolve(owner));
        if (candidate != missing && world.actors.alive[candidate]) recipient = candidate;
    }
    if (recipient == missing) {
        const Row institutions = world.field(world.regions.objects[region], "_institutions");
        const Row government = world.field(institutions, "gov");
        if (government != missing && !world.source.is_null(government)) {
            const Row agent = world.field(world.resolve(government), "agent");
            if (agent != missing && !world.source.is_null(agent)) recipient = world.actor_row(world.resolve(agent));
        }
    }
    const Row bank = world.regions.banks[region];
    if (bank != missing) {
        const double deposit = banks.deposit_balance(bank, firm);
        if (deposit > 0 && !banks.is_frozen(bank))
            banks.withdraw(world, bank, firm, deposit, {region, turn, "firm_liquidation"});
    }
    const double cash = std::max(0.0, funds.cash(funds.bind(firm)));
    if (cash > 0 && recipient != missing) {
        funds.change(funds.bind(firm), -cash);
        funds.change(funds.bind(world.actors.objects[recipient]), cash);
    }
    if (recipient != missing) {
        const Row recipient_begin = world.actors.inventory_offsets[recipient];
        const Row firm_begin = world.actors.inventory_offsets[firm_row];
        const Row firm_end = world.actors.inventory_offsets[firm_row + 1];
        const size_t count = firm_end - firm_begin;
        for (size_t good = 0; good < count; ++good) {
            const double quantity = world.actors.inventory[firm_begin + good];
            if (quantity <= 0) continue;
            world.actors.inventory[firm_begin + good] = 0;
            world.actors.inventory[recipient_begin + good] += quantity;
            world.set_actor_inventory_graph_number(firm_row, uint32_t(good), 0);
            world.set_actor_inventory_graph_number(recipient, uint32_t(good),
                world.actors.inventory[recipient_begin + good]);
        }
    }
    world.set_attribute(firm, "business_closed", world.source.add_boolean(true));
    world.actors.business_closed[firm_row] = 1;
    world.set_attribute(firm, "closed_turn", world.source.add_integer(int64_t(turn)));
    world.set_attribute(firm, "max_employees", world.source.add_integer(0));
    if (owner != missing && !world.source.is_null(owner)) {
        const Row owner_row = world.actor_row(world.resolve(owner));
        if (owner_row != missing && world.actors.company_owner_slots[owner_row] == firm_row) {
            world.set_attribute(world.actors.objects[owner_row], "company_owned", world.source.add_null());
            world.actors.company_owned[owner_row] = 0;
            world.actors.company_owner_slots[owner_row] = missing;
        }
    }
    evidence << "{\"turn\":" << turn << ",\"kind\":\"firm_closed\",\"firm_id\":"
             << world.actors.ids[firm_row] << ",\"recipient_id\":"
             << (recipient == missing ? -1 : int64_t(world.actors.ids[recipient]))
             << ",\"reason\":\"payroll_insolvency\"}\n";
}
}
OccupationEntry::OccupationEntry(World& world) {
    for (Row row = 0; row < world.actors.objects.size(); ++row) append_actor(world, row);
    events.reserve(eligible.size());
}
void OccupationEntry::append_actor(const World& world, Row row) {
    Row actor = world.actors.objects[row];
    auto output = world.actor_output_name(row);
    bool primary_missing = !world.actors.has_primary_livelihood[row];
    eligible.push_back(world.flag(actor, "alive") && !world.flag(actor, "is_corporation") && !world.flag(actor, "is_government")
                       && !world.flag(actor, "military_unit_id") && primary_missing && output != "none" && output != "gov");
    Row employer = world.actors.employers[row];
    if (employer == missing) prior.emplace_back("none");
    else {
        prior.emplace_back(world.actor_output_name(employer));
    }
    entered.push_back(0);
}
void OccupationEntry::evaluate_firm_contracts(World& world, Row region, uint64_t turn) {
    const Row region_object = world.regions.objects.at(region);
    const double cap = world.regions.workday_cap.at(region);
    const double safety_mandate = number(world, region_object, "safety_mandate", 0);
    const Row begin = world.regions.actor_offsets.at(region);
    const Row end = world.regions.actor_offsets.at(region + 1);
    for (Row position = begin; position < end; ++position) {
        const Row firm_row = world.regions.actor_roster[position];
        if (!world.actors.alive[firm_row] || world.actors.business_closed[firm_row]
                || !world.has_actor_role(firm_row, CorporationRole)) continue;
        const Row firm = world.actors.objects[firm_row];
        double shift = world.actors.shift_hours[firm_row];
        if (shift > cap) shift = cap;
        const size_t workers = world.employee_count(firm_row);
        const double payroll = workers * world.actor_wage(firm_row, 1.0);
        const size_t max_workers = size_t(std::max(0.0, number(world, firm, "max_employees", 10)));
        if (shift < cap && (world.actors.cash[firm_row] < payroll * 4 || workers < max_workers))
            shift = std::min(cap, shift + 0.5);
        world.actors.shift_hours[firm_row] = shift;
        world.set_attribute(firm, "shift_hours", world.source.add_number(shift));
        world.actors.actor_state_dirty[firm_row] |= 1;
        if (number(world, firm, "safety_investment") < safety_mandate) {
            world.set_attribute(firm, "safety_investment", world.source.add_number(safety_mandate));
        }
        for (size_t index = 0; index < workers; ++index) {
            const Row worker_row = world.employee_at(firm_row, index);
            const Row worker = world.actors.objects[worker_row];
            world.actors.shift_hours[worker_row] = shift;
            world.set_attribute(worker, "shift_hours", world.source.add_number(shift));
            world.actors.actor_state_dirty[worker_row] |= 1;
            agreement(world, worker, firm, turn, shift);
        }
    }
}
void OccupationEntry::fund_opening_payroll(World& world, BankSettlement& banks, MarketResults& results,
                                            const WorkAllocation& work, const MarketSales& sales,
                                            Funds& funds, Row region, uint64_t turn,
                                            RecordWriter& evidence) {
    const Row bank = world.regions.banks.at(region);
    if (bank == missing) return;
    const Row begin = world.regions.actor_offsets.at(region);
    const Row end = world.regions.actor_offsets.at(region + 1);
    for (Row position = begin; position < end; ++position) {
        const Row firm_row = world.regions.actor_roster[position];
        if (!world.actors.alive[firm_row] || !world.has_actor_role(firm_row, CorporationRole)
                || world.actors.business_closed[firm_row]) continue;
        const Row firm = world.actors.objects[firm_row];
        const size_t employees_before = world.employee_count(firm_row);
        const double cash_before = world.actors.cash[firm_row];
        const double loan_principal_before = banks.loan_principal(firm);
        double required = contractual_payroll(world, firm_row);
        const double payroll_required = required;
        const double cash = world.actors.cash[firm_row];
        if (cash < required) {
            const double deposit = std::min(banks.accessible_deposits(bank, firm), required - cash);
            if (deposit > 0) banks.withdraw(world, bank, firm, deposit, {region, turn, "opening_payroll_funding"});
            double shortfall = std::max(0.0, required - world.actors.cash[firm_row]);
            if (shortfall > 0 && banks.lending_capacity(bank) > 0) {
                const auto recent = results.recent(firm_row);
                const MarketOutlook expected = corporate_credit_outlook(world, banks, work, sales, firm_row, turn);
                const double interest_cost = shortfall * banks.loan_rate(bank);
                MarketCreditInputs policy{banks.lending_capacity(bank), recent.second,
                    expected.value - interest_cost,
                    banks.loan_rate(bank), int(results.loss_turns(firm_row)),
                    int(max_unprofitable_borrow_turns), true, false, false, recent.first,
                    expected.available, expected.known};
                const MarketCreditLimit limit = market_credit_limit(policy);
                double allowed = limit.available ? limit.amount : 0;
                if (allowed <= 0 && world.flag(world.regions.objects.at(region), "era1_2_tech_enabled")
                        && !banks.is_frozen(bank) && int(results.loss_turns(firm_row)) < int(max_unprofitable_borrow_turns)) {
                    // Allow raw-resource and newly incorporated firms to borrow working-capital payroll credit
                    allowed = std::min(shortfall, banks.lending_capacity(bank));
                }
                if (allowed > 0)
                    banks.issue_loan(world, bank, firm, shortfall, allowed, turn, region);
            }
        }
        while (world.actors.cash[firm_row] + 1e-9 < required && world.employee_count(firm_row) > 0) {
            const Row worker_row = world.employee_at(firm_row, world.employee_count(firm_row) - 1);
            const Row worker = world.actors.objects[worker_row];
            const double removed_pay = contracted_pay(world, firm, worker);
            world.set_attribute(worker, "employer", world.source.add_null());
            world.actors.employers[worker_row] = missing;
            world.actors.employee_index_dirty = true;
            Row contract = world.attribute(worker, "labor_agreement");
            if (contract != missing && !world.source.is_null(contract))
                world.set_attribute(world.resolve(contract), "active", world.source.add_boolean(false));
            append_labor_status(world, region, worker_row, firm_row, turn, evidence);
            world.rebuild_employee_index();
            required = std::max(0.0, required - removed_pay);
        }
        if (world.employee_count(firm_row) == 0 && world.actors.cash[firm_row] <= 20.0)
            close_insolvent_firm(world, banks, funds, region, firm_row, turn, evidence);
        evidence << "{\"turn\":" << turn << ",\"kind\":\"corporate_payroll_funding_decision\","
                 << "\"firm_id\":" << world.actors.ids[firm_row]
                 << ",\"employees_before\":" << employees_before
                 << ",\"employees_after\":" << world.employee_count(firm_row)
                 << ",\"cash_before\":" << cash_before
                 << ",\"cash_after\":" << world.actors.cash[firm_row]
                 << ",\"wage\":" << world.actor_wage(firm_row)
                 << ",\"payroll_required\":" << payroll_required
                 << ",\"bank_credit_received\":"
                 << banks.loan_principal(firm) - loan_principal_before
                 << ",\"layoffs\":" << (employees_before - world.employee_count(firm_row))
                 << ",\"firm_survives\":"
                 << (world.actors.business_closed[firm_row] ? "false" : "true") << "}\n";
    }
    // Anti-involution horizontal M&A (buyouts): when >=2 competing corporations operate in
    // an oversupplied sector (D/S < 0.95), a profitable dominant firm can buy out a distressed
    // or smaller rival, absorbing inventory/half machinery and mothballing excess capacity.
    std::unordered_map<Row, std::vector<Row>> firms_by_good;
    for (Row position = begin; position < end; ++position) {
        const Row firm_row = world.regions.actor_roster[position];
        if (!world.actors.alive[firm_row] || !world.has_actor_role(firm_row, CorporationRole)
                || world.actors.business_closed[firm_row]) continue;
        firms_by_good[world.actors.outputs[firm_row]].push_back(firm_row);
    }
    Row tile = world.regions.objects[region];
    Row dr_log = world.attribute(tile, "demand_ratio_log");
    auto last_ds_for = [&](std::string_view gname) -> double {
        if (dr_log == missing || world.source.is_null(dr_log)) return 1.0;
        Row items = world.source.field(world.resolve(dr_log), "items");
        for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
            Row pair = world.source.child(items, k);
            Row kobj = world.resolve(world.source.child(pair, 0));
            Row kn = world.source.nodes[kobj].tag == 'o' ? world.source.find(kobj, "name") : missing;
            std::string_view ks = kn != missing ? world.source.string(kn)
                : (world.source.nodes[kobj].tag == 's' ? world.source.string(kobj) : std::string_view{});
            if (ks != gname) continue;
            Row series = world.resolve(world.source.child(pair, 1));
            Row vals = world.source.nodes[series].tag == 'l' ? series : world.source.field(series, "items");
            if (world.source.nodes[vals].count > 0)
                return world.source.numeric(world.source.child(vals, world.source.nodes[vals].count - 1));
            break;
        }
        return 1.0;
    };
    for (auto& [good_id, firms] : firms_by_good) {
        if (firms.size() < 2) continue;
        const std::string gname(world.commodity_name(good_id));
        const double last_ds = last_ds_for(gname);
        if (last_ds <= 0.0 || last_ds >= 0.95) continue;
        std::sort(firms.begin(), firms.end(), [&](Row a, Row b) {
            size_t ea = world.employee_count(a), eb = world.employee_count(b);
            if (ea != eb) return ea > eb;
            if (world.actors.cash[a] != world.actors.cash[b]) return world.actors.cash[a] > world.actors.cash[b];
            return world.actors.ids[a] < world.actors.ids[b];
        });
        const Row acq_row = firms[0];
        const Row acq = world.actors.objects[acq_row];
        if (results.loss_turns(acq_row) > 0) continue;
        const size_t acq_emp = world.employee_count(acq_row);
        const double acq_payroll = contractual_payroll(world, acq_row);
        const double acq_dep = (bank != missing && !banks.is_frozen(bank)) ? banks.accessible_deposits(bank, acq) : 0.0;
        const double acq_liquid = world.actors.cash[acq_row] + acq_dep;
        Row tgt_row = missing;
        for (size_t i = 1; i < firms.size(); ++i) {
            Row cand = firms[i];
            size_t c_emp = world.employee_count(cand);
            double c_payroll = contractual_payroll(world, cand);
            bool distressed = (results.loss_turns(cand) >= 2) || (world.actors.cash[cand] < 2.0 * c_payroll);
            bool small_glut = (last_ds < 0.85) && (c_emp <= std::max<size_t>(1, acq_emp / 2));
            if (distressed || small_glut) { tgt_row = cand; break; }
        }
        if (tgt_row == missing) continue;
        const Row tgt = world.actors.objects[tgt_row];
        const double t_mach = std::max(0.0, number(world, tgt, "machinery_level", 1.0) - number(world, tgt, "broken_machinery", 0.0));
        double inv_val = 0.0;
        const Row t_begin = world.actors.inventory_offsets[tgt_row];
        const Row t_end = world.actors.inventory_offsets[tgt_row + 1];
        for (Row cid = 0; cid < t_end - t_begin; ++cid) {
            double q = world.actors.inventory[t_begin + cid];
            if (q <= 0.0) continue;
            Row rec = world.region_recipe(region, cid);
            Row pn = rec != missing ? world.dictionary_find(rec, "price") : missing;
            double p = (pn != missing && !world.source.is_null(pn)) ? world.source.numeric(pn) : 1.0;
            inv_val += q * p;
        }
        const double distress_mult = results.loss_turns(tgt_row) >= 2 ? 0.75 : 1.0;
        const double equity_price = std::round(std::max(10.0, (t_mach * 25.0 + inv_val * 0.5) * distress_mult) * 100.0) / 100.0;
        if (acq_liquid - equity_price < 2.0 * acq_payroll) continue;
        if (world.actors.cash[acq_row] < equity_price && bank != missing && acq_dep > 0.0) {
            double need = std::min(acq_dep, equity_price - world.actors.cash[acq_row]);
            if (need > 0.0) banks.withdraw(world, bank, acq, need, {region, turn, "corporate_buyout"});
        }
        if (world.actors.cash[acq_row] + 1e-9 < equity_price) continue;
        Row recipient = missing;
        Row owner = world.attribute(tgt, "owner");
        if (owner != missing && !world.source.is_null(owner)) {
            Row cand = world.actor_row(world.resolve(owner));
            if (cand != missing && world.actors.alive[cand]) recipient = cand;
        }
        if (recipient == missing) {
            Row inst = world.field(tile, "_institutions");
            Row gov = world.field(inst, "gov");
            if (gov != missing && !world.source.is_null(gov)) {
                Row ga = world.field(world.resolve(gov), "agent");
                if (ga != missing && !world.source.is_null(ga)) recipient = world.actor_row(world.resolve(ga));
            }
        }
        if (recipient == missing) continue;
        // 1. Transfer equity_price from acquirer -> target owner (strict cash conservation)
        funds.change(funds.bind(acq), -equity_price);
        funds.change(funds.bind(world.actors.objects[recipient]), equity_price);
        // 2. Withdraw target deposit & transfer target cash -> target owner
        if (bank != missing && !banks.is_frozen(bank)) {
            double t_dep = banks.deposit_balance(bank, tgt);
            if (t_dep > 0.0) banks.withdraw(world, bank, tgt, t_dep, {region, turn, "buyout_liquidation"});
        }
        const double t_cash = std::max(0.0, funds.cash(funds.bind(tgt)));
        if (t_cash > 0.0) {
            funds.change(funds.bind(tgt), -t_cash);
            funds.change(funds.bind(world.actors.objects[recipient]), t_cash);
        }
        // 3. Transfer target inventory -> acquirer
        const Row a_begin = world.actors.inventory_offsets[acq_row];
        for (Row cid = 0; cid < t_end - t_begin; ++cid) {
            double q = world.actors.inventory[t_begin + cid];
            if (q <= 0.0) continue;
            world.actors.inventory[t_begin + cid] = 0.0;
            world.actors.inventory[a_begin + cid] += q;
            world.set_actor_inventory_graph_number(tgt_row, uint32_t(cid), 0.0);
            world.set_actor_inventory_graph_number(acq_row, uint32_t(cid), world.actors.inventory[a_begin + cid]);
        }
        // 4. Absorb 50% of target working machinery; mothball 50% to cut excess capacity
        const double absorbed_mach = std::round(t_mach * 0.5 * 1000.0) / 1000.0;
        const double mothballed_mach = std::round((t_mach - absorbed_mach) * 1000.0) / 1000.0;
        world.set_attribute(acq, "machinery_level",
            world.source.add_number(number(world, acq, "machinery_level", 1.0) + absorbed_mach));
        // 5. Transfer employees up to acquirer max_employees; release redundant workers
        const size_t acq_max = size_t(std::max(0.0, number(world, acq, "max_employees", 10.0)));
        size_t absorbed_w = 0, released_w = 0;
        std::vector<Row> tgt_workers;
        for (size_t wi = 0; wi < world.employee_count(tgt_row); ++wi)
            tgt_workers.push_back(world.employee_at(tgt_row, wi));
        for (Row wr : tgt_workers) {
            Row wobj = world.actors.objects[wr];
            if (world.employee_count(acq_row) + absorbed_w < acq_max) {
                world.set_attribute(wobj, "employer", world.reference(acq));
                world.actors.employers[wr] = acq_row;
                ++absorbed_w;
            } else {
                world.set_attribute(wobj, "employer", world.source.add_null());
                world.actors.employers[wr] = missing;
                Row contract = world.attribute(wobj, "labor_agreement");
                if (contract != missing && !world.source.is_null(contract))
                    world.set_attribute(world.resolve(contract), "active", world.source.add_boolean(false));
                append_labor_status(world, region, wr, tgt_row, turn, evidence);
                ++released_w;
            }
        }
        world.actors.employee_index_dirty = true;
        world.rebuild_employee_index();
        // 6. Close target firm
        world.actors.business_closed[tgt_row] = 1;
        world.actors.alive[tgt_row] = 0;
        world.set_attribute(tgt, "business_closed", world.source.add_boolean(true));
        world.set_attribute(tgt, "alive", world.source.add_boolean(false));
        world.actors.actor_state_dirty[tgt_row] |= 1;
        evidence << "{\"turn\":" << turn << ",\"kind\":\"corporate_buyout\",\"acquirer_id\":"
                 << world.actors.ids[acq_row] << ",\"target_id\":" << world.actors.ids[tgt_row]
                 << ",\"good\":\"" << gname << "\",\"price_paid\":" << equity_price
                 << ",\"demand_ratio\":" << last_ds << ",\"workers_absorbed\":" << absorbed_w
                 << ",\"workers_released\":" << released_w
                 << ",\"machinery_mothballed\":" << mothballed_mach << "}\n";
    }
}
void OccupationEntry::incorporate_firms(World& world, BankSettlement& banks, Funds& funds,
                                        ActorOrder& order, Reproduction& reproduction,
                                        Row region, uint64_t turn, RecordWriter& evidence) {
    (void)banks;
    Row tile = world.regions.objects.at(region);
    if (!world.flag(tile, "era1_2_tech_enabled") || turn < 5) return;
    const Row begin = world.regions.actor_offsets.at(region);
    const Row end = world.regions.actor_offsets.at(region + 1);
    const Row food_good = world.commodity_id("food");
    const double cpi = world.region_cpi(region);
    const double safety_mandate = number(world, tile, "safety_mandate", 0.0);
    std::unordered_map<Row, size_t> corps_by_good;
    std::unordered_map<Row, double> max_wage_by_good;
    for (Row pos = begin; pos < end; ++pos) {
        const Row row = world.regions.actor_roster[pos];
        if (!world.actors.alive[row] || world.actors.business_closed[row]
                || !world.has_actor_role(row, CorporationRole)) continue;
        Row out_cid = world.actors.outputs[row];
        ++corps_by_good[out_cid];
        double w = world.actor_wage(row, 0.0);
        if (w > max_wage_by_good[out_cid]) max_wage_by_good[out_cid] = w;
    }
    const Row bank = world.regions.banks[region];
    Row currency_node = world.attribute(tile, "home_currency");
    std::string currency_str = (currency_node != missing && !world.source.is_null(currency_node))
        ? std::string(world.source.string(currency_node)) : std::string("LOCAL");
    for (Row pos = begin; pos < end; ++pos) {
        const Row founder_row = world.regions.actor_roster[pos];
        if (!world.actors.alive[founder_row]
                || world.has_actor_role(founder_row, CorporationRole)
                || world.has_actor_role(founder_row, GovernmentRole)
                || world.has_actor_role(founder_row, TraderRole)
                || world.has_actor_role(founder_row, LordRole)
                || world.actors.employers[founder_row] != missing
                || world.actors.company_owned[founder_row]
                || world.actors.company_owner_slots[founder_row] != missing) continue;
        Row founder_obj = world.actors.objects[founder_row];
        if (world.flag(founder_obj, "military_unit_id")) continue;
        const double cash = world.actors.cash[founder_row];
        if (cash <= 400.0) continue;
        const Row out_cid = world.actors.outputs[founder_row];
        if (out_cid == missing || out_cid == food_good) continue;
        const std::string_view gname = world.commodity_name(out_cid);
        if (gname == "food" || gname == "gov" || gname == "none") continue;
        if (corps_by_good[out_cid] >= 4) continue;
        const double equity = std::round(std::min(cash * 0.30, cash - 60.0) * 100.0) / 100.0;
        if (equity < 20.0) continue;
        const double wage = max_wage_by_good[out_cid] > 0.0
            ? max_wage_by_good[out_cid] * 1.05 : std::max(1.0, cpi * 1.5);
        uint64_t h = world.actors.ids[founder_row] * 0x9E3779B97F4A7C15ULL ^ (turn * 0xBF58476D1CE4E5B9ULL) ^ 0xC099ULL;
        h ^= h >> 30; h *= 0xBF58476D1CE4E5B9ULL; h ^= h >> 27; h *= 0x94D049BB133111EBULL; h ^= h >> 31;
        const int64_t capacity = 10 + int64_t(h % 16);
        uint64_t comp_id = 0;
        Row comp_ref = reproduction.clone_agent_template(comp_id);
        Row comp_obj = world.resolve(comp_ref);
        world.set_attribute(comp_obj, "id", world.source.add_integer(int64_t(comp_id)));
        world.set_attribute(comp_obj, "birth_round", world.source.add_integer(int64_t(turn)));
        world.set_attribute(comp_obj, "is_corporation", world.source.add_boolean(true));
        world.set_attribute(comp_obj, "alive", world.source.add_boolean(true));
        world.set_attribute(comp_obj, "business_closed", world.source.add_boolean(false));
        world.set_attribute(comp_obj, "is_native_child", world.source.add_boolean(false));
        world.set_attribute(comp_obj, "is_trader", world.source.add_boolean(false));
        world.set_attribute(comp_obj, "is_government", world.source.add_boolean(false));
        world.set_attribute(comp_obj, "is_lord", world.source.add_boolean(false));
        world.set_attribute(comp_obj, "owner", world.reference(founder_obj));
        world.set_attribute(comp_obj, "employer", world.source.add_null());
        world.set_attribute(comp_obj, "company_owned", world.source.add_null());
        world.set_attribute(comp_obj, "parent", world.source.add_null());
        world.set_attribute(comp_obj, "employees", world.new_list({}));
        world.set_attribute(comp_obj, "output", world.field(founder_obj, "output"));
        world.set_attribute(comp_obj, "wage", world.source.add_number(wage));
        world.set_attribute(comp_obj, "max_employees", world.source.add_integer(capacity));
        world.set_attribute(comp_obj, "shift_hours", world.source.add_number(8.0));
        world.set_attribute(comp_obj, "safety_investment", world.source.add_number(safety_mandate));
        const double founder_mach = std::max(1.0, number(world, founder_obj, "machinery_level", 1.0));
        world.set_attribute(comp_obj, "machinery_level", world.source.add_number(founder_mach));
        world.set_attribute(comp_obj, "broken_machinery", world.source.add_number(0.0));
        if (founder_mach > 1.0)
            world.set_attribute(founder_obj, "machinery_level", world.source.add_number(1.0));
        world.set_attribute(comp_obj, "region", world.source.add_text(world.regions.names[region]));
        world.set_attribute(comp_obj, "home_currency", world.source.add_text(currency_str));
        world.set_attribute(comp_obj, "_bank_ref", bank == missing ? world.source.add_null()
            : world.reference(world.bank_objects[bank]));
        world.set_attribute(comp_obj, "primary_livelihood", world.source.add_null());
        world.set_attribute(comp_obj, "livelihood_started_turn", world.source.add_integer(int64_t(turn)));
        // Strict cash conservation: founder -> company equity
        funds.change(funds.bind(founder_obj), -equity);
        world.set_attribute(comp_obj, "cash", world.source.add_number(equity));
        // Zero company inventory and transfer founder's non-food inventory
        Row comp_inv = world.source.field(world.resolve(world.attribute(comp_obj, "inventory")), "items");
        const uint32_t gcount = world.source.nodes[comp_inv].count;
        const Row f_inv_begin = world.actors.inventory_offsets[founder_row];
        for (uint32_t cid = 0; cid < gcount; ++cid) {
            double qty = 0.0;
            if (cid != food_good && cid < (world.actors.inventory_offsets[founder_row + 1] - f_inv_begin)) {
                qty = std::max(0.0, world.actors.inventory[f_inv_begin + cid]);
                if (qty > 0.0) {
                    world.actors.inventory[f_inv_begin + cid] = 0.0;
                    world.set_actor_inventory_graph_number(founder_row, cid, 0.0);
                }
            }
            world.source.edges[world.source.nodes[comp_inv].start + cid] = world.source.add_number(qty);
        }
        world.set_attribute(founder_obj, "company_owned", comp_ref);
        world.actors.company_owned[founder_row] = 1;
        order.record_appended(world, region, comp_ref);
        ++corps_by_good[out_cid];
        if (wage > max_wage_by_good[out_cid]) max_wage_by_good[out_cid] = wage;
        evidence << "{\"turn\":" << turn << ",\"kind\":\"corporate_incorporation\",\"firm_id\":"
                 << comp_id << ",\"founder_id\":" << world.actors.ids[founder_row]
                 << ",\"good\":\"" << gname << "\",\"equity\":" << equity
                 << ",\"wage\":" << wage << ",\"max_employees\":" << capacity
                 << ",\"machinery_level\":" << founder_mach << "}\n";
    }
}
void OccupationEntry::adjust_wages_and_hire(World& world, BankSettlement& banks, Row region, uint64_t turn,
                                            RecordWriter& evidence) {
    Row tile = world.regions.objects.at(region);
    if (!world.flag(tile, "era1_2_tech_enabled")) return;
    const Row begin = world.regions.actor_offsets.at(region);
    const Row end = world.regions.actor_offsets.at(region + 1);
    const Row bank = world.regions.banks.at(region);
    const double bank_cap = (bank != missing && !banks.is_frozen(bank)) ? banks.lending_capacity(bank) : 0.0;
    auto firm_funding = [&](Row frow) -> double {
        Row fobj = world.actors.objects[frow];
        double dep = (bank != missing && !banks.is_frozen(bank)) ? banks.accessible_deposits(bank, fobj) : 0.0;
        return std::max(0.0, world.actors.cash[frow]) + dep + bank_cap;
    };
    std::vector<Row> firms;
    size_t total_vacancies = 0, job_seekers = 0;
    std::unordered_set<uint64_t> farm_operators;
    for (Row f : world.farms.region_rows[region])
        if (world.farms.area[f] > 0.0) farm_operators.insert(world.farms.operator_ids[f]);
    for (Row pos = begin; pos < end; ++pos) {
        const Row row = world.regions.actor_roster[pos];
        if (!world.actors.alive[row]) continue;
        if (world.has_actor_role(row, CorporationRole)) {
            if (world.actors.business_closed[row]) continue;
            size_t max_emp = size_t(std::max(0.0, number(world, world.actors.objects[row], "max_employees", 10.0)));
            if (max_emp == 0) continue;
            firms.push_back(row);
            size_t cur = world.employee_count(row);
            double fw = world.actor_wage(row, 1.0);
            if (cur < max_emp && firm_funding(row) >= double(cur + 1) * fw)
                total_vacancies += (max_emp - cur);
        } else if (!world.has_actor_role(row, GovernmentRole)
                && !world.has_actor_role(row, TraderRole)
                && !world.has_actor_role(row, LordRole)
                && world.actors.employers[row] == missing
                && !world.actors.company_owned[row]
                && !farm_operators.count(world.actors.ids[row])) {
            const double born = world.actors.birth_round[row];
            const double elapsed = std::max(0.0, double(turn) - born);
            const double age = world.has_actor_role(row, NativeChildRole) ? elapsed
                : born < 0 ? double(turn) - born : (world.actors.founding_age_offset[row] > 0
                    ? world.actors.founding_age_offset[row] : 22.0) + elapsed;
            if (age >= 16.0) ++job_seekers;
        }
    }
    if (firms.empty()) return;
    const Row food_good = world.commodity_id("food");
    auto recipe_num = [&](Row cid, std::string_view key, double fallback) -> double {
        if (cid == missing) return fallback;
        Row rec = world.region_recipe(region, cid);
        Row node = rec != missing ? world.dictionary_find(rec, key) : missing;
        return (node != missing && !world.source.is_null(node)) ? world.source.numeric(node) : fallback;
    };
    const double food_price = std::max(0.1, recipe_num(food_good, "price", 1.0));
    const double cpi = world.region_cpi(region);
    const double tightness = double(total_vacancies) / double(std::max<size_t>(1, job_seekers));
    const double base_sub = cpi * 1.25;
    const double res_wage = (tightness > 1.0)
        ? base_sub * (1.0 + std::min(2.0, 0.40 * (tightness - 1.0)))
        : base_sub * 0.85;
    // 1. Dynamic wage adjustment
    for (Row frow : firms) {
        Row fobj = world.actors.objects[frow];
        const size_t cur_w = world.employee_count(frow);
        const size_t max_w = size_t(std::max(0.0, number(world, fobj, "max_employees", 10.0)));
        const bool has_vac = cur_w < max_w;
        double wage = world.actor_wage(frow, std::max(1.0, cpi * 1.5));
        const double payroll = double(cur_w) * wage;
        const double cash = world.actors.cash[frow];
        const Row out_cid = world.actors.outputs[frow];
        const double out_p = recipe_num(out_cid, "price", 1.0);
        double in_cost = 0.0;
        Row rec = out_cid != missing ? world.region_recipe(region, out_cid) : missing;
        Row in_node = rec != missing ? world.dictionary_find(rec, "input") : missing;
        if (in_node != missing && !world.source.is_null(in_node)) {
            Row in_obj = world.resolve(in_node);
            Row in_name = world.source.nodes[in_obj].tag == 'o' ? world.source.find(in_obj, "name") : missing;
            if (in_name != missing) {
                Row in_cid = world.commodity_id(world.source.string(in_name));
                in_cost = recipe_num(in_cid, "price", 0.0) * recipe_num(out_cid, "input_units", 1.0);
            }
        }
        const double base_prod = std::max(1.0, recipe_num(out_cid, "production", 1.0));
        const double mach = std::max(1.0, number(world, fobj, "machinery_level", 1.0));
        const double mrpl = std::max(cpi * 0.5, (out_p - in_cost) * base_prod * mach * 0.90);
        const double liquid = firm_funding(frow);
        if (cur_w == 0 && wage > res_wage * 1.05) {
            wage = std::max(res_wage, wage * 0.90);
        } else if (tightness > 1.0) {
            if ((wage < res_wage || has_vac) && liquid >= payroll + wage && wage < mrpl) {
                double inc = std::max(0.05, wage * 0.05 * std::min(1.5, tightness - 1.0));
                wage = std::min(mrpl, wage + inc);
            }
        } else if (liquid > payroll * 2.0 && has_vac && wage < mrpl) {
            wage = std::min(mrpl, wage * 1.02);
        } else if (tightness < 0.8 && cash < payroll && cur_w > 0) {
            wage = std::max(cpi * 0.85, wage * 0.96);
        }
        wage = std::max(0.05, std::round(wage * 100.0) / 100.0);
        world.actors.wage[frow] = wage;
        world.actors.wage_present[frow] = 1;
        world.set_attribute(fobj, "wage", world.source.add_number(wage));
    }
    // 2. Sort hiring firms by offered wage descending (no cash buffer required; firms can borrow payroll)
    struct HiringFirm { Row row; double wage; size_t cur; size_t max_w; double funding; };
    std::vector<HiringFirm> hiring;
    for (Row frow : firms) {
        size_t cur = world.employee_count(frow);
        size_t max_w = size_t(std::max(0.0, number(world, world.actors.objects[frow], "max_employees", 10.0)));
        double wage = world.actor_wage(frow, 1.0);
        double funding = firm_funding(frow);
        if (cur < max_w && wage >= res_wage && funding >= double(cur + 1) * wage)
            hiring.push_back({frow, wage, cur, max_w, funding});
    }
    if (hiring.empty()) return;
    std::sort(hiring.begin(), hiring.end(), [&](const HiringFirm& a, const HiringFirm& b) {
        if (a.wage != b.wage) return a.wage > b.wage;
        return world.actors.ids[a.row] < world.actors.ids[b.row];
    });
    bool any_hired = false;
    for (Row pos = begin; pos < end; ++pos) {
        const Row wrow = world.regions.actor_roster[pos];
        if (!world.actors.alive[wrow]
                || world.has_actor_role(wrow, CorporationRole)
                || world.has_actor_role(wrow, GovernmentRole)
                || world.has_actor_role(wrow, TraderRole)
                || world.has_actor_role(wrow, LordRole)
                || world.actors.employers[wrow] != missing
                || world.actors.company_owned[wrow]
                || farm_operators.count(world.actors.ids[wrow])) continue;
        Row wobj = world.actors.objects[wrow];
        if (world.flag(wobj, "military_unit_id")) continue;
        const double born = world.actors.birth_round[wrow];
        const double elapsed = std::max(0.0, double(turn) - born);
        const double age = world.has_actor_role(wrow, NativeChildRole) ? elapsed
            : born < 0 ? double(turn) - born : (world.actors.founding_age_offset[wrow] > 0
                ? world.actors.founding_age_offset[wrow] : 22.0) + elapsed;
        if (age < 16.0) continue;
        // Wealthy independent artisans stay solo unless cash-strapped or out-earned
        const double wcash = world.actors.cash[wrow];
        if (wcash > cpi * 80.0) continue;
        const Row w_out = world.actors.outputs[wrow];
        const double solo_est = (w_out == food_good) ? food_price * 0.8
            : recipe_num(w_out, "price", 1.0) * recipe_num(w_out, "production", 1.0) * 0.5;
        for (auto& hf : hiring) {
            if (hf.cur >= hf.max_w) continue;
            if (hf.funding < double(hf.cur + 1) * hf.wage) continue;
            if (hf.wage < solo_est * 0.85 && wcash > cpi * 15.0) continue;
            Row fobj = world.actors.objects[hf.row];
            world.set_attribute(wobj, "employer", world.reference(fobj));
            world.actors.employers[wrow] = hf.row;
            world.actors.employee_index_dirty = true;
            const double shift = world.actors.shift_hours[hf.row];
            world.actors.shift_hours[wrow] = shift;
            world.set_attribute(wobj, "shift_hours", world.source.add_number(shift));
            agreement(world, wobj, fobj, turn, shift);
            ++hf.cur;
            any_hired = true;
            evidence << "{\"turn\":" << turn << ",\"kind\":\"corporate_hire\",\"firm_id\":"
                     << world.actors.ids[hf.row] << ",\"worker_id\":" << world.actors.ids[wrow]
                     << ",\"wage\":" << hf.wage << "}\n";
            break;
        }
    }
    if (any_hired) world.rebuild_employee_index();

    // Micro-founded agricultural exit (every 5 turns, zero hardcoded % gates):
    // Adults stuck in food who cannot cover living cost/debt service or are persistently
    // out-earned by profitable non-food professions leave farming for profitable sectors.
    if (turn > 0 && turn % 5 == 0) {
        const double col_turn = std::max(cpi, number(world, tile, "cost_of_living", 11.25) / 5.0);
        const double yield_per_area = std::max(1.0, number(world, tile, "crop_yield_per_area", 120.0));
        const double soil_fert = std::max(0.2, world.regions.soil_fertility[region]);
        // Find profitable local non-food alternatives (with available local inputs / terrain)
        struct AltSector { Row cid; std::string name; double margin; };
        std::vector<AltSector> alts;
        Row terrain_attr = world.attribute(tile, "terrain");
        Row terrain_dict = (terrain_attr != missing && !world.source.is_null(terrain_attr)) ? world.resolve(terrain_attr) : missing;
        auto terrain_val = [&](std::string_view gn) -> double {
            if (terrain_dict == missing) return 0.0;
            Row items = world.source.field(terrain_dict, "items");
            for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
                Row pair = world.source.child(items, k);
                Row kobj = world.resolve(world.source.child(pair, 0));
                std::string_view kn;
                if (world.source.nodes[kobj].tag == 's') kn = world.source.string(kobj);
                else if (world.source.nodes[kobj].tag == 'o') {
                    Row n = world.source.find(kobj, "name");
                    if (n != missing) kn = world.source.string(n);
                }
                if (kn == gn) return world.source.numeric(world.source.child(pair, 1));
            }
            return 0.0;
        };
        for (const char* gn : {"wood", "furniture", "cloth", "tools", "iron", "porcelain", "wool",
                               "cotton", "sugar", "rum", "tea", "tobacco", "iron_ore", "coal",
                               "nitrates", "fine_textiles", "transport"}) {
            Row cid = world.commodity_id(gn);
            if (cid == missing) continue;
            Row rec = world.region_recipe(region, cid);
            if (rec == missing) continue;
            // Skip raw-extraction goods with zero terrain suitability on this tile
            const double num_in = recipe_num(cid, "numInput", 0.0);
            if (num_in <= 0.0 && std::string_view(gn) != "transport" && terrain_val(gn) <= 0.0) continue;
            const double op = recipe_num(cid, "price", 0.0);
            const double prod = std::max(0.5, recipe_num(cid, "production", 1.0));
            double in_cost = 0.0;
            if (num_in > 0.0) {
                Row in_n = world.dictionary_find(rec, "input");
                if (in_n != missing && !world.source.is_null(in_n)) {
                    Row in_o = world.resolve(in_n);
                    Row in_nm = world.source.nodes[in_o].tag == 's' ? in_o : world.source.field(in_o, "name");
                    if (in_nm != missing && !world.source.is_null(in_nm)) {
                        Row icid = world.commodity_id(world.source.string(in_nm));
                        in_cost = recipe_num(icid, "price", 0.0) * num_in;
                    }
                }
            }
            const double margin = op * prod * 0.50 - in_cost;
            if (margin > 0.25 * cpi) alts.push_back({cid, gn, margin});
        }
        std::sort(alts.begin(), alts.end(), [](const AltSector& a, const AltSector& b) {
            return a.margin > b.margin;
        });
        double best_corp_w = 0.0;
        for (const auto& hf : hiring) if (hf.cur < hf.max_w && hf.wage > best_corp_w) best_corp_w = hf.wage;
        const double best_alt_inc = std::max(best_corp_w, alts.empty() ? 0.0 : alts[0].margin);
        if (!alts.empty() && best_alt_inc > 0.0) {
            // Map each farm operator's total area and whether they have an active growing crop
            std::unordered_map<uint64_t, double> op_area;
            std::unordered_set<uint64_t> active_crop_ops;
            for (Row f : world.farms.region_rows[region]) {
                if (world.farms.area[f] <= 0.0) continue;
                const uint64_t oid = world.farms.operator_ids[f];
                op_area[oid] += world.farms.area[f];
                if (world.farms.crop_present[f] && !world.farms.crop_closed[f])
                    active_crop_ops.insert(oid);
            }
            const size_t top_n = std::min<size_t>(alts.size(), 4);
            for (Row pos = begin; pos < end; ++pos) {
                const Row wrow = world.regions.actor_roster[pos];
                if (!world.actors.alive[wrow] || world.actors.outputs[wrow] != food_good
                        || world.has_actor_role(wrow, CorporationRole)
                        || world.has_actor_role(wrow, GovernmentRole)
                        || world.has_actor_role(wrow, TraderRole)
                        || world.has_actor_role(wrow, LordRole)
                        || world.actors.employers[wrow] != missing
                        || world.actors.company_owned[wrow]) continue;
                Row wobj = world.actors.objects[wrow];
                if (world.flag(wobj, "military_unit_id")) continue;
                const double born = world.actors.birth_round[wrow];
                const double elapsed = std::max(0.0, double(turn) - born);
                const double age = world.has_actor_role(wrow, NativeChildRole) ? elapsed
                    : born < 0 ? double(turn) - born : (world.actors.founding_age_offset[wrow] > 0
                        ? world.actors.founding_age_offset[wrow] : 22.0) + elapsed;
                if (age < 14.0) continue;
                const uint64_t aid = world.actors.ids[wrow];
                const double area = op_area.count(aid) ? op_area[aid] : 0.0;
                const double debt_due = bank != missing ? banks.loan_due(world, wobj) : 0.0;
                const double debt_prin = bank != missing ? banks.loan_principal(wobj) : 0.0;
                const double est_farm_net = (area > 0.0
                    ? (area * yield_per_area * soil_fert / 10.0) * food_price
                    : 0.50 * food_price) - debt_due;
                const bool unprofitable = est_farm_net < col_turn;
                const bool debt_trapped = debt_prin > std::max(10.0 * cpi, std::max(0.0, est_farm_net) * 12.0);
                const bool out_earned = est_farm_net < 0.65 * best_alt_inc;
                if (unprofitable || debt_trapped || out_earned) {
                    const double d = number(world, wobj, "_farm_distress_turns", 0.0) + 1.0;
                    if (d >= 2.0 && !active_crop_ops.count(aid)) {
                        const uint64_t h = (aid * 11400714819323198485ULL) ^ (turn * 2654435761ULL);
                        const auto& chosen = alts[h % top_n];
                        world.actors.outputs[wrow] = chosen.cid;
                        world.actors.actor_state_dirty[wrow] |= 1;
                        Row gobj = world.region_recipe_key(region, chosen.cid);
                        if (gobj != missing) world.set_attribute(wobj, "output", gobj);
                        world.set_attribute(wobj, "_farm_distress_turns", world.source.add_number(0.0));
                        evidence << "{\"turn\":" << turn << ",\"kind\":\"farm_profit_exit\",\"actor_id\":"
                                 << aid << ",\"new_good\":\"" << chosen.name << "\",\"est_farm_net\":"
                                 << est_farm_net << ",\"best_alt\":" << best_alt_inc << "}\n";
                    } else {
                        world.set_attribute(wobj, "_farm_distress_turns", world.source.add_number(d));
                    }
                } else if (number(world, wobj, "_farm_distress_turns", 0.0) > 0.0) {
                    world.set_attribute(wobj, "_farm_distress_turns", world.source.add_number(0.0));
                }
            }
        }
    }
}
void OccupationEntry::pay_wages_and_dividends(World& world, BankSettlement& banks, Funds& funds,
                                              Row region, uint64_t turn, RecordWriter& evidence) {
    Row tile = world.regions.objects.at(region);
    if (!world.flag(tile, "era1_2_tech_enabled")) return;
    const Row begin = world.regions.actor_offsets.at(region);
    const Row end = world.regions.actor_offsets.at(region + 1);
    const Row bank = world.regions.banks.at(region);
    const double fp = world.region_cpi(region);
    Row inst = world.field(tile, "_institutions");
    Row gov = (inst != missing && !world.source.is_null(inst)) ? world.field(inst, "gov") : missing;
    Row gov_agent = (gov != missing && !world.source.is_null(gov))
        ? world.resolve(world.field(world.resolve(gov), "agent")) : missing;
    // Compute regional union_strength once factory_system unlocks or >= 15 corporate employees exist
    size_t living_adults = 0, total_corp_emp = 0;
    for (Row pos = begin; pos < end; ++pos) {
        const Row a = world.regions.actor_roster[pos];
        if (!world.actors.alive[a]) continue;
        if (world.has_actor_role(a, CorporationRole)) {
            if (!world.actors.business_closed[a]) total_corp_emp += world.employee_count(a);
        } else if (!world.has_actor_role(a, GovernmentRole)) {
            ++living_adults;
        }
    }
    bool has_factory_system = false;
    {
        Row ul = world.attribute(tile, "unlocked_techs");
        if (ul != missing && !world.source.is_null(ul)) {
            Row uobj = world.resolve(ul);
            Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
            for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                Row r = world.resolve(world.source.child(uitems, k));
                if (world.source.nodes[r].tag == 's' && world.source.string(r) == "factory_system") {
                    has_factory_system = true;
                    break;
                }
            }
        }
    }
    const double union_strength = (has_factory_system || total_corp_emp >= 15)
        ? std::clamp(0.15 + 1.5 * (double(total_corp_emp) / std::max(1.0, double(living_adults))), 0.15, 0.85)
        : 0.0;
    const double col_turn = std::max(fp, number(world, tile, "cost_of_living", 11.25) / 5.0);
    auto set_firm_and_contract_wages = [&](Row frow, Row fobj, double new_wage) {
        new_wage = std::max(0.05, std::round(new_wage * 100.0) / 100.0);
        world.actors.wage[frow] = new_wage;
        world.actors.wage_present[frow] = 1;
        world.set_attribute(fobj, "wage", world.source.add_number(new_wage));
        const size_t ne = world.employee_count(frow);
        for (size_t i = 0; i < ne; ++i) {
            const Row wrow = world.employee_at(frow, i);
            if (!world.actors.alive[wrow] || world.actors.employers[wrow] != frow) continue;
            Row wobj = world.actors.objects[wrow];
            Row contract = world.attribute(wobj, "labor_agreement");
            if (contract != missing && !world.source.is_null(contract)) {
                contract = world.resolve(contract);
                if (world.flag(contract, "active") && number(world, contract, "firm_id", -1)
                        == double(world.source.integer(world.field(fobj, "id")))) {
                    world.set_attribute(contract, "pay_rate", world.source.add_number(new_wage));
                }
            }
        }
    };
    double region_wages = 0.0, region_divs = 0.0;
    size_t region_employed = 0;
    for (Row pos = begin; pos < end; ++pos) {
        const Row frow = world.regions.actor_roster[pos];
        if (!world.actors.alive[frow] || world.actors.business_closed[frow]
                || !world.has_actor_role(frow, CorporationRole)) continue;
        Row fobj = world.actors.objects[frow];
        const size_t n_emp = world.employee_count(frow);
        // Clear previous turn's strike flag before evaluating bargaining / strikes
        if (world.flag(fobj, "_on_strike"))
            world.set_attribute(fobj, "_on_strike", world.source.add_boolean(false));
        if (union_strength > 0.0 && n_emp > 0) {
            const uint32_t out_g = world.actors.outputs[frow];
            Row orec = out_g != missing ? world.region_recipe(region, out_g) : missing;
            double out_p = 1.0, base_p = 1.0, in_cost = 0.0;
            if (orec != missing) {
                Row pn = world.dictionary_find(orec, "price");
                if (pn != missing && !world.source.is_null(pn)) out_p = std::max(0.01, world.source.numeric(pn));
                Row prn = world.dictionary_find(orec, "production");
                if (prn != missing && !world.source.is_null(prn)) base_p = std::max(0.0, world.source.numeric(prn));
                Row nin = world.dictionary_find(orec, "numInput");
                double num_in = (nin != missing && !world.source.is_null(nin)) ? world.source.numeric(nin) : 0.0;
                if (num_in > 0.0) {
                    Row in_n = world.dictionary_find(orec, "input");
                    if (in_n != missing && !world.source.is_null(in_n)) {
                        Row in_r = world.resolve(in_n);
                        Row in_name = world.source.nodes[in_r].tag == 's' ? in_r : world.source.field(in_r, "name");
                        if (in_name != missing && !world.source.is_null(in_name)) {
                            const uint32_t ig = world.commodity_id(world.source.string(in_name));
                            Row irec = ig != missing ? world.region_recipe(region, ig) : missing;
                            Row ipn = irec != missing ? world.dictionary_find(irec, "price") : missing;
                            if (ipn != missing && !world.source.is_null(ipn))
                                in_cost = num_in * std::max(0.01, world.source.numeric(ipn));
                        }
                    }
                }
            }
            const double mach = std::max(0.0, number(world, fobj, "machinery_level", 1.0) - number(world, fobj, "broken_machinery", 0.0));
            const double mach_mult = mach < 1.0 ? 0.5 : (1.0 + 0.4 * std::min(3.0, mach - 1.0));
            const double mrpl = std::max(0.0, base_p * mach_mult * out_p - in_cost);
            const double alpha = 0.25 + 0.45 * union_strength;
            const double target_w = std::max(col_turn, (1.0 - alpha) * col_turn + alpha * mrpl);
            const double bargained_w = std::clamp(target_w, col_turn, std::max(col_turn, mrpl * 0.85));
            const double cur_w = world.actor_wage(frow, col_turn);
            if (turn % 10 == 0 && bargained_w > cur_w * 1.02) {
                const double step_w = std::min(cur_w * 1.25, cur_w + (bargained_w - cur_w) * (0.30 + 0.40 * union_strength));
                set_firm_and_contract_wages(frow, fobj, step_w);
                evidence << "{\"turn\":" << turn << ",\"kind\":\"labor_bargaining\",\"firm_id\":"
                         << world.actors.ids[frow] << ",\"old_wage\":" << cur_w
                         << ",\"new_wage\":" << world.actors.wage[frow]
                         << ",\"union_strength\":" << union_strength << "}\n";
            }
            const double cur_payroll = contractual_payroll(world, frow);
            const double firm_res = std::max(fp * 20.0, cur_payroll * 2.0);
            if (world.actors.cash[frow] > firm_res && world.actor_wage(frow, col_turn) < 0.75 * bargained_w) {
                const double lag = number(world, fobj, "_wage_lag_turns", 0.0) + 1.0;
                world.set_attribute(fobj, "_wage_lag_turns", world.source.add_number(lag));
                if (lag >= 3.0) {
                    const uint64_t h = (world.actors.ids[frow] * 11400714819323198485ULL) ^ (turn * 2654435761ULL);
                    const double roll = double(h % 10000ULL) / 10000.0;
                    if (roll < union_strength * 0.20) {
                        world.set_attribute(fobj, "_on_strike", world.source.add_boolean(true));
                        world.set_attribute(fobj, "_wage_lag_turns", world.source.add_number(0.0));
                        const double settled_w = std::min(bargained_w, world.actor_wage(frow, col_turn) * 1.15);
                        set_firm_and_contract_wages(frow, fobj, settled_w);
                        evidence << "{\"turn\":" << turn << ",\"kind\":\"labor_strike\",\"firm_id\":"
                                 << world.actors.ids[frow] << ",\"settled_wage\":" << world.actors.wage[frow]
                                 << ",\"union_strength\":" << union_strength << "}\n";
                    }
                }
            } else if (number(world, fobj, "_wage_lag_turns", 0.0) > 0.0) {
                world.set_attribute(fobj, "_wage_lag_turns", world.source.add_number(0.0));
            }
        }
        double total_paid = 0.0;
        // Cap corporate payroll borrowing at 2x estimated per-turn revenue (prevents credit-wage spiral)
        double firm_debt_cap = std::max(25.0 * fp, 2.0 * contractual_payroll(world, frow));
        {
            const uint32_t out_g = world.actors.outputs[frow];
            Row orec = out_g != missing ? world.region_recipe(region, out_g) : missing;
            if (orec != missing) {
                Row pn = world.dictionary_find(orec, "price");
                Row prn = world.dictionary_find(orec, "production");
                const double op = (pn != missing && !world.source.is_null(pn)) ? std::max(0.01, world.source.numeric(pn)) : 1.0;
                const double bp = (prn != missing && !world.source.is_null(prn)) ? std::max(0.0, world.source.numeric(prn)) : 1.0;
                const double mach = std::max(0.0, number(world, fobj, "machinery_level", 1.0) - number(world, fobj, "broken_machinery", 0.0));
                const double mm = mach < 1.0 ? 0.5 : (1.0 + 0.4 * std::min(3.0, mach - 1.0));
                const double est_rev = bp * mm * op * double(std::max<size_t>(1, n_emp));
                firm_debt_cap = std::max(25.0 * fp, 2.0 * est_rev);
            }
        }
        for (size_t i = 0; i < n_emp; ++i) {
            const Row wrow = world.employee_at(frow, i);
            if (!world.actors.alive[wrow] || world.actors.employers[wrow] != frow) continue;
            Row wobj = world.actors.objects[wrow];
            const double due = contracted_pay(world, fobj, wobj);
            if (due <= 0.0) continue;
            if (world.actors.cash[frow] < due && bank != missing && !banks.is_frozen(bank)) {
                const double dep = std::min(banks.accessible_deposits(bank, fobj), due - world.actors.cash[frow]);
                if (dep > 0.0) banks.withdraw(world, bank, fobj, dep, {region, turn, "payroll_payment"});
            }
            if (world.actors.cash[frow] + 1e-9 < due && bank != missing && !banks.is_frozen(bank)
                    && banks.lending_capacity(bank) > 0.0) {
                const double cur_debt = banks.loan_principal(fobj);
                const double debt_room = std::max(0.0, firm_debt_cap - cur_debt);
                const double need = due - std::max(0.0, world.actors.cash[frow]);
                const double allowed = std::min({need, debt_room, banks.lending_capacity(bank)});
                if (allowed > 0.0) banks.issue_loan(world, bank, fobj, allowed, allowed, turn, region);
            }
            const double paid = std::min(std::max(0.0, world.actors.cash[frow]), due);
            if (paid > 0.0) {
                double wage_tax = 0.0;
                if (gov_agent != missing && paid > 10.0 * fp) {
                    wage_tax = std::round((paid - 10.0 * fp) * 0.10 * 100.0) / 100.0;
                    wage_tax = std::min(wage_tax, paid);
                }
                funds.change(funds.bind(fobj), -paid);
                funds.change(funds.bind(wobj), paid - wage_tax);
                if (wage_tax > 0.0) funds.change(funds.bind(gov_agent), wage_tax);
                total_paid += paid;
                ++region_employed;
            }
        }
        region_wages += total_paid;
        // Distribute excess profits to living owner, retaining a war-chest (5% token dividend)
        // whenever acquirable competitors exist in the same sector until cash reaches war_chest.
        const double payroll = contractual_payroll(world, frow);
        const double reserve = std::max(fp * 20.0, payroll * 2.0);
        size_t sector_rivals = 0;
        const Row f_out = world.actors.outputs[frow];
        for (Row p2 = begin; p2 < end; ++p2) {
            const Row other = world.regions.actor_roster[p2];
            if (other != frow && world.actors.alive[other] && !world.actors.business_closed[other]
                    && world.has_actor_role(other, CorporationRole) && world.actors.outputs[other] == f_out
                    && world.employee_count(other) > 0) {
                ++sector_rivals;
            }
        }
        const double firm_dep = (bank != missing) ? banks.deposit_balance(bank, fobj) : 0.0;
        const double war_chest = std::max(reserve, fp * 120.0);
        const double div_rate = (sector_rivals > 0 && (world.actors.cash[frow] + firm_dep) < war_chest) ? 0.05 : 0.30;
        if (world.actors.cash[frow] > reserve) {
            Row owner_node = world.attribute(fobj, "owner");
            if (owner_node != missing && !world.source.is_null(owner_node)) {
                const Row orow = world.actor_row(world.resolve(owner_node));
                if (orow != missing && world.actors.alive[orow] && world.actors.regions[orow] == region) {
                    const double div = std::round((world.actors.cash[frow] - reserve) * div_rate * 100.0) / 100.0;
                    if (div >= 1.0) {
                        double div_tax = 0.0;
                        if (gov_agent != missing && div > 5.0 * fp) {
                            const double b1 = std::min(div, 50.0 * fp) - 5.0 * fp;
                            const double b2 = std::max(0.0, div - 50.0 * fp);
                            div_tax = std::round((b1 * 0.20 + b2 * 0.35) * 100.0) / 100.0;
                            div_tax = std::min(div_tax, div);
                        }
                        funds.change(funds.bind(fobj), -div);
                        funds.change(funds.bind(world.actors.objects[orow]), div - div_tax);
                        if (div_tax > 0.0) funds.change(funds.bind(gov_agent), div_tax);
                        region_divs += div;
                        evidence << "{\"turn\":" << turn << ",\"kind\":\"corporate_dividend\",\"firm_id\":"
                                 << world.actors.ids[frow] << ",\"owner_id\":" << world.actors.ids[orow]
                                 << ",\"amount\":" << div << ",\"tax\":" << div_tax << "}\n";
                    }
                }
            }
        }
    }
    if (region_wages > 0.0 || region_divs > 0.0) {
        evidence << "{\"turn\":" << turn << ",\"kind\":\"factor_income_sample\",\"region\":" << region
                 << ",\"wages\":" << region_wages << ",\"dividends\":" << region_divs
                 << ",\"employed\":" << region_employed
                 << ",\"avg_wage\":" << (region_employed > 0 ? region_wages / double(region_employed) : 0.0) << "}\n";
    }
}
void OccupationEntry::step_corporate_ma_and_antitrust(World& world, BankSettlement& banks, Funds& funds,
                                                      ActorOrder& order, Reproduction& reproduction,
                                                      Row region, uint64_t turn, RecordWriter& evidence) {
    Row tile = world.regions.objects.at(region);
    if (!world.flag(tile, "era1_2_tech_enabled") || turn == 0 || turn % 10 != 0) return;
    const Row begin = world.regions.actor_offsets.at(region);
    const Row end = world.regions.actor_offsets.at(region + 1);
    const Row bank = world.regions.banks.at(region);
    const double cpi = world.region_cpi(region);
    Row inst = world.field(tile, "_institutions");
    Row gov = (inst != missing && !world.source.is_null(inst)) ? world.field(inst, "gov") : missing;
    Row gov_agent = (gov != missing && !world.source.is_null(gov))
        ? world.resolve(world.field(world.resolve(gov), "agent")) : missing;

    auto rec_p = [&](Row cid, double fb) -> double {
        if (cid == missing) return fb;
        Row rec = world.region_recipe(region, cid);
        Row pn = rec != missing ? world.dictionary_find(rec, "price") : missing;
        return (pn != missing && !world.source.is_null(pn)) ? std::max(0.01, world.source.numeric(pn)) : fb;
    };
    const double wood_p = rec_p(world.commodity_id("wood"), 1.0);
    const double tools_p = rec_p(world.commodity_id("tools"), 14.0);
    const double equip_unit_val = std::max(10.0 * cpi, 6.0 * wood_p + 2.0 * tools_p);

    // 0. Dissolve idle 0-employee "zombie shell" corporations & group active firms + solo producers by sector
    std::unordered_map<Row, std::vector<Row>> by_sector;
    std::unordered_map<Row, size_t> solo_by_sector;
    for (Row pos = begin; pos < end; ++pos) {
        const Row arow = world.regions.actor_roster[pos];
        if (!world.actors.alive[arow]) continue;
        if (world.has_actor_role(arow, CorporationRole)) {
            if (world.actors.business_closed[arow]) continue;
            Row aobj = world.actors.objects[arow];
            const size_t ne = world.employee_count(arow);
            if (ne == 0) {
                const double age = double(turn) - world.actors.birth_round[arow];
                if (age >= 10.0) {
                    const double idle = number(world, aobj, "_zero_emp_checks", 0.0) + 1.0;
                    world.set_attribute(aobj, "_zero_emp_checks", world.source.add_number(idle));
                    if (idle >= 2.0) {
                        if (bank != missing && !banks.is_frozen(bank)) {
                            banks.repay_loans(world, bank, aobj, nullptr, region, turn);
                        }
                        Row recip = missing;
                        Row own = world.attribute(aobj, "owner");
                        if (own != missing && !world.source.is_null(own)) {
                            const Row orow = world.actor_row(world.resolve(own));
                            if (orow != missing && world.actors.alive[orow]) recip = world.actors.objects[orow];
                        }
                        if (recip == missing) recip = gov_agent;
                        if (recip != missing) {
                            const double rem_c = std::max(0.0, world.actors.cash[arow]);
                            if (rem_c > 0.0) {
                                funds.change(funds.bind(aobj), -rem_c);
                                funds.change(funds.bind(recip), rem_c);
                            }
                            if (bank != missing) {
                                const double rem_d = banks.deposit_balance(bank, aobj);
                                if (rem_d > 0.0) {
                                    banks.transfer_deposit(world, bank, aobj, recip, rem_d,
                                                           {region, turn, "corporate_dissolution"});
                                }
                            }
                        }
                        world.actors.business_closed[arow] = 1;
                        world.actors.actor_state_dirty[arow] |= 1;
                        world.set_attribute(aobj, "business_closed", world.source.add_boolean(true));
                        world.set_attribute(aobj, "max_employees", world.source.add_number(0.0));
                        evidence << "{\"turn\":" << turn << ",\"kind\":\"corporate_dissolution\",\"firm_id\":"
                                 << world.actors.ids[arow] << "}\n";
                    }
                }
                continue;
            }
            if (number(world, aobj, "_zero_emp_checks", 0.0) > 0.0) {
                world.set_attribute(aobj, "_zero_emp_checks", world.source.add_number(0.0));
            }
            const Row out_g = world.actors.outputs[arow];
            if (out_g != missing) by_sector[out_g].push_back(arow);
        } else if (!world.has_actor_role(arow, GovernmentRole)
                && !world.has_actor_role(arow, TraderRole)
                && !world.has_actor_role(arow, LordRole)
                && world.actors.employers[arow] == missing) {
            const Row out_g = world.actors.outputs[arow];
            if (out_g != missing) ++solo_by_sector[out_g];
        }
    }
    bool employees_changed = false;
    const double bank_loan_rate = (bank != missing) ? banks.loan_rate(bank) : 0.05;
    const double pe_mult = std::clamp(8.0 - 40.0 * bank_loan_rate, 3.0, 8.0);

    for (auto& [sec_g, firms] : by_sector) {
        if (firms.empty()) continue;
        const double out_p = rec_p(sec_g, 1.0);
        double sec_base_prod = 1.0, sec_in_cost = 0.0;
        if (Row orec = world.region_recipe(region, sec_g); orec != missing) {
            Row prn = world.dictionary_find(orec, "production");
            if (prn != missing && !world.source.is_null(prn)) sec_base_prod = std::max(0.1, world.source.numeric(prn));
            Row nin = world.dictionary_find(orec, "numInput");
            const double num_in = (nin != missing && !world.source.is_null(nin)) ? world.source.numeric(nin) : 0.0;
            if (num_in > 0.0) {
                Row in_n = world.dictionary_find(orec, "input");
                if (in_n != missing && !world.source.is_null(in_n)) {
                    Row in_r = world.resolve(in_n);
                    Row in_name = world.source.nodes[in_r].tag == 's' ? in_r : world.source.field(in_r, "name");
                    if (in_name != missing && !world.source.is_null(in_name)) {
                        sec_in_cost = num_in * rec_p(world.commodity_id(world.source.string(in_name)), 0.0);
                    }
                }
            }
        }
        auto firm_liq = [&](Row f) -> double {
            const double c = std::max(0.0, world.actors.cash[f]);
            const double d = (bank != missing) ? banks.deposit_balance(bank, world.actors.objects[f]) : 0.0;
            return c + d;
        };

        // 1. Horizontal Buyouts (3-Component Valuation: NAV + EarningsValue + Synergy) when >= 2 active firms exist
        if (firms.size() >= 2) {
            std::sort(firms.begin(), firms.end(), [&](Row a, Row b) {
                const double sa = firm_liq(a) + double(world.employee_count(a)) * 20.0 * cpi;
                const double sb = firm_liq(b) + double(world.employee_count(b)) * 20.0 * cpi;
                return sa != sb ? sa > sb : world.actors.ids[a] < world.actors.ids[b];
            });
            const Row buyer = firms.front();
            const Row target = firms.back();
            Row bobj = world.actors.objects[buyer];
            Row tobj = world.actors.objects[target];
            const size_t t_emp = world.employee_count(target);
            const size_t b_emp = world.employee_count(buyer);
            const double t_payroll = contractual_payroll(world, target);
            const double t_cash = std::max(0.0, world.actors.cash[target]);
            const double t_dep = (bank != missing) ? banks.deposit_balance(bank, tobj) : 0.0;
            const double t_debt = (bank != missing) ? banks.loan_principal(tobj) : 0.0;
            const double t_liq = t_cash + t_dep;
            const double b_cash = std::max(0.0, world.actors.cash[buyer]);
            const double b_dep = (bank != missing) ? banks.deposit_balance(bank, bobj) : 0.0;
            const double b_liq = b_cash + b_dep;
            const double t_mach = std::max(1.0, number(world, tobj, "machinery_level", 1.0));
            const double t_mm = t_mach < 1.0 ? 0.5 : (1.0 + 0.4 * std::min(3.0, t_mach - 1.0));
            const double t_est_profit = std::max(0.0, sec_base_prod * t_mm * out_p * double(t_emp) - t_payroll - sec_in_cost * double(t_emp));
            const bool target_distressed = (t_liq < std::max(5.0 * cpi, t_payroll * 1.5)) || (t_est_profit <= 0.0);
            const bool friendly_eligible = (!target_distressed)
                && (b_liq + double(b_emp) * 20.0 * cpi >= 2.0 * (t_liq + double(t_emp) * 20.0 * cpi))
                && (b_liq > std::max(40.0 * cpi, contractual_payroll(world, buyer) * 3.0));
            if (buyer != target && t_emp > 0 && (target_distressed || friendly_eligible)) {
                const Row tib = world.actors.inventory_offsets[target];
                const Row tie = world.actors.inventory_offsets[target + 1];
                const double t_inv = (sec_g < tie - tib) ? std::max(0.0, world.actors.inventory[tib + sec_g]) : 0.0;
                const double nav = std::max(0.0, t_cash + t_dep - t_debt)
                    + t_mach * equip_unit_val * 0.55 + t_inv * out_p * 0.60;
                const double earn_val = target_distressed ? 0.0 : (t_est_profit * pe_mult);
                double sec_tot = double(solo_by_sector[sec_g]);
                for (Row f : firms) sec_tot += double(1 + world.employee_count(f));
                const double comb_share = double(2 + b_emp + t_emp) / std::max(1.0, sec_tot);
                const double synergy = (comb_share >= 0.35) ? 0.20 : 0.0;
                const double raw_offer = target_distressed
                    ? std::max(std::max(5.0 * cpi, t_liq * 0.50), nav * 0.70)
                    : (nav + earn_val) * (1.25 + synergy);
                const double offer_price = std::round(raw_offer * 100.0) / 100.0;
                const double b_reserve = std::max(15.0 * cpi, contractual_payroll(world, buyer) * 2.0);
                double b_avail = std::max(0.0, b_cash - b_reserve);
                if (b_avail < offer_price && bank != missing && !banks.is_frozen(bank)) {
                    b_avail += banks.accessible_deposits(bank, bobj);
                }
                const double max_loan = std::max(25.0 * cpi, offer_price * 0.60);
                const double b_loan_room = (bank != missing && !banks.is_frozen(bank))
                    ? std::min(banks.lending_capacity(bank), std::max(0.0, max_loan - banks.loan_principal(bobj))) : 0.0;
                if (offer_price >= 5.0 * cpi && b_avail + b_loan_room >= offer_price) {
                    Row recipient = missing;
                    Row town = world.attribute(tobj, "owner");
                    if (town != missing && !world.source.is_null(town)) {
                        const Row orow = world.actor_row(world.resolve(town));
                        if (orow != missing && world.actors.alive[orow]) recipient = world.actors.objects[orow];
                    }
                    if (recipient == missing) recipient = gov_agent;
                    if (recipient != missing) {
                        double need = std::max(0.0, offer_price - std::max(0.0, world.actors.cash[buyer] - b_reserve));
                        if (need > 0.0 && bank != missing && !banks.is_frozen(bank)) {
                            const double dep = std::min(banks.accessible_deposits(bank, bobj), need);
                            if (dep > 0.0) { banks.withdraw(world, bank, bobj, dep, {region, turn, "corporate_buyout"}); need -= dep; }
                        }
                        if (need > 1e-6 && bank != missing && !banks.is_frozen(bank) && b_loan_room > 0.0) {
                            const double loan_amt = std::min(need, b_loan_room);
                            if (loan_amt > 0.0) banks.issue_loan(world, bank, bobj, loan_amt, loan_amt, turn, region);
                        }
                        const double paid = std::min(offer_price, std::max(0.0, world.actors.cash[buyer]));
                        if (paid + 1e-6 >= offer_price * 0.90) {
                            funds.change(funds.bind(bobj), -paid);
                            funds.change(funds.bind(recipient), paid);
                            // Absorb target's hand cash, bank deposits & output inventory (100% conserved)
                            const double rem_tcash = std::max(0.0, world.actors.cash[target]);
                            if (rem_tcash > 0.0) {
                                funds.change(funds.bind(tobj), -rem_tcash);
                                funds.change(funds.bind(bobj), rem_tcash);
                            }
                            if (bank != missing && t_dep > 0.0) {
                                banks.transfer_deposit(world, bank, tobj, bobj, t_dep,
                                                       {region, turn, "corporate_buyout_assets"});
                            }
                            const Row bib = world.actors.inventory_offsets[buyer];
                            const Row bie = world.actors.inventory_offsets[buyer + 1];
                            if (t_inv > 0.0 && sec_g < bie - bib) {
                                world.actors.inventory[tib + sec_g] = 0.0;
                                world.actors.inventory[bib + sec_g] += t_inv;
                                world.set_actor_inventory_graph_number(target, uint32_t(sec_g), 0.0);
                                world.set_actor_inventory_graph_number(buyer, uint32_t(sec_g), world.actors.inventory[bib + sec_g]);
                            }
                            const double b_mach = std::max(1.0, number(world, bobj, "machinery_level", 1.0));
                            const double new_mach = std::min(4.5, std::max(b_mach, t_mach) + 0.25);
                            world.set_attribute(bobj, "machinery_level", world.source.add_number(new_mach));
                            const double b_maxe = number(world, bobj, "max_employees", 10.0);
                            const double t_maxe = number(world, tobj, "max_employees", 10.0);
                            const double new_maxe = std::min(80.0, b_maxe + std::min(15.0, std::floor(t_maxe * 0.5)));
                            world.set_attribute(bobj, "max_employees", world.source.add_number(new_maxe));
                            size_t b_cur = world.employee_count(buyer);
                            std::vector<Row> target_workers;
                            target_workers.reserve(t_emp);
                            for (size_t i = 0; i < t_emp; ++i) {
                                const Row wrow = world.employee_at(target, i);
                                if (world.actors.alive[wrow] && world.actors.employers[wrow] == target)
                                    target_workers.push_back(wrow);
                            }
                            for (Row wrow : target_workers) {
                                Row wobj = world.actors.objects[wrow];
                                if (double(b_cur) < new_maxe) {
                                    world.set_attribute(wobj, "employer", world.reference(bobj));
                                    world.actors.employers[wrow] = buyer;
                                    world.actors.actor_state_dirty[wrow] |= 1;
                                    agreement(world, wobj, bobj, turn, world.actors.shift_hours[buyer]);
                                    ++b_cur;
                                } else {
                                    world.set_attribute(wobj, "employer", world.source.add_null());
                                    world.actors.employers[wrow] = missing;
                                    world.actors.actor_state_dirty[wrow] |= 1;
                                }
                                employees_changed = true;
                            }
                            world.actors.business_closed[target] = 1;
                            world.actors.actor_state_dirty[target] |= 1;
                            world.set_attribute(tobj, "business_closed", world.source.add_boolean(true));
                            world.set_attribute(tobj, "max_employees", world.source.add_number(0.0));
                            firms.pop_back();
                            if (employees_changed) {
                                world.actors.employee_index_dirty = true;
                                world.rebuild_employee_index();
                                employees_changed = false;
                            }
                            evidence << "{\"turn\":" << turn << ",\"kind\":\"corporate_buyout\",\"buyer_id\":"
                                     << world.actors.ids[buyer] << ",\"target_id\":" << world.actors.ids[target]
                                     << ",\"price\":" << paid << ",\"distressed\":" << (target_distressed ? "true" : "false") << "}\n";
                        }
                    }
                }
            }
        }

        // 2. Compute True Sector HHI (including solo independent producers), Deposit-Aware Excess-Profits Tax & Antitrust Spin-Off
        const size_t solo_n = solo_by_sector[sec_g];
        double total_cap = double(solo_n);
        for (Row f : firms) total_cap += double(1 + world.employee_count(f));
        if (total_cap <= 0.0 || gov_agent == missing) continue;
        double hhi = double(solo_n) * (100.0 / total_cap) * (100.0 / total_cap);
        Row dom_firm = missing;
        double dom_share = 0.0;
        for (Row f : firms) {
            const double sh = double(1 + world.employee_count(f)) / total_cap;
            hhi += (sh * 100.0) * (sh * 100.0);
            if (sh > dom_share) { dom_share = sh; dom_firm = f; }
        }
        if (dom_firm != missing && dom_share >= 0.50) {
            Row dobj = world.actors.objects[dom_firm];
            const double d_payroll = contractual_payroll(world, dom_firm);
            const double excess_thresh = std::max(40.0 * cpi, 4.0 * d_payroll);
            const double d_cash_now = std::max(0.0, world.actors.cash[dom_firm]);
            const double d_dep_now = (bank != missing) ? banks.deposit_balance(bank, dobj) : 0.0;
            const double d_tot_liq = d_cash_now + d_dep_now;
            if (d_tot_liq > excess_thresh) {
                const double surtax = std::round((d_tot_liq - excess_thresh) * 0.15 * 100.0) / 100.0;
                if (surtax >= 1.0) {
                    const double from_cash = std::min(d_cash_now, surtax);
                    const double from_dep = surtax - from_cash;
                    if (from_cash > 0.0) {
                        funds.change(funds.bind(dobj), -from_cash);
                        funds.change(funds.bind(gov_agent), from_cash);
                    }
                    if (from_dep > 0.0 && bank != missing) {
                        banks.transfer_deposit(world, bank, dobj, gov_agent, from_dep,
                                               {region, turn, "excess_profits_tax"});
                    }
                    evidence << "{\"turn\":" << turn << ",\"kind\":\"excess_profits_tax\",\"firm_id\":"
                             << world.actors.ids[dom_firm] << ",\"hhi\":" << std::round(hhi)
                             << ",\"amount\":" << surtax << "}\n";
                }
            }
            const double last_breakup = number(world, tile, "_last_antitrust_turn", -100.0);
            const size_t d_emp = world.employee_count(dom_firm);
            if (hhi > 3500.0 && dom_share >= 0.60 && d_emp >= 20 && double(turn) - last_breakup >= 40.0) {
                world.set_attribute(tile, "_last_antitrust_turn", world.source.add_number(double(turn)));
                const size_t release_n = d_emp / 2;
                std::vector<Row> dom_workers;
                dom_workers.reserve(d_emp);
                for (size_t i = 0; i < d_emp; ++i) {
                    const Row wrow = world.employee_at(dom_firm, i);
                    if (world.actors.alive[wrow] && world.actors.employers[wrow] == dom_firm)
                        dom_workers.push_back(wrow);
                }
                // Standard-Oil-style Antitrust Spin-Off: spawn a brand-new rival corporation
                // seeded with 50% of hand cash, 50% of bank deposits, 50% of output inventory,
                // matching machinery_level, and 50% of the workforce.
                uint64_t spin_id = 0;
                Row spin_ref = missing;
                Row spin_obj = missing;
                Row spin_owner = missing;
                if (!dom_workers.empty()) {
                    spin_owner = dom_workers.front();
                    spin_ref = reproduction.clone_agent_template(spin_id);
                    spin_obj = world.resolve(spin_ref);
                    const double orig_cash = std::max(0.0, world.actors.cash[dom_firm]);
                    double withdrawn_dep = 0.0;
                    if (bank != missing && !banks.is_frozen(bank)) {
                        const double target_dep = std::round(banks.accessible_deposits(bank, dobj) * 0.50 * 100.0) / 100.0;
                        if (target_dep > 0.0) {
                            withdrawn_dep = banks.withdraw(world, bank, dobj, target_dep,
                                                           {region, turn, "antitrust_spinoff"});
                        }
                    }
                    const double spin_cash = std::round((orig_cash * 0.50 + withdrawn_dep) * 100.0) / 100.0;
                    const double dom_mach = std::max(1.0, number(world, dobj, "machinery_level", 1.0));
                    const double cur_maxe = number(world, dobj, "max_employees", 10.0);
                    const double spin_cap = std::max(10.0, std::floor(cur_maxe * 0.55));
                    Row hc = world.attribute(tile, "home_currency");
                    std::string currency_str = (hc != missing && !world.source.is_null(hc))
                        ? std::string(world.source.string(hc)) : std::string("USD");
                    world.set_attribute(spin_obj, "id", world.source.add_integer(int64_t(spin_id)));
                    world.set_attribute(spin_obj, "birth_round", world.source.add_integer(int64_t(turn)));
                    world.set_attribute(spin_obj, "is_corporation", world.source.add_boolean(true));
                    world.set_attribute(spin_obj, "alive", world.source.add_boolean(true));
                    world.set_attribute(spin_obj, "business_closed", world.source.add_boolean(false));
                    world.set_attribute(spin_obj, "is_native_child", world.source.add_boolean(false));
                    world.set_attribute(spin_obj, "is_trader", world.source.add_boolean(false));
                    world.set_attribute(spin_obj, "is_government", world.source.add_boolean(false));
                    world.set_attribute(spin_obj, "is_lord", world.source.add_boolean(false));
                    world.set_attribute(spin_obj, "owner", world.reference(world.actors.objects[spin_owner]));
                    world.set_attribute(spin_obj, "employer", world.source.add_null());
                    world.set_attribute(spin_obj, "company_owned", world.source.add_null());
                    world.set_attribute(spin_obj, "parent", world.source.add_null());
                    world.set_attribute(spin_obj, "employees", world.new_list({}));
                    world.set_attribute(spin_obj, "output", world.field(dobj, "output"));
                    world.set_attribute(spin_obj, "wage", world.source.add_number(world.actor_wage(dom_firm, cpi * 1.5)));
                    world.set_attribute(spin_obj, "max_employees", world.source.add_integer(int64_t(spin_cap)));
                    world.set_attribute(spin_obj, "shift_hours", world.source.add_number(world.actors.shift_hours[dom_firm]));
                    world.set_attribute(spin_obj, "machinery_level", world.source.add_number(dom_mach));
                    world.set_attribute(spin_obj, "broken_machinery", world.source.add_number(0.0));
                    world.set_attribute(spin_obj, "region", world.source.add_text(world.regions.names[region]));
                    world.set_attribute(spin_obj, "home_currency", world.source.add_text(currency_str));
                    world.set_attribute(spin_obj, "_bank_ref", bank == missing ? world.source.add_null()
                        : world.reference(world.bank_objects[bank]));
                    // 100% cash- & deposit-conserving split: dom_firm -> spin_off
                    const double actual_xfer = std::min(spin_cash, std::max(0.0, world.actors.cash[dom_firm]));
                    if (actual_xfer > 0.0) funds.change(funds.bind(dobj), -actual_xfer);
                    world.set_attribute(spin_obj, "cash", world.source.add_number(actual_xfer));
                    // 100% inventory-conserving split of output good
                    Row spin_inv = world.source.field(world.resolve(world.attribute(spin_obj, "inventory")), "items");
                    const uint32_t gcount = world.source.nodes[spin_inv].count;
                    const Row dib = world.actors.inventory_offsets[dom_firm];
                    const Row die = world.actors.inventory_offsets[dom_firm + 1];
                    for (uint32_t cid = 0; cid < gcount; ++cid) {
                        double qty = 0.0;
                        if (cid == sec_g && cid < die - dib) {
                            qty = std::floor(std::max(0.0, world.actors.inventory[dib + cid]) * 0.50);
                            if (qty > 0.0) {
                                world.actors.inventory[dib + cid] -= qty;
                                world.set_actor_inventory_graph_number(dom_firm, cid, world.actors.inventory[dib + cid]);
                            }
                        }
                        world.source.edges[world.source.nodes[spin_inv].start + cid] = world.source.add_number(qty);
                    }
                    world.set_attribute(world.actors.objects[spin_owner], "company_owned", spin_ref);
                    world.actors.company_owned[spin_owner] = 1;
                    order.record_appended(world, region, spin_ref);
                }
                size_t released = 0;
                for (Row wrow : dom_workers) {
                    if (released >= release_n) break;
                    Row wobj = world.actors.objects[wrow];
                    if (spin_obj != missing && wrow != spin_owner) {
                        world.set_attribute(wobj, "employer", world.source.add_null());
                        world.set_attribute(wobj, "_pending_employer", spin_ref);
                        agreement(world, wobj, spin_obj, turn, world.actors.shift_hours[dom_firm]);
                    } else {
                        world.set_attribute(wobj, "employer", world.source.add_null());
                        world.actors.employers[wrow] = missing;
                    }
                    world.actors.actor_state_dirty[wrow] |= 1;
                    ++released;
                    employees_changed = true;
                }
                if (employees_changed) {
                    world.actors.employee_index_dirty = true;
                    world.rebuild_employee_index();
                    employees_changed = false;
                }
                const double cur_maxe = number(world, dobj, "max_employees", 10.0);
                world.set_attribute(dobj, "max_employees", world.source.add_number(std::max(10.0, std::floor(cur_maxe * 0.55))));
                const double fine_thresh = std::max(20.0 * cpi, 2.0 * d_payroll);
                const double rem_c = std::max(0.0, world.actors.cash[dom_firm]);
                const double rem_d = (bank != missing) ? banks.deposit_balance(bank, dobj) : 0.0;
                const double rem_liq = rem_c + rem_d;
                double fine = 0.0;
                if (rem_liq > fine_thresh) {
                    fine = std::round((rem_liq - fine_thresh) * 0.10 * 100.0) / 100.0;
                    if (fine >= 1.0) {
                        const double f_cash = std::min(rem_c, fine);
                        const double f_dep = fine - f_cash;
                        if (f_cash > 0.0) {
                            funds.change(funds.bind(dobj), -f_cash);
                            funds.change(funds.bind(gov_agent), f_cash);
                        }
                        if (f_dep > 0.0 && bank != missing) {
                            banks.transfer_deposit(world, bank, dobj, gov_agent, f_dep,
                                                   {region, turn, "antitrust_fine"});
                        }
                    } else {
                        fine = 0.0;
                    }
                }
                evidence << "{\"turn\":" << turn << ",\"kind\":\"antitrust_breakup\",\"firm_id\":"
                         << world.actors.ids[dom_firm] << ",\"spinoff_id\":" << spin_id
                         << ",\"hhi\":" << std::round(hhi)
                         << ",\"share_pct\":" << std::round(dom_share * 100.0)
                         << ",\"transferred_workers\":" << released << ",\"fine\":" << fine << "}\n";
            }
        }
    }
    if (employees_changed) {
        world.actors.employee_index_dirty = true;
        world.rebuild_employee_index();
    }
}
void OccupationEntry::enter(World& world, Row actor, uint64_t turn, RecordWriter& evidence) {
    while (eligible.size() <= actor) append_actor(world, eligible.size());
    const double born = world.actors.birth_round[actor];
    const double elapsed = std::max(0.0, double(turn) - born);
    double age = world.has_actor_role(actor, NativeChildRole) ? elapsed
        : born < 0 ? double(turn) - born : (world.actors.founding_age_offset[actor] > 0
            ? world.actors.founding_age_offset[actor] : 22) + elapsed;
    if (age < 14) return;
    // Coming-of-age parental endowment: when a native child first reaches adulthood (age 14),
    // a living parent in the same region shares 15% of excess cash + starter household inventory.
    const Row region = world.actors.regions[actor];
    const Row food_good = world.commodity_id("food");
    Row actor_obj = world.actors.objects[actor];
    if (world.actors.alive[actor] && world.has_actor_role(actor, NativeChildRole)
            && !world.flag(actor_obj, "_adulthood_endowed")
            && world.flag(world.regions.objects[region], "era1_2_tech_enabled")) {
        world.set_attribute(actor_obj, "_adulthood_endowed", world.source.add_boolean(true));
        Row parent = world.actors.parent_slots[actor];
        if (parent != missing && world.actors.alive[parent] && world.actors.regions[parent] == region
                && !world.has_actor_role(parent, CorporationRole) && !world.has_actor_role(parent, GovernmentRole)) {
            const double cpi = world.region_cpi(region);
            const double p_excess = std::max(0.0, world.actors.cash[parent] - 10.0 * cpi);
            const double gift = std::round(p_excess * 0.15 * 100.0) / 100.0;
            if (gift >= 0.5) {
                world.change_actor_cash(parent, -gift);
                world.change_actor_cash(actor, gift);
            }
            const Row pbeg = world.actors.inventory_offsets[parent];
            const Row pend = world.actors.inventory_offsets[parent + 1];
            const Row cbeg = world.actors.inventory_offsets[actor];
            const Row cend = world.actors.inventory_offsets[actor + 1];
            for (const char* gn : {"wood", "cloth", "furniture", "tools", "food"}) {
                const Row gid = world.commodity_id(gn);
                if (gid == missing || gid >= pend - pbeg || gid >= cend - cbeg) continue;
                const double pstock = world.actors.inventory[pbeg + gid];
                double share = 0.0;
                if (gid == food_good) {
                    if (pstock > 8.0) share = std::min(4.0, std::floor((pstock - 6.0) * 0.25));
                } else if (pstock >= 2.0) {
                    share = 1.0;
                }
                if (share >= 1.0) {
                    world.actors.inventory[pbeg + gid] -= share;
                    world.actors.inventory[cbeg + gid] += share;
                    world.set_actor_inventory_graph_number(parent, uint32_t(gid), world.actors.inventory[pbeg + gid]);
                    world.set_actor_inventory_graph_number(actor, uint32_t(gid), world.actors.inventory[cbeg + gid]);
                }
            }
        }
    }
    if (world.actors.alive[actor]
            && !world.has_actor_role(actor, CorporationRole)
            && !world.has_actor_role(actor, GovernmentRole)
            && !world.has_actor_role(actor, TraderRole)
            && !world.has_actor_role(actor, LordRole)
            && world.actors.employers[actor] == missing
            && !world.flag(actor_obj, "military_unit_id")
            && world.actors.outputs[actor] == food_good
            && !world.farms.region_rows[region].empty()
            && !world.flag(world.regions.objects[region], "wilderness")) {
        const uint64_t aid = world.actors.ids[actor];
        bool owns_farm = false;
        Row parent = world.actors.parent_slots[actor];
        bool parent_has_farm = false;
        const bool parent_living_here = parent != missing && world.actors.alive[parent]
            && world.actors.regions[parent] == region
            && !world.has_actor_role(parent, CorporationRole)
            && !world.has_actor_role(parent, GovernmentRole);
        const uint64_t pid = parent_living_here ? world.actors.ids[parent] : UINT64_MAX;
        for (Row f : world.farms.region_rows[region]) {
            if (world.farms.area[f] <= 0.0) continue;
            if (world.farms.operator_ids[f] == aid) { owns_farm = true; break; }
            if (parent_living_here && world.farms.operator_ids[f] == pid) parent_has_farm = true;
        }
        // Eldest-child farm-heir retention: eldest living child stays on the family farm,
        // while younger siblings are free to enter crafts, factories, or trade.
        if (parent_has_farm && world.flag(world.regions.objects[region], "era1_2_tech_enabled")) {
            bool has_older_sibling = false;
            const Row rbeg = world.regions.actor_offsets[region];
            const Row rend = world.regions.actor_offsets[region + 1];
            for (Row p = rbeg; p < rend; ++p) {
                Row sib = world.regions.actor_roster[p];
                if (sib == actor || !world.actors.alive[sib] || world.actors.parent_slots[sib] != parent) continue;
                if (world.actors.birth_round[sib] < world.actors.birth_round[actor]
                        || (world.actors.birth_round[sib] == world.actors.birth_round[actor]
                            && world.actors.ids[sib] < aid)) {
                    has_older_sibling = true;
                    break;
                }
            }
            if (has_older_sibling) parent_has_farm = false;
        }
        if (!owns_farm && !parent_has_farm) {
            bool has_commons_or_vacant = false;
            Row tile = world.regions.objects[region];
            Row ap_node = world.attribute(actor_obj, "assigned_plot_id");
            std::string assigned_plot = (ap_node != missing && !world.source.is_null(ap_node))
                ? std::string(world.source.string(ap_node)) : std::string();
            Row tenure = world.field(tile, "tenure");
            if (tenure != missing && !world.source.is_null(tenure)) {
                Row plots_node = world.field(world.resolve(tenure), "plots");
                if (plots_node != missing && !world.source.is_null(plots_node)) {
                    Row items = world.source.field(world.resolve(plots_node), "items");
                    const double total_area = world.regions.agricultural_area[region];
                    for (uint32_t j = 0; j < world.source.nodes[items].count; ++j) {
                        Row plot = world.resolve(world.source.child(items, j));
                        Row pid_node = world.field(plot, "plot_id");
                        if (pid_node == missing || world.source.is_null(pid_node)) continue;
                        std::string plot_id(world.source.string(pid_node));
                        if (plot_id != assigned_plot) continue;
                        Row tstatus = world.field(plot, "tenure");
                        if (tstatus != missing && !world.source.is_null(tstatus)) {
                            Row ts = world.resolve(tstatus);
                            Row tname = world.source.field(ts, "name");
                            if (tname != missing && !world.source.is_null(tname)) {
                                auto sv = world.source.string(tname);
                                if (sv == "COMMONS" || sv == "commons") {
                                    has_commons_or_vacant = true;
                                    break;
                                }
                            }
                        }
                        Row frac_node = world.field(plot, "fraction");
                        double frac = (frac_node != missing && !world.source.is_null(frac_node))
                            ? world.source.numeric(frac_node) : 0.0;
                        double allocated = 0.0;
                        for (Row f : world.farms.region_rows[region])
                            if (world.farms.plot_ids[f] == plot_id) allocated += world.farms.area[f];
                        if (total_area * frac - allocated > 0.001) has_commons_or_vacant = true;
                        break;
                    }
                }
            }
            if (!has_commons_or_vacant) {
                auto terrain_bonus_for = [&](Row tdict, std::string_view gn) -> double {
                    if (tdict == missing) return 0.0;
                    Row items = world.source.field(tdict, "items");
                    for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
                        Row pair = world.source.child(items, k);
                        Row kobj = world.resolve(world.source.child(pair, 0));
                        std::string_view kname;
                        if (world.source.nodes[kobj].tag == 's') kname = world.source.string(kobj);
                        else if (world.source.nodes[kobj].tag == 'o') {
                            Row kn = world.source.find(kobj, "name");
                            if (kn != missing) kname = world.source.string(kn);
                        }
                        if (kname == gn) return world.source.numeric(world.source.child(pair, 1));
                    }
                    return 0.0;
                };
                // Detect whether Phase 1 multi-goods are active in this world (preserves legacy 3-good parity)
                bool phase1_world = false;
                for (Row r = 0; !phase1_world && r < world.regions.objects.size(); ++r) {
                    Row tr = world.attribute(world.regions.objects[r], "terrain");
                    if (tr == missing || world.source.is_null(tr)) continue;
                    Row td = world.resolve(tr);
                    for (const char* p1g : {"wool", "cloth", "iron_ore", "iron", "tools", "coal", "porcelain"}) {
                        if (terrain_bonus_for(td, p1g) > 0.0) { phase1_world = true; break; }
                    }
                }
                Row terrain = world.attribute(tile, "terrain");
                Row terrain_dict = (terrain != missing && !world.source.is_null(terrain)) ? world.resolve(terrain) : missing;
                std::vector<std::string> tile_goods;
                if (phase1_world) {
                    auto has_producer_in = [&](Row reg, Row cid) -> bool {
                        for (Row pos = world.regions.actor_offsets[reg]; pos < world.regions.actor_offsets[reg + 1]; ++pos) {
                            Row a = world.regions.actor_roster[pos];
                            if (world.actors.alive[a] && world.actors.outputs[a] == cid) return true;
                        }
                        return false;
                    };
                    auto has_local_producer = [&](Row cid) -> bool { return has_producer_in(region, cid); };
                    auto has_local_input_avail = [&](Row in_cid, double need) -> bool {
                        if (in_cid == missing) return true;
                        if (has_local_producer(in_cid)) return true;
                        double stock = 0.0;
                        for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1]; ++pos) {
                            Row a = world.regions.actor_roster[pos];
                            if (!world.actors.alive[a]) continue;
                            auto cell = world.actors.inventory_offsets[a] + in_cid;
                            stock += world.actors.inventory[cell] + world.actors.inventory_foreign[cell];
                            if (stock >= need) return true;
                        }
                        // Also allow craft entry if any connected trade neighbor produces the input
                        const uint32_t nb0 = world.regions.neighbor_offsets[region];
                        const uint32_t nb1 = world.regions.neighbor_offsets[region + 1];
                        for (uint32_t ni = nb0; ni < nb1; ++ni) {
                            Row nbr = world.regions.neighbor_regions[ni];
                            if (!world.regions.wilderness[nbr] && has_producer_in(nbr, in_cid)) return true;
                        }
                        return false;
                    };
                    // Raw extractive & cash-crop goods: eligible if tile has local terrain deposit or existing producer
                    for (const char* gn : {"wood", "wool", "iron_ore", "coal", "nitrates", "cotton", "sugar", "tea", "tobacco"}) {
                        Row cid = world.commodity_id(gn);
                        if (cid == missing) continue;
                        if (terrain_bonus_for(terrain_dict, gn) > 0.0 || has_local_producer(cid))
                            tile_goods.emplace_back(gn);
                    }
                    // Transport service: eligible on any settled tile with connected trade neighbors
                    if (world.regions.neighbor_offsets[region + 1] > world.regions.neighbor_offsets[region]
                            && world.commodity_id("transport") != missing) {
                        tile_goods.emplace_back("transport");
                    }
                    // Manufactured craft goods: eligible on ANY tile where their input is locally or neighbor-available
                    for (const char* gn : {"furniture", "cloth", "iron", "tools", "fine_textiles", "rum"}) {
                        Row cid = world.commodity_id(gn);
                        if (cid == missing) continue;
                        Row rec = world.region_recipe(region, cid);
                        if (rec == missing) continue;
                        Row n_in_node = world.dictionary_find(rec, "numInput");
                        double num_in = (n_in_node != missing && !world.source.is_null(n_in_node)) ? world.source.numeric(n_in_node) : 0.0;
                        Row in_cid = missing;
                        if (num_in > 0.0) {
                            Row in_node = world.dictionary_find(rec, "input");
                            if (in_node != missing && !world.source.is_null(in_node)) {
                                Row in_obj = world.resolve(in_node);
                                Row in_name = world.source.find(in_obj, "name");
                                if (in_name != missing) in_cid = world.commodity_id(world.source.string(in_name));
                            }
                        }
                        if (has_local_input_avail(in_cid, std::max(1.0, num_in)))
                            tile_goods.emplace_back(gn);
                    }
                    // Rare deposit-gated craft: porcelain requires rare local kaolin clay deposit + wood fuel
                    {
                        Row cid = world.commodity_id("porcelain");
                        if (cid != missing && terrain_bonus_for(terrain_dict, "porcelain") > 0.0) {
                            Row rec = world.region_recipe(region, cid);
                            Row wood_cid = world.commodity_id("wood");
                            if (rec != missing && has_local_input_avail(wood_cid, 2.0))
                                tile_goods.emplace_back("porcelain");
                        }
                    }
                }
                auto effective_family_weight = [&]() -> double {
                    double w = 0.50;
                    Row nat_ref = world.attribute(tile, "owner_nation");
                    if (nat_ref != missing && !world.source.is_null(nat_ref)) {
                        Row nat = world.resolve(nat_ref);
                        Row fw = world.attribute(nat, "family_occupation_weight");
                        if (fw != missing && !world.source.is_null(fw)) w = world.source.numeric(fw);
                        Row pm = world.attribute(nat, "propaganda_occupation_mod");
                        if (pm != missing && !world.source.is_null(pm)) w += world.source.numeric(pm);
                        Row tm = world.attribute(nat, "transport_mobility_mod");
                        if (tm != missing && !world.source.is_null(tm)) w += world.source.numeric(tm);
                        Row techs = world.attribute(nat, "unlocked_techs");
                        if (techs != missing && !world.source.is_null(techs)) {
                            Row tobj = world.resolve(techs);
                            Row titems = world.source.find(tobj, "items");
                            if (titems != missing) {
                                bool has_roads = false, has_canals = false, has_rail = false, has_auto = false;
                                for (uint32_t k = 0; k < world.source.nodes[titems].count; ++k) {
                                    Row tn = world.resolve(world.source.child(titems, k));
                                    if (world.source.nodes[tn].tag != 's') continue;
                                    auto ts = world.source.string(tn);
                                    if (ts == "paved_roads" || ts == "turnpikes") has_roads = true;
                                    else if (ts == "canals") has_canals = true;
                                    else if (ts == "railroads") has_rail = true;
                                    else if (ts == "steam_transport" || ts == "automobiles") has_auto = true;
                                }
                                if (has_roads) w -= 0.04;
                                if (has_canals) w -= 0.05;
                                if (has_rail) w -= 0.08;
                                if (has_auto) w -= 0.08;
                            }
                        }
                    }
                    Row tile_pm = world.attribute(tile, "propaganda_occupation_mod");
                    if (tile_pm != missing && !world.source.is_null(tile_pm)) w += world.source.numeric(tile_pm);
                    return std::max(0.05, std::min(0.90, w));
                };
                auto youth_uniform = [](uint64_t actor_id, uint64_t t_val) -> double {
                    uint64_t z = (actor_id * 0x9E3779B97F4A7C15ULL) ^ (t_val * 0xBF58476D1CE4E5B9ULL) ^ 0x94D049BB133111EBULL;
                    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
                    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
                    z = z ^ (z >> 31);
                    return double(z >> 11) * (1.0 / 9007199254740992.0);
                };
                std::string target_name = "wood";
                bool followed_parent = false;
                double family_weight_used = 0.50;
                if (!phase1_world || tile_goods.empty()) {
                    // Legacy 3-good world: preserve exact wood/furniture comparison
                    double wood_price = 1.0, furn_price = 3.0;
                    Row wrec = world.region_recipe(region, world.commodity_id("wood"));
                    if (wrec != missing) {
                        Row pnode = world.dictionary_find(wrec, "price");
                        if (pnode != missing && !world.source.is_null(pnode))
                            wood_price = world.source.numeric(pnode);
                    }
                    Row frec = world.region_recipe(region, world.commodity_id("furniture"));
                    if (frec != missing) {
                        Row pnode = world.dictionary_find(frec, "price");
                        if (pnode != missing && !world.source.is_null(pnode))
                            furn_price = world.source.numeric(pnode);
                    }
                    const bool pick_furn = wood_price > 0.0 && (furn_price / 3.0) > wood_price * 1.15;
                    target_name = pick_furn ? "furniture" : "wood";
                } else {
                    // Multi-good Phase 1 world: apply parental occupation weight (default 50%,
                    // country-calibrated and modified by propaganda & transport tech) if parent's
                    // non-food occupation is eligible on this tile; otherwise pick highest net return.
                    family_weight_used = effective_family_weight();
                    std::string parent_good_name;
                    if (parent != missing) {
                        auto pgn = world.actor_output_name(parent);
                        if (std::find(tile_goods.begin(), tile_goods.end(), std::string(pgn)) != tile_goods.end())
                            parent_good_name = std::string(pgn);
                    }
                    if (!parent_good_name.empty() && youth_uniform(aid, turn) < family_weight_used) {
                        target_name = parent_good_name;
                        followed_parent = true;
                    } else {
                        double best_score = -1e9;
                        for (const std::string& gn : tile_goods) {
                            Row cid = world.commodity_id(gn);
                            if (cid == missing) continue;
                            Row rec = world.region_recipe(region, cid);
                            if (rec == missing) continue;
                            Row pnode = world.dictionary_find(rec, "price");
                            Row prod_node = world.dictionary_find(rec, "production");
                            Row n_in_node = world.dictionary_find(rec, "numInput");
                            double price = (pnode != missing && !world.source.is_null(pnode)) ? world.source.numeric(pnode) : 1.0;
                            double prod = (prod_node != missing && !world.source.is_null(prod_node)) ? world.source.numeric(prod_node) : 1.0;
                            double num_in = (n_in_node != missing && !world.source.is_null(n_in_node)) ? world.source.numeric(n_in_node) : 0.0;
                            double in_cost = 0.0;
                            if (num_in > 0.0) {
                                Row in_node = world.dictionary_find(rec, "input");
                                if (in_node != missing && !world.source.is_null(in_node)) {
                                    Row in_obj = world.resolve(in_node);
                                    Row in_name = world.source.find(in_obj, "name");
                                    if (in_name != missing) {
                                        Row in_cid = world.commodity_id(world.source.string(in_name));
                                        Row in_rec = in_cid != missing ? world.region_recipe(region, in_cid) : missing;
                                        Row in_p = in_rec != missing ? world.dictionary_find(in_rec, "price") : missing;
                                        if (in_p != missing && !world.source.is_null(in_p))
                                            in_cost = num_in * world.source.numeric(in_p);
                                    }
                                }
                            }
                            double tbonus = 1.0;
                            if (terrain_dict != missing) {
                                double tb = terrain_bonus_for(terrain_dict, gn);
                                if (tb > 0.0) tbonus = std::max(0.1, tb);
                            }
                            // Balance sector size: penalize overcrowded sectors slightly to avoid mono-craft gluts
                            size_t workers = 0;
                            for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1]; ++pos) {
                                Row a = world.regions.actor_roster[pos];
                                if (world.actors.alive[a] && world.actors.outputs[a] == cid) ++workers;
                            }
                            double net = (price * prod * tbonus - in_cost) / (1.0 + 0.05 * double(workers));
                            if (net > best_score) {
                                best_score = net;
                                target_name = gn;
                            }
                        }
                    }
                }
                const Row target_good = world.commodity_id(target_name);
                world.actors.outputs[actor] = target_good;
                world.set_attribute(actor_obj, "output", world.commodity_value(target_good));
                world.set_attribute(actor_obj, "primary_livelihood", world.commodity_value(target_good));
                world.actors.has_primary_livelihood[actor] = 1;
                world.actors.primary_livelihood_dirty[actor] = 1;
                entered[actor] = true;
                events.push_back({actor, region, turn, "food", target_name});
                evidence << "{\"turn\":" << turn << ",\"kind\":\"landless_craft_redirect\",\"actor_id\":"
                         << aid << ",\"old\":\"food\",\"new\":\"" << target_name
                         << "\",\"followed_parent\":" << (followed_parent ? "true" : "false")
                         << ",\"family_weight\":" << family_weight_used
                         << ",\"reason\":\"landless_craft_redirect\"}\n";
                return;
            }
        }
    }
    if (!eligible[actor] || entered[actor]) return;
    entered[actor] = true;
    world.actors.has_primary_livelihood[actor] = 1;
    world.actors.primary_livelihood_dirty[actor] = 1;
    const std::string output(world.actor_output_name(actor));
    if (prior[actor] == output) return;
    events.push_back({actor, world.actors.regions[actor], turn, prior[actor], output});
    evidence << "{\"turn\":" << turn << ",\"kind\":\"youth_livelihood_entry\",\"actor_id\":" << world.actors.ids[actor]
             << ",\"old\":\"" << prior[actor] << "\",\"new\":\"" << output << "\",\"reason\":\"adult_entry\"}\n";
}
void OccupationEntry::save(World& world) {
    for (Row actor = 0; actor < entered.size(); ++actor) if (entered[actor])
        world.set_attribute(world.actors.objects[actor], "primary_livelihood", world.field(world.actors.objects[actor], "output"));
    std::vector<std::vector<Row>> by_region(world.regions.objects.size());
    for (const auto& event : events) {
        Row actor = world.actors.objects[event.actor];
        world.set_attribute(actor, "last_career_switch", integer(world, event.turn));
        world.set_attribute(actor, "livelihood_started_turn", integer(world, event.turn));
        Row values = world.new_dictionary();
        world.dictionary_put(values, "turn", integer(world, event.turn));
        world.dictionary_put(values, "person_id", integer(world, world.actors.ids[event.actor]));
        world.dictionary_put(values, "old", world.source.add_text(event.old_name));
        world.dictionary_put(values, "new", world.source.add_text(event.new_name));
        world.dictionary_put(values, "reason", world.source.add_text("adult_entry"));
        Row no = world.source.add_boolean(true);
        world.dictionary_put(values, "voluntary", no);
        by_region[event.region].push_back(values);
        if (event.old_name != "none" && event.old_name != "gov") {
            Row memory = world.field(actor, "memory");
            Row history = world.dictionary_find(memory, "mem_career_history");
            if (history == missing) world.dictionary_put(memory, "mem_career_history", world.new_list({world.source.add_text(event.old_name)}));
            else {
                Row items = world.source.field(world.resolve(history), "items");
                std::vector<Row> rows;
                auto count = world.source.nodes[items].count;
                for (uint32_t i = count > 31 ? count - 31 : 0; i < count; ++i) rows.push_back(world.source.child(items, i));
                rows.push_back(world.source.add_text(event.old_name));
                world.source.replace_children(items, rows);
            }
        }
    }
    for (Row region = 0; region < by_region.size(); ++region) {
        auto& additions = by_region[region];
        if (additions.empty()) continue;
        Row prior_log = world.attribute(world.regions.objects[region], "career_events");
        std::vector<Row> rows;
        if (prior_log != missing) {
            Row items = world.source.field(world.resolve(prior_log), "items");
            auto count = world.source.nodes[items].count;
            size_t keep = additions.size() >= 500 ? 0 : 500 - additions.size();
            for (uint32_t i = count > keep ? count - keep : 0; i < count; ++i) rows.push_back(world.source.child(items, i));
        }
        auto begin = additions.size() > 500 ? additions.size() - 500 : 0;
        rows.insert(rows.end(), additions.begin() + begin, additions.end());
        world.set_attribute(world.regions.objects[region], "career_events", world.new_list(rows));
    }
    events.clear();
}
}
