#include "corporate_governance.hpp"
#include "tool_durability.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

namespace coc::corporate_governance {
namespace {

double number(const World& world, Row object, std::string_view name, double fallback = 0.0) {
    Row value = world.attribute(object, name);
    return (value == missing || world.source.is_null(value)) ? fallback : world.source.numeric(value);
}

double contractual_payroll(const World& world, Row firm_row) {
    const size_t n = world.employee_count(firm_row);
    if (n == 0) return 0.0;
    const double w = world.actor_wage(firm_row, 1.0);
    return double(n) * std::max(0.0, w);
}

void bind_employment_agreement(World& world, Row worker, Row firm, uint64_t turn, double shift_hours) {
    Row current = world.attribute(worker, "labor_agreement");
    if (current != missing && !world.source.is_null(current)) {
        Row ag = world.resolve(current);
        world.set_attribute(ag, "employer", world.reference(firm));
        world.set_attribute(ag, "active", world.source.add_boolean(true));
        world.set_attribute(ag, "shift_hours", world.source.add_number(shift_hours));
        world.set_attribute(ag, "start_turn", world.source.add_integer(int64_t(turn)));
    }
}

std::vector<std::string> get_vertical_inputs(const World& world, Row firm_obj) {
    std::vector<std::string> out;
    Row node = world.attribute(firm_obj, "_vertical_inputs");
    if (node == missing || world.source.is_null(node)) return out;
    Row resolved = world.resolve(node);
    if (world.source.nodes[resolved].tag != 's') return out;
    const std::string_view sv = world.source.string(resolved);
    size_t start = 0;
    while (start < sv.size()) {
        size_t comma = sv.find(',', start);
        if (comma == std::string_view::npos) comma = sv.size();
        if (comma > start) out.emplace_back(sv.substr(start, comma - start));
        start = comma + 1;
    }
    return out;
}

void set_vertical_inputs(World& world, Row firm_obj, const std::vector<std::string>& goods) {
    std::string joined;
    for (size_t i = 0; i < goods.size(); ++i) {
        if (i) joined += ',';
        joined += goods[i];
    }
    world.set_attribute(firm_obj, "_vertical_inputs",
                        joined.empty() ? world.source.add_null() : world.source.add_text(joined));
}

bool has_vertical_input(const std::vector<std::string>& goods, std::string_view name) {
    for (const auto& g : goods) if (g == name) return true;
    return false;
}

double recipe_input_for(const World& world, Row region, Row cid, Row& in_cid_out, std::string& in_name_out) {
    in_cid_out = missing;
    in_name_out.clear();
    Row rec = world.region_recipe(region, cid);
    if (rec == missing) return 0.0;
    Row nin = world.dictionary_find(rec, "numInput");
    const double n = (nin != missing && !world.source.is_null(nin)) ? world.source.numeric(nin) : 0.0;
    if (n <= 0.0) return 0.0;
    Row in_n = world.dictionary_find(rec, "input");
    if (in_n == missing || world.source.is_null(in_n)) return 0.0;
    Row in_r = world.resolve(in_n);
    Row nm = world.source.nodes[in_r].tag == 's' ? in_r : world.source.field(in_r, "name");
    if (nm == missing || world.source.is_null(nm)) return 0.0;
    in_name_out = std::string(world.source.string(nm));
    in_cid_out = world.commodity_id(in_name_out);
    return n;
}

} // namespace

double span_of_control(const World& world, Row region) {
    Row tile = world.regions.objects.at(region);
    double span = 12.0; // Pre-industrial workshop span of control
    Row unlocked = world.attribute(tile, "unlocked_technologies");
    if (unlocked != missing && !world.source.is_null(unlocked)) {
        Row uobj = world.resolve(unlocked);
        Row items = world.source.field(uobj, "items");
        if (items != missing) {
            const uint32_t cnt = world.source.nodes[items].count;
            for (uint32_t i = 0; i < cnt; ++i) {
                Row node = world.resolve(world.source.child(items, i));
                if (world.source.nodes[node].tag != 's') continue;
                const std::string_view tech = world.source.string(node);
                if (tech == "double_entry_bookkeeping" || tech == "banking" || tech == "joint_stock_companies") {
                    span += 12.0;
                } else if (tech == "macadam_roads" || tech == "canals" || tech == "steam_power" || tech == "puddling_furnace") {
                    span += 18.0;
                } else if (tech == "railroads" || tech == "bessemer_steel" || tech == "telegraph") {
                    span += 45.0;
                } else if (tech == "dynamo_electrification" || tech == "mechanized_mining" || tech == "mechanized_forestry") {
                    span += 90.0;
                }
            }
        }
    }
    return span;
}

double org_marginal_efficiency(size_t current_workers, double machinery_level, double base_span) {
    const double mach = std::max(0.5, machinery_level);
    const double eff_span = std::max(6.0, base_span * (0.75 + 0.35 * mach));
    const double L = double(current_workers + 1);
    const double ratio = L / eff_span;
    // Coasean organizational overhead drag: smooth decay around eff_span
    const double coase = 1.0 / (1.0 + ratio * ratio);
    // Physical workstation crowding (Cobb-Douglas diminishing returns above installed slots)
    const double k_slots = 8.0 * std::pow(std::max(1.0, mach), 1.35);
    const double crowding = (L > k_slots) ? std::pow(k_slots / L, 0.45) : 1.0;
    return std::clamp(coase * crowding, 0.05, 1.0);
}

size_t desired_headcount(const World& world, Row region, Row firm_row,
                         double wage, double base_mrpl, double liquid_funding,
                         size_t city_adults) {
    if (world.actors.business_closed[firm_row] || !world.actors.alive[firm_row]) return 0;
    if (city_adults == 0 || wage <= 0.0) return 0;
    Row fobj = world.actors.objects[firm_row];
    const double mach = std::max(0.5, number(world, fobj, "machinery_level", 1.0)
        - number(world, fobj, "broken_machinery", 0.0));
    const double base_span = span_of_control(world, region);

    // 1. Working-capital / credit funding limit
    const size_t fund_cap = size_t(std::floor(std::max(0.0, liquid_funding) / std::max(0.05, wage)));
    const size_t demo_cap = std::min(city_adults, fund_cap);
    if (demo_cap == 0) return 0;

    // 2. Economic profitability limit: hire while marginal revenue product >= wage
    // Binary search over [0, demo_cap] since org_marginal_efficiency is monotonically decreasing in L
    size_t lo = 0, hi = demo_cap;
    const double target_mrpl = wage * 1.02;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo + 1) / 2;
        const double marg = base_mrpl * org_marginal_efficiency(mid - 1, mach, base_span);
        if (marg >= target_mrpl) lo = mid;
        else hi = mid - 1;
    }
    // Always allow at least 1 worker if funded so newly incorporated firms can start operating
    return std::max<size_t>(1, lo);
}

void step_corporate_ma_and_antitrust(World& world, BankSettlement& banks, Funds& funds,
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

    // 0. Dissolve idle 0-employee shells, count city adults, and group active firms & solo producers
    std::unordered_map<Row, std::vector<Row>> by_sector;
    std::unordered_map<Row, size_t> solo_by_sector;
    size_t city_adults = 0;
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
        } else if (!world.has_actor_role(arow, GovernmentRole)) {
            const double born = world.actors.birth_round[arow];
            const double elapsed = std::max(0.0, double(turn) - born);
            const double age = world.has_actor_role(arow, NativeChildRole) ? elapsed
                : born < 0 ? double(turn) - born : (world.actors.founding_age_offset[arow] > 0
                    ? world.actors.founding_age_offset[arow] : 22.0) + elapsed;
            if (age >= 16.0) ++city_adults;
            if (!world.has_actor_role(arow, TraderRole)
                    && !world.has_actor_role(arow, LordRole)
                    && world.actors.employers[arow] == missing) {
                const Row out_g = world.actors.outputs[arow];
                if (out_g != missing) ++solo_by_sector[out_g];
            }
        }
    }

    // Read parliamentary/tile antitrust HHI threshold if set (defaults to 3500)
    double hhi_threshold = number(world, tile, "antitrust_hhi_threshold", 3500.0);
    if (Row owner_nat = world.attribute(tile, "owner_nation"); owner_nat != missing && !world.source.is_null(owner_nat)) {
        hhi_threshold = number(world, world.resolve(owner_nat), "antitrust_hhi_threshold", hhi_threshold);
    }

    bool employees_changed = false;
    const double bank_loan_rate = (bank != missing) ? banks.loan_rate(bank) : 0.05;
    const double pe_mult = std::clamp(8.0 - 40.0 * bank_loan_rate, 3.0, 8.0);
    const double city_est_gdp = std::max(50.0 * cpi, double(std::max<size_t>(1, city_adults)) * 3.0 * cpi);
    const double base_span = span_of_control(world, region);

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

        // 1. Horizontal Buyouts (3-Component Valuation: NAV + EarningsValue + Synergy)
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
                            // Inherit any vertical upstream divisions owned by the acquired target
                            const auto t_vlist = get_vertical_inputs(world, tobj);
                            if (!t_vlist.empty()) {
                                auto b_vlist = get_vertical_inputs(world, bobj);
                                bool changed_v = false;
                                for (const auto& vg : t_vlist) {
                                    if (!has_vertical_input(b_vlist, vg)) {
                                        b_vlist.push_back(vg);
                                        changed_v = true;
                                    }
                                }
                                if (changed_v) set_vertical_inputs(world, bobj, b_vlist);
                            }
                            // Natural post-merger headcount capacity via Coasean span + funding + MRPL (no hardcoded cap)
                            const double b_wage = world.actor_wage(buyer, std::max(1.0, cpi * 1.5));
                            const double b_mm = new_mach < 1.0 ? 0.5 : (1.0 + 0.4 * std::min(3.0, new_mach - 1.0));
                            const double b_mrpl = std::max(cpi * 0.5, (out_p - sec_in_cost) * sec_base_prod * b_mm * 0.90);
                            const double b_post_fund = firm_liq(buyer) + (bank != missing && !banks.is_frozen(bank) ? banks.lending_capacity(bank) : 0.0);
                            const size_t new_maxe = desired_headcount(world, region, buyer, b_wage, b_mrpl, b_post_fund, city_adults);
                            world.set_attribute(bobj, "max_employees", world.source.add_number(double(new_maxe)));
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
                                if (b_cur < new_maxe) {
                                    world.set_attribute(wobj, "employer", world.reference(bobj));
                                    world.actors.employers[wrow] = buyer;
                                    world.actors.actor_state_dirty[wrow] |= 1;
                                    bind_employment_agreement(world, wobj, bobj, turn, world.actors.shift_hours[buyer]);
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

        // 2. True Sector HHI, Deposit-Aware Excess-Profits Tax & Materiality+Conduct Antitrust Spin-Off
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

            // Scale-invariant materiality + conduct/harm antitrust test (replaces hardcoded d_emp >= 20)
            const double last_breakup = number(world, tile, "_last_antitrust_turn", -100.0);
            const size_t d_emp = world.employee_count(dom_firm);
            const double dom_mach = std::max(1.0, number(world, dobj, "machinery_level", 1.0));
            const double dom_mm = dom_mach < 1.0 ? 0.5 : (1.0 + 0.4 * std::min(3.0, dom_mach - 1.0));
            const double dom_wage = world.actor_wage(dom_firm, cpi * 1.5);
            const double dom_eff = org_marginal_efficiency(d_emp > 0 ? d_emp - 1 : 0, dom_mach, base_span);
            const double dom_prod_per_w = std::max(0.1, sec_base_prod * dom_mm * dom_eff);
            const double dom_est_rev = dom_prod_per_w * out_p * double(d_emp);
            const double dom_mrpl = std::max(0.01, (out_p - sec_in_cost) * dom_prod_per_w);
            const double unit_cost = sec_in_cost + dom_wage / dom_prod_per_w;
            const double price_markup = (out_p - unit_cost) / std::max(0.01, out_p);

            const size_t min_material_emp = std::max<size_t>(4, size_t(std::ceil(0.08 * double(city_adults))));
            const bool is_material = (d_emp >= min_material_emp) || (dom_est_rev >= 0.05 * city_est_gdp);
            const bool has_conduct_harm = (price_markup > 0.45)
                || (dom_wage / dom_mrpl < 0.50)
                || (d_tot_liq > std::max(60.0 * cpi, 6.0 * d_payroll));

            if (hhi > hhi_threshold && dom_share >= 0.60 && d_emp >= 4
                    && is_material && has_conduct_harm
                    && double(turn) - last_breakup >= 40.0) {
                world.set_attribute(tile, "_last_antitrust_turn", world.source.add_number(double(turn)));
                const size_t release_n = d_emp / 2;
                std::vector<Row> dom_workers;
                dom_workers.reserve(d_emp);
                for (size_t i = 0; i < d_emp; ++i) {
                    const Row wrow = world.employee_at(dom_firm, i);
                    if (world.actors.alive[wrow] && world.actors.employers[wrow] == dom_firm)
                        dom_workers.push_back(wrow);
                }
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
                    const double cur_maxe = number(world, dobj, "max_employees", double(d_emp));
                    const double spin_cap = std::max(4.0, std::floor(cur_maxe * 0.55));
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
                    world.set_attribute(spin_obj, "wage", world.source.add_number(dom_wage));
                    world.set_attribute(spin_obj, "max_employees", world.source.add_integer(int64_t(spin_cap)));
                    world.set_attribute(spin_obj, "shift_hours", world.source.add_number(world.actors.shift_hours[dom_firm]));
                    world.set_attribute(spin_obj, "machinery_level", world.source.add_number(dom_mach));
                    world.set_attribute(spin_obj, "broken_machinery", world.source.add_number(0.0));
                    world.set_attribute(spin_obj, "region", world.source.add_text(world.regions.names[region]));
                    world.set_attribute(spin_obj, "home_currency", world.source.add_text(currency_str));
                    world.set_attribute(spin_obj, "_bank_ref", bank == missing ? world.source.add_null()
                        : world.reference(world.bank_objects[bank]));
                    const double actual_xfer = std::min(spin_cash, std::max(0.0, world.actors.cash[dom_firm]));
                    if (actual_xfer > 0.0) funds.change(funds.bind(dobj), -actual_xfer);
                    world.set_attribute(spin_obj, "cash", world.source.add_number(actual_xfer));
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
                        bind_employment_agreement(world, wobj, spin_obj, turn, world.actors.shift_hours[dom_firm]);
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
                const double cur_maxe = number(world, dobj, "max_employees", double(d_emp));
                world.set_attribute(dobj, "max_employees", world.source.add_number(std::max(4.0, std::floor(cur_maxe * 0.55))));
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
                // Vertical Antitrust Divestiture: if the broken-up monopoly was vertically
                // integrated, strip its upstream divisions so competition is restored across stages.
                const bool had_vertical = !get_vertical_inputs(world, dobj).empty();
                if (had_vertical) {
                    set_vertical_inputs(world, dobj, {});
                }
                evidence << "{\"turn\":" << turn << ",\"kind\":\"antitrust_breakup\",\"firm_id\":"
                         << world.actors.ids[dom_firm] << ",\"spinoff_id\":" << spin_id
                         << ",\"hhi\":" << std::round(hhi)
                         << ",\"share_pct\":" << std::round(dom_share * 100.0)
                         << ",\"markup_pct\":" << std::round(price_markup * 100.0)
                         << ",\"vertical_divested\":" << (had_vertical ? "true" : "false")
                         << ",\"transferred_workers\":" << released << ",\"fine\":" << fine << "}\n";
            }
        }
    }

    // 3. Vertical Integration (Carnegie Steel / Krupp style):
    // Downstream corporations acquire upstream suppliers (e.g. tools -> iron -> iron_ore,
    // furniture -> wood, rum -> sugar) or organically open an internal upstream division
    // when their required input is chronically scarce on the local market.
    Row v_dem_log = world.attribute(tile, "demand_log");
    Row v_sup_log = world.attribute(tile, "supply_log");
    auto last_tile_log = [&](Row log_n, std::string_view gname) -> double {
        if (log_n == missing || world.source.is_null(log_n)) return 0.0;
        Row ser = world.dictionary_find(world.resolve(log_n), gname);
        if (ser == missing || world.source.is_null(ser)) return 0.0;
        Row items = world.source.field(world.resolve(ser), "items");
        if (items == missing || world.source.nodes[items].count == 0) return 0.0;
        Row last = world.source.child(items, world.source.nodes[items].count - 1);
        return world.source.is_null(last) ? 0.0 : std::max(0.0, world.source.numeric(last));
    };
    auto tile_terrain_ok = [&](std::string_view gname) -> bool {
        Row tb = world.attribute(tile, "terrain_bonuses");
        if (tb == missing || world.source.is_null(tb)) return true;
        Row items = world.source.field(world.resolve(tb), "items");
        if (items == missing) return true;
        for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
            Row pair = world.source.child(items, k);
            Row kobj = world.resolve(world.source.child(pair, 0));
            std::string_view kn;
            if (world.source.nodes[kobj].tag == 's') kn = world.source.string(kobj);
            else if (world.source.nodes[kobj].tag == 'o') {
                Row n = world.source.find(kobj, "name");
                if (n != missing) kn = world.source.string(n);
            }
            if (kn == gname) return world.source.numeric(world.source.child(pair, 1)) > 0.0;
        }
        return false;
    };
    for (auto& [sec_g, firms] : by_sector) {
        if (firms.empty()) continue;
        Row in_cid = missing;
        std::string in_name;
        const double num_in = recipe_input_for(world, region, sec_g, in_cid, in_name);
        if (num_in <= 0.0 || in_cid == missing || in_name.empty() || in_name == "food") continue;
        const double in_dem = last_tile_log(v_dem_log, in_name);
        const double in_sup = last_tile_log(v_sup_log, in_name);
        const bool input_scarce = (in_dem > 0.0 && in_dem > in_sup * 1.25) || (in_sup < 5.0);

        // Pick largest living downstream firm in this sector
        Row buyer = missing;
        size_t best_emp = 0;
        for (Row f : firms) {
            if (!world.actors.alive[f] || world.actors.business_closed[f]) continue;
            const size_t ne = world.employee_count(f);
            if (ne >= 3 && ne > best_emp) { best_emp = ne; buyer = f; }
        }
        if (buyer == missing) continue;
        Row bobj = world.actors.objects[buyer];
        auto v_list = get_vertical_inputs(world, bobj);
        if (has_vertical_input(v_list, in_name)) {
            // Already integrated 1 stage up; check if we can integrate 2nd stage (e.g. iron -> iron_ore)
            Row in2_cid = missing;
            std::string in2_name;
            const double num_in2 = recipe_input_for(world, region, in_cid, in2_cid, in2_name);
            if (num_in2 > 0.0 && in2_cid != missing && !in2_name.empty() && !has_vertical_input(v_list, in2_name)) {
                const double in2_dem = last_tile_log(v_dem_log, in2_name);
                const double in2_sup = last_tile_log(v_sup_log, in2_name);
                const bool in2_scarce = (in2_dem > in2_sup * 1.25) || (in2_sup < 5.0);
                const double b_cash = std::max(0.0, world.actors.cash[buyer]);
                const double b_dep = (bank != missing) ? banks.deposit_balance(bank, bobj) : 0.0;
                const double charter_fee = std::round(10.0 * cpi * 100.0) / 100.0;
                if (in2_scarce && tile_terrain_ok(in2_name) && gov_agent != missing
                        && b_cash + b_dep >= std::max(25.0 * cpi, charter_fee * 2.0)) {
                    const double from_c = std::min(b_cash, charter_fee);
                    const double from_d = charter_fee - from_c;
                    if (from_c > 0.0) { funds.change(funds.bind(bobj), -from_c); funds.change(funds.bind(gov_agent), from_c); }
                    if (from_d > 0.0 && bank != missing) banks.transfer_deposit(world, bank, bobj, gov_agent, from_d, {region, turn, "vertical_expansion"});
                    v_list.insert(v_list.begin(), in2_name); // upstream-first order!
                    set_vertical_inputs(world, bobj, v_list);
                    evidence << "{\"turn\":" << turn << ",\"kind\":\"vertical_expansion\",\"firm_id\":"
                             << world.actors.ids[buyer] << ",\"upstream_good\":\"" << in2_name
                             << "\",\"downstream_good\":\"" << world.commodity_name(sec_g) << "\"}\n";
                }
            }
            continue;
        }

        // Path A: Vertically acquire an upstream corporation producing in_cid
        auto up_it = by_sector.find(in_cid);
        bool integrated = false;
        if (up_it != by_sector.end() && !up_it->second.empty()) {
            Row target = missing;
            size_t min_emp = SIZE_MAX;
            for (Row uf : up_it->second) {
                if (uf == buyer || !world.actors.alive[uf] || world.actors.business_closed[uf]) continue;
                const size_t une = world.employee_count(uf);
                if (une > 0 && une < min_emp) { min_emp = une; target = uf; }
            }
            if (target != missing && (input_scarce || best_emp >= min_emp * 2)) {
                Row tobj = world.actors.objects[target];
                const double t_cash = std::max(0.0, world.actors.cash[target]);
                const double t_dep = (bank != missing) ? banks.deposit_balance(bank, tobj) : 0.0;
                const double t_debt = (bank != missing) ? banks.loan_principal(tobj) : 0.0;
                const double t_mach = std::max(1.0, number(world, tobj, "machinery_level", 1.0));
                const Row tib = world.actors.inventory_offsets[target];
                const Row tie = world.actors.inventory_offsets[target + 1];
                const double t_inv = (in_cid < tie - tib) ? std::max(0.0, world.actors.inventory[tib + in_cid]) : 0.0;
                const double in_p = rec_p(in_cid, 1.0);
                const double nav = std::max(0.0, t_cash + t_dep - t_debt)
                    + t_mach * equip_unit_val * 0.55 + t_inv * in_p * 0.60;
                const double offer = std::round(std::max(5.0 * cpi, nav * 1.15) * 100.0) / 100.0;
                const double b_reserve = std::max(15.0 * cpi, contractual_payroll(world, buyer) * 2.0);
                double b_avail = std::max(0.0, world.actors.cash[buyer] - b_reserve);
                if (b_avail < offer && bank != missing && !banks.is_frozen(bank))
                    b_avail += banks.accessible_deposits(bank, bobj);
                if (b_avail >= offer) {
                    Row recipient = missing;
                    Row town = world.attribute(tobj, "owner");
                    if (town != missing && !world.source.is_null(town)) {
                        const Row orow = world.actor_row(world.resolve(town));
                        if (orow != missing && world.actors.alive[orow]) recipient = world.actors.objects[orow];
                    }
                    if (recipient == missing) recipient = gov_agent;
                    if (recipient != missing) {
                        double need = std::max(0.0, offer - std::max(0.0, world.actors.cash[buyer] - b_reserve));
                        if (need > 0.0 && bank != missing && !banks.is_frozen(bank)) {
                            const double dep = std::min(banks.accessible_deposits(bank, bobj), need);
                            if (dep > 0.0) banks.withdraw(world, bank, bobj, dep, {region, turn, "vertical_acquisition"});
                        }
                        const double paid = std::min(offer, std::max(0.0, world.actors.cash[buyer]));
                        if (paid + 1e-6 >= offer * 0.90) {
                            funds.change(funds.bind(bobj), -paid);
                            funds.change(funds.bind(recipient), paid);
                            const double rem_tc = std::max(0.0, world.actors.cash[target]);
                            if (rem_tc > 0.0) { funds.change(funds.bind(tobj), -rem_tc); funds.change(funds.bind(bobj), rem_tc); }
                            if (bank != missing && t_dep > 0.0)
                                banks.transfer_deposit(world, bank, tobj, bobj, t_dep, {region, turn, "vertical_acquisition_assets"});
                            const Row bib = world.actors.inventory_offsets[buyer];
                            const Row bie = world.actors.inventory_offsets[buyer + 1];
                            if (t_inv > 0.0 && in_cid < bie - bib) {
                                world.actors.inventory[tib + in_cid] = 0.0;
                                world.actors.inventory[bib + in_cid] += t_inv;
                                world.set_actor_inventory_graph_number(target, uint32_t(in_cid), 0.0);
                                world.set_actor_inventory_graph_number(buyer, uint32_t(in_cid), world.actors.inventory[bib + in_cid]);
                            }
                            const double b_mach = std::max(1.0, number(world, bobj, "machinery_level", 1.0));
                            world.set_attribute(bobj, "machinery_level", world.source.add_number(std::min(4.5, std::max(b_mach, t_mach) + 0.20)));
                            // Absorb target's upstream workers
                            std::vector<Row> t_workers;
                            const size_t t_ne = world.employee_count(target);
                            for (size_t i = 0; i < t_ne; ++i) {
                                const Row wr = world.employee_at(target, i);
                                if (world.actors.alive[wr] && world.actors.employers[wr] == target) t_workers.push_back(wr);
                            }
                            for (Row wr : t_workers) {
                                Row wobj = world.actors.objects[wr];
                                world.set_attribute(wobj, "employer", world.reference(bobj));
                                world.actors.employers[wr] = buyer;
                                world.actors.actor_state_dirty[wr] |= 1;
                                bind_employment_agreement(world, wobj, bobj, turn, world.actors.shift_hours[buyer]);
                                employees_changed = true;
                            }
                            // Inherit any upstream divisions target already had, then add in_name
                            for (const auto& up_g : get_vertical_inputs(world, tobj))
                                if (!has_vertical_input(v_list, up_g)) v_list.push_back(up_g);
                            if (!has_vertical_input(v_list, in_name)) v_list.push_back(in_name);
                            set_vertical_inputs(world, bobj, v_list);
                            world.actors.business_closed[target] = 1;
                            world.actors.actor_state_dirty[target] |= 1;
                            world.set_attribute(tobj, "business_closed", world.source.add_boolean(true));
                            world.set_attribute(tobj, "max_employees", world.source.add_number(0.0));
                            if (employees_changed) {
                                world.actors.employee_index_dirty = true;
                                world.rebuild_employee_index();
                                employees_changed = false;
                            }
                            evidence << "{\"turn\":" << turn << ",\"kind\":\"vertical_acquisition\",\"buyer_id\":"
                                     << world.actors.ids[buyer] << ",\"target_id\":" << world.actors.ids[target]
                                     << ",\"upstream_good\":\"" << in_name
                                     << "\",\"downstream_good\":\"" << world.commodity_name(sec_g)
                                     << "\",\"price\":" << paid << "}\n";
                            integrated = true;
                        }
                    }
                }
            }
        }

        // Path B: Organic Backward Integration (open internal upstream division when input is scarce)
        if (!integrated && input_scarce && best_emp >= 4 && gov_agent != missing) {
            Row up_in_cid = missing;
            std::string up_in_name;
            const double up_num_in = recipe_input_for(world, region, in_cid, up_in_cid, up_in_name);
            const bool can_extract = (up_num_in > 0.0) || tile_terrain_ok(in_name);
            const double b_cash = std::max(0.0, world.actors.cash[buyer]);
            const double b_dep = (bank != missing) ? banks.deposit_balance(bank, bobj) : 0.0;
            const double charter_fee = std::round(10.0 * cpi * 100.0) / 100.0;
            if (can_extract && b_cash + b_dep >= std::max(25.0 * cpi, charter_fee * 2.0)) {
                const double from_c = std::min(b_cash, charter_fee);
                const double from_d = charter_fee - from_c;
                if (from_c > 0.0) { funds.change(funds.bind(bobj), -from_c); funds.change(funds.bind(gov_agent), from_c); }
                if (from_d > 0.0 && bank != missing) banks.transfer_deposit(world, bank, bobj, gov_agent, from_d, {region, turn, "vertical_expansion"});
                v_list.push_back(in_name);
                set_vertical_inputs(world, bobj, v_list);
                evidence << "{\"turn\":" << turn << ",\"kind\":\"vertical_expansion\",\"firm_id\":"
                         << world.actors.ids[buyer] << ",\"upstream_good\":\"" << in_name
                         << "\",\"downstream_good\":\"" << world.commodity_name(sec_g) << "\"}\n";
            }
        }
    }

    if (employees_changed) {
        world.actors.employee_index_dirty = true;
        world.rebuild_employee_index();
    }
}

size_t produce_vertical_inputs(World& world, CoreHistories& histories, Row region,
                               Row firm_row, size_t available_workers,
                               uint64_t turn, RecordWriter& evidence) {
    if (available_workers < 2) return 0;
    Row tile = world.regions.objects.at(region);
    if (!world.flag(tile, "era1_2_tech_enabled")) return 0;
    Row fobj = world.actors.objects.at(firm_row);
    const auto v_goods = get_vertical_inputs(world, fobj);
    if (v_goods.empty()) return 0;

    const Row ib = world.actors.inventory_offsets[firm_row];
    const Row ie = world.actors.inventory_offsets[firm_row + 1];
    const double mach = std::max(0.5, number(world, fobj, "machinery_level", 1.0)
        - number(world, fobj, "broken_machinery", 0.0));
    const double mach_mult = mach < 1.0 ? 0.5 : (1.0 + 0.40 * std::min(3.5, mach - 1.0));
    const double firm_wage = world.actor_wage(firm_row, world.region_cpi(region) * 1.25);
    auto rec_price = [&](Row cid, double fb) -> double {
        if (cid == missing) return fb;
        Row rec = world.region_recipe(region, cid);
        Row pn = rec != missing ? world.dictionary_find(rec, "price") : missing;
        return (pn != missing && !world.source.is_null(pn)) ? std::max(0.01, world.source.numeric(pn)) : fb;
    };
    // Allocate up to 50% of corporate workers to internal upstream stages when make-or-buy favors in-house
    const size_t max_up_budget = std::max<size_t>(1, size_t(std::floor(double(available_workers) * 0.50)));
    size_t total_used = 0;

    for (const auto& up_name : v_goods) {
        if (total_used >= max_up_budget) break;
        const Row up_cid = world.commodity_id(up_name);
        if (up_cid == missing || up_cid >= ie - ib) continue;
        Row rec = world.region_recipe(region, up_cid);
        if (rec == missing) continue;
        Row prn = world.dictionary_find(rec, "production");
        const double base_prod = (prn != missing && !world.source.is_null(prn)) ? std::max(0.0, world.source.numeric(prn)) : 0.0;
        if (base_prod <= 0.0) continue;

        Row sub_in_cid = missing;
        std::string sub_in_name;
        const double sub_num_in = recipe_input_for(world, region, up_cid, sub_in_cid, sub_in_name);
        const double sub_in_cost = (sub_num_in > 0.0 && sub_in_cid != missing) ? (sub_num_in * rec_price(sub_in_cid, 0.0)) : 0.0;
        const double internal_unit_cost = (firm_wage + sub_in_cost) / std::max(0.1, base_prod * mach_mult);
        const double mkt_p = rec_price(up_cid, 1.0);
        const bool make_cheaper = (internal_unit_cost < mkt_p);

        const double cur_stock = std::max(0.0, world.actors.inventory[ib + up_cid]);
        // Make-or-buy buffer: hold a deeper 3.0x internal buffer when in-house is cheaper than market
        const double target_buf = std::max(4.0, double(available_workers) * (make_cheaper ? 3.0 : 1.5));
        if (cur_stock >= target_buf) continue;

        size_t slots = std::max<size_t>(1, (max_up_budget - total_used) / std::max<size_t>(1, v_goods.size()));
        if (sub_num_in > 0.0) {
            if (sub_in_cid == missing || sub_in_cid >= ie - ib) continue;
            const double have_sub = std::max(0.0, world.actors.inventory[ib + sub_in_cid]);
            const size_t max_by_in = size_t(std::floor(have_sub / sub_num_in));
            if (max_by_in == 0) continue;
            slots = std::min(slots, max_by_in);
            const double consumed = double(slots) * sub_num_in;
            world.actors.inventory[ib + sub_in_cid] -= consumed;
            world.set_actor_inventory_graph_number(firm_row, uint32_t(sub_in_cid), world.actors.inventory[ib + sub_in_cid]);
        }
        const double produced = std::max(1.0, std::nearbyint(double(slots) * base_prod * mach_mult));
        world.actors.inventory[ib + up_cid] += produced;
        world.set_actor_inventory_graph_number(firm_row, uint32_t(up_cid), world.actors.inventory[ib + up_cid]);
        histories.set_production(region, uint32_t(up_cid), produced);
        total_used += slots;
        evidence << "{\"turn\":" << turn << ",\"kind\":\"vertical_internal_production\",\"firm_id\":"
                 << world.actors.ids[firm_row] << ",\"good\":\"" << up_name
                 << "\",\"units\":" << produced << ",\"workers_used\":" << slots << "}\n";
    }
    return total_used;
}

bool prefers_internal_production(const World& world, Row region, Row firm_row,
                                 std::string_view good, double market_price) {
    if (region == missing || firm_row == missing) return false;
    if (!world.has_actor_role(firm_row, CorporationRole) || world.actors.business_closed[firm_row]) return false;
    Row tile = world.regions.objects.at(region);
    if (!world.flag(tile, "era1_2_tech_enabled")) return false;
    Row fobj = world.actors.objects.at(firm_row);
    const auto v_goods = get_vertical_inputs(world, fobj);
    if (!has_vertical_input(v_goods, good)) return false;
    const Row cid = world.commodity_id(good);
    if (cid == missing) return false;
    Row rec = world.region_recipe(region, cid);
    if (rec == missing) return false;
    Row prn = world.dictionary_find(rec, "production");
    const double base_prod = (prn != missing && !world.source.is_null(prn)) ? std::max(0.1, world.source.numeric(prn)) : 1.0;
    const double mach = std::max(0.5, number(world, fobj, "machinery_level", 1.0)
        - number(world, fobj, "broken_machinery", 0.0));
    const double mach_mult = mach < 1.0 ? 0.5 : (1.0 + 0.40 * std::min(3.5, mach - 1.0));
    const double firm_wage = world.actor_wage(firm_row, world.region_cpi(region) * 1.25);
    Row sub_in_cid = missing;
    std::string sub_in_name;
    const double sub_num_in = recipe_input_for(world, region, cid, sub_in_cid, sub_in_name);
    double sub_in_cost = 0.0;
    if (sub_num_in > 0.0 && sub_in_cid != missing) {
        Row srec = world.region_recipe(region, sub_in_cid);
        Row spn = srec != missing ? world.dictionary_find(srec, "price") : missing;
        if (spn != missing && !world.source.is_null(spn)) sub_in_cost = sub_num_in * std::max(0.01, world.source.numeric(spn));
    }
    const double internal_unit_cost = (firm_wage + sub_in_cost) / std::max(0.1, base_prod * mach_mult);
    return internal_unit_cost < market_price;
}

void issue_artisan_working_capital_loans(World& world, BankSettlement& banks,
                                         Row region, uint64_t turn, RecordWriter& evidence) {
    Row tile = world.regions.objects.at(region);
    if (!world.flag(tile, "era1_2_tech_enabled")) return;
    const Row bank = world.regions.banks.at(region);
    if (bank == missing || banks.is_frozen(bank)) return;

    const Row begin = world.regions.actor_offsets.at(region);
    const Row end = world.regions.actor_offsets.at(region + 1);
    const double cpi = world.region_cpi(region);
    const double lrate = banks.loan_rate(bank);

    auto rec_p = [&](Row cid, double fb) -> double {
        if (cid == missing) return fb;
        Row rec = world.region_recipe(region, cid);
        Row pn = rec != missing ? world.dictionary_find(rec, "price") : missing;
        return (pn != missing && !world.source.is_null(pn)) ? std::max(0.01, world.source.numeric(pn)) : fb;
    };

    // Cache last-turn demand/supply ratio per commodity on this tile
    Row dem_log = world.attribute(tile, "demand_log");
    Row sup_log = world.attribute(tile, "supply_log");
    auto last_log_val = [&](Row log_node, Row cid) -> double {
        if (log_node == missing || world.source.is_null(log_node) || cid == missing) return -1.0;
        const std::string_view gname = world.commodity_name(cid);
        Row series = world.dictionary_find(world.resolve(log_node), gname);
        if (series == missing || world.source.is_null(series)) return -1.0;
        Row items = world.source.field(world.resolve(series), "items");
        if (items == missing || world.source.nodes[items].count == 0) return -1.0;
        Row last = world.source.child(items, world.source.nodes[items].count - 1);
        return world.source.is_null(last) ? -1.0 : std::max(0.0, world.source.numeric(last));
    };

    for (Row pos = begin; pos < end; ++pos) {
        const Row arow = world.regions.actor_roster[pos];
        if (!world.actors.alive[arow]) continue;
        if (world.has_actor_role(arow, CorporationRole)
                || world.has_actor_role(arow, GovernmentRole)
                || world.has_actor_role(arow, TraderRole)
                || world.has_actor_role(arow, LordRole)
                || world.actors.employers[arow] != missing
                || world.actors.company_owned[arow]) continue;
        const Row out_g = world.actors.outputs[arow];
        if (out_g == missing) continue;
        Row orec = world.region_recipe(region, out_g);
        if (orec == missing) continue;
        Row nin = world.dictionary_find(orec, "numInput");
        const double num_in = (nin != missing && !world.source.is_null(nin)) ? world.source.numeric(nin) : 0.0;
        if (num_in <= 0.0) {
            // Bare-handed loggers ("wood") & farmers ("food") can finance 1 replacement tool via
            // working-capital microloan when the efficiency gain easily repays the tool + interest.
            if (tool_durability::needs_tool_purchase(world, region, arow)) {
                const Row tools_id = world.commodity_id("tools");
                const double tools_p = rec_p(tools_id, 10.0);
                Row aobj = world.actors.objects[arow];
                const double cash_now = std::max(0.0, world.actors.cash[arow]);
                const double dep_now = banks.accessible_deposits(bank, aobj);
                const double need_cost = tools_p * 1.05;
                if (cash_now + dep_now < need_cost && tools_p > 0.0) {
                    const double out_p = rec_p(out_g, 1.0);
                    // 1 tool yields ~50 wood (~32 extra wood) or ~50 farming turns (~25 extra food)
                    const double expected_gain = (world.actor_output_name(arow) == "wood")
                        ? (32.0 * out_p) : (25.0 * out_p);
                    const double loan_need = std::round((need_cost - cash_now) * 100.0) / 100.0;
                    const double cur_debt = banks.loan_principal(aobj);
                    if (loan_need >= 0.25 && expected_gain > need_cost * (1.0 + lrate) * 1.25
                            && cur_debt + loan_need <= 2.5 * need_cost
                            && banks.lending_capacity(bank) >= loan_need) {
                        const double issued = banks.issue_loan(world, bank, aobj, loan_need, loan_need, turn, region);
                        if (issued > 0.0) {
                            evidence << "{\"turn\":" << turn << ",\"kind\":\"artisan_working_capital_loan\",\"actor_id\":"
                                     << world.actors.ids[arow] << ",\"amount\":" << issued
                                     << ",\"purpose\":\"tools\"}\n";
                        }
                    }
                }
            }
            continue;
        }
        Row in_n = world.dictionary_find(orec, "input");
        if (in_n == missing || world.source.is_null(in_n)) continue;
        Row in_r = world.resolve(in_n);
        Row in_name = world.source.nodes[in_r].tag == 's' ? in_r : world.source.field(in_r, "name");
        if (in_name == missing || world.source.is_null(in_name)) continue;
        const Row in_g = world.commodity_id(world.source.string(in_name));
        if (in_g == missing) continue;

        const Row ib = world.actors.inventory_offsets[arow];
        const Row ie = world.actors.inventory_offsets[arow + 1];
        const double have_in = (in_g < ie - ib) ? std::max(0.0, world.actors.inventory[ib + in_g]) : 0.0;
        if (have_in >= num_in) continue; // Already holds enough input

        const double in_p = rec_p(in_g, 1.0);
        const double in_cost = (num_in - have_in) * in_p * 1.05; // 5% auction clearing buffer
        Row aobj = world.actors.objects[arow];
        const double cash_now = std::max(0.0, world.actors.cash[arow]);
        const double dep_now = banks.accessible_deposits(bank, aobj);
        if (cash_now + dep_now >= in_cost) continue; // Can self-finance

        const double out_p = rec_p(out_g, 1.0);
        Row prn = world.dictionary_find(orec, "production");
        const double base_prod = (prn != missing && !world.source.is_null(prn)) ? std::max(0.1, world.source.numeric(prn)) : 1.0;
        const double mach = std::max(1.0, number(world, aobj, "machinery_level", 1.0)
            - number(world, aobj, "broken_machinery", 0.0));
        const double mach_mult = mach < 1.0 ? 0.5 : (1.0 + 0.4 * std::min(3.0, mach - 1.0));
        const double expected_rev = out_p * base_prod * mach_mult;
        const double loan_need = std::round((in_cost - cash_now) * 100.0) / 100.0;
        if (loan_need < 0.25) continue;

        const double expected_net_profit = expected_rev - in_cost * (1.0 + lrate);
        if (expected_net_profit <= std::max(0.10 * in_cost, 0.25 * cpi)) continue;

        // Require sufficient local demand (or high profit margin when demand log is empty)
        const double last_dem = last_log_val(dem_log, out_g);
        const double last_sup = last_log_val(sup_log, out_g);
        const bool demand_ok = (last_dem < 0.0)
            ? (expected_net_profit >= 0.25 * in_cost)
            : (last_dem >= 0.50 * std::max(1.0, last_sup) || expected_net_profit >= 0.35 * in_cost);
        if (!demand_ok) continue;

        const double cur_debt = banks.loan_principal(aobj);
        if (cur_debt + loan_need > 2.5 * expected_rev) continue;
        if (banks.lending_capacity(bank) < loan_need) continue;

        const double issued = banks.issue_loan(world, bank, aobj, loan_need, loan_need, turn, region);
        if (issued > 0.0) {
            evidence << "{\"turn\":" << turn << ",\"kind\":\"artisan_working_capital_loan\",\"actor_id\":"
                     << world.actors.ids[arow] << ",\"amount\":" << issued
                     << ",\"expected_profit\":" << std::round(expected_net_profit * 100.0) / 100.0 << "}\n";
        }
    }
}

} // namespace coc::corporate_governance
