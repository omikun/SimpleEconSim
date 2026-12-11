#include "mortality.hpp"
#include "graph_helpers.hpp"
#include "trade_routes.hpp"
#include "wage_claims.hpp"
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

namespace coc {
namespace {
struct Heir { Row actor; Row person; };
double number(const World& world, Row object, std::string_view name, double fallback = 0) {
    return graph_attr_number(world, object, name, fallback);
}
void append_inherited_wage_liability(World& world, Row firm, uint64_t worker_id,
                                     uint64_t heir_id, uint64_t turn, double amount) {
    Row liabilities = world.attribute(firm, "wage_liabilities");
    if (liabilities == missing || world.source.is_null(liabilities)) {
        liabilities = world.new_list({});
        world.set_attribute(firm, "wage_liabilities", liabilities);
    }
    Row items = world.source.field(world.resolve(liabilities), "items");
    Row row = world.new_dictionary();
    world.dictionary_put(row, "worker_id", world.source.add_integer(int64_t(heir_id)));
    world.dictionary_put(row, "turn", world.source.add_integer(int64_t(turn)));
    world.dictionary_put(row, "amount", world.source.add_number(amount));
    world.dictionary_put(row, "status", world.source.add_text("unpaid"));
    world.dictionary_put(row, "inherited_from", world.source.add_integer(int64_t(worker_id)));
    world.source.append_child(items, row);
    const uint32_t count = world.source.nodes[items].count;
    if (count > 500) {
        std::vector<Row> retained;
        retained.reserve(500);
        for (uint32_t i = count - 500; i < count; ++i) retained.push_back(world.source.child(items, i));
        world.source.replace_children(items, retained);
    }
}
void inherit_wage_claims(World& world, Row region, Row deceased, Row deceased_row,
                         const std::vector<Heir>& heirs, uint64_t turn) {
    const uint64_t worker_id = world.actors.ids[deceased_row];
    Row institutions = world.field(world.regions.objects[region], "_institutions");
    Row government = institutions == missing || world.source.is_null(institutions)
        ? missing : world.field(institutions, "gov");
    Row charity = institutions == missing || world.source.is_null(institutions)
        ? missing : world.field(institutions, "charity");
    Row government_agent = missing, charity_agent = missing;
    if (government != missing && !world.source.is_null(government)) {
        Row ref = world.field(world.resolve(government), "agent");
        if (ref != missing && !world.source.is_null(ref)) government_agent = world.resolve(ref);
    }
    if (charity != missing && !world.source.is_null(charity)) {
        Row ref = world.field(world.resolve(charity), "agent");
        if (ref != missing && !world.source.is_null(ref)) charity_agent = world.resolve(ref);
    }

    for (Row firm_row = 0; firm_row < world.actors.objects.size(); ++firm_row) {
        if (!world.has_actor_role(firm_row, CorporationRole)) continue;
        Row firm = world.actors.objects[firm_row];
        Row claims = world.attribute(firm, "wage_arrears_by_worker");
        if (claims == missing || world.source.is_null(claims)) continue;
        claims = world.resolve(claims);
        Row amount_cell = wage_claims::find_value(world, claims, worker_id);
        if (amount_cell == missing) continue;
        const double claim = std::max(0.0, world.source.numeric(amount_cell));
        if (claim <= 1e-9) continue;
        const uint64_t firm_id = world.actors.ids[firm_row];

        std::vector<std::pair<Row, double>> beneficiaries;
        if (!heirs.empty()) {
            const double share = claim / heirs.size();
            double assigned = 0;
            for (size_t i = 0; i < heirs.size(); ++i) {
                double amount = i + 1 == heirs.size() ? claim - assigned : share;
                assigned += amount;
                beneficiaries.emplace_back(heirs[i].person, amount);
            }
        } else if (government_agent != missing || charity_agent != missing) {
            double probate = 0;
            if (government_agent != missing) {
                Row rate = world.attribute(world.resolve(government), "probate_fee_rate");
                if (rate != missing && !world.source.is_null(rate))
                    probate = std::clamp(world.source.numeric(rate), 0.0, 1.0);
            }
            if (government_agent != missing && charity_agent != missing) {
                if (claim * probate > 1e-9) beneficiaries.emplace_back(government_agent, claim * probate);
                if (claim * (1.0 - probate) > 1e-9)
                    beneficiaries.emplace_back(charity_agent, claim * (1.0 - probate));
            } else beneficiaries.emplace_back(government_agent != missing ? government_agent : charity_agent, claim);
        }

        const bool write_off = beneficiaries.empty();
        for (const auto& [beneficiary, amount] : beneficiaries) {
            Row beneficiary_id_cell = world.field(beneficiary, "id");
            const uint64_t beneficiary_id = world.source.integer(beneficiary_id_cell);
            Row prior = wage_claims::find_value(world, claims, beneficiary_id);
            const double inherited = prior == missing ? 0 : world.source.numeric(prior);
            wage_claims::set_value(world, claims, beneficiary_id,
                             world.source.add_number(inherited + amount));
            Row claimants = wage_claims::ensure_map(world, firm, "wage_arrears_claimants");
            wage_claims::set_value(world, claimants, beneficiary_id, world.reference(beneficiary));
            wage_claims::set_creditor(world, beneficiary, firm_id, firm, true);
            wage_claims::reduce_details(world, firm, worker_id, amount, "inherited_amount");
            append_inherited_wage_liability(world, firm, worker_id, beneficiary_id, turn, amount);
        }
        wage_claims::set_value(world, claims, worker_id, missing, true);
        Row claimants = world.attribute(firm, "wage_arrears_claimants");
        if (claimants != missing && !world.source.is_null(claimants))
            wage_claims::set_value(world, world.resolve(claimants), worker_id, missing, true);
        wage_claims::set_creditor(world, deceased, firm_id, firm, false);
        if (write_off) {
            const double balance = std::max(0.0, number(world, firm, "wage_arrears_balance") - claim);
            world.set_attribute(firm, "wage_arrears_balance", world.source.add_number(balance));
            wage_claims::reduce_details(world, firm, worker_id, claim, "written_off_amount");
        }
    }
}
bool last_of_profession(World& world, Row region, Row actor_row, std::string_view output) {
    if (world.flag(world.actors.objects[actor_row], "is_trader")
            || output == "gov") return false;
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row row = world.regions.actor_roster[position];
        if (row == actor_row || !world.actors.alive[row]) continue;
        Row person = world.actors.objects[row];
        if (world.flag(person, "is_trader")) continue;
        if (world.actor_output_name(row) == output) return false;
    }
    return true;
}
uint32_t good_index(World& world, std::string_view name) {
    Row good = world.commodity_id(name);
    return good == missing ? UINT32_MAX : uint32_t(good);
}
void cleanup_dead_employment(World& world, Row actor) {
    Row object = world.actors.objects[actor];
    const Row employer_slot = world.employer_slot(object);
    if (employer_slot == missing) return;
    world.set_attribute(object, "employer", world.source.add_null());
}
void escheat_parked_goods(World& world, InstitutionFood& institutions, Row actor_row) {
    const Row actor = world.actors.objects[actor_row];
    const Row food = world.commodity_id("food");
    const Row wood = world.commodity_id("wood");
    const Row furniture = world.commodity_id("furniture");
    const auto parked = world.actors.parked_cargo[actor_row];
    for (const auto& cargo : parked) {
        if (cargo.region >= world.regions.objects.size()) continue;
        const Row tile = world.regions.objects[cargo.region];
        const Row institutions_object = world.field(tile, "_institutions");
        const Row government = institutions_object == missing || world.source.is_null(institutions_object)
            ? missing : world.field(institutions_object, "gov");
        Row government_agent = missing;
        Row government_row = missing;
        if (government != missing && !world.source.is_null(government)) {
            const Row agent_ref = world.field(world.resolve(government), "agent");
            if (agent_ref != missing && !world.source.is_null(agent_ref)) {
                government_agent = world.resolve(agent_ref);
                government_row = world.actor_row(government_agent);
            }
        }
        for (uint32_t good = 0; good < cargo.goods.size(); ++good) {
            const double amount = cargo.goods[good];
            if (amount <= 0 || government_row == missing) continue;
            if (good == food) {
                institutions.receive_government_food(world, cargo.region, amount);
            } else if (good == wood || good == furniture) {
                const uint32_t begin = world.actors.inventory_offsets[government_row];
                const uint32_t end = world.actors.inventory_offsets[government_row + 1];
                if (good < end - begin) {
                    const double updated = world.actors.inventory[begin + good] + amount;
                    world.actors.inventory[begin + good] = updated;
                    world.set_actor_inventory_graph_number(government_row, good, updated);
                }
            }
        }
    }
    world.clear_parked_inventory(actor);
    world.set_attribute(actor, "parked_foreign", world.new_dictionary());
}
void settle_wallet_estate(World& world, Row region, Row deceased_row,
                          const std::vector<Heir>& heirs) {
    const Row deceased = world.actors.objects[deceased_row];
    Row government_agent = missing;
    if (region < world.regions.objects.size()) {
        Row institutions = world.field(world.regions.objects[region], "_institutions");
        Row government = institutions == missing || world.source.is_null(institutions)
            ? missing : world.field(institutions, "gov");
        if (government != missing && !world.source.is_null(government)) {
            Row reference = world.field(world.resolve(government), "agent");
            if (reference != missing && !world.source.is_null(reference))
                government_agent = world.resolve(reference);
        }
    }
    const size_t currency_count = world.wallet_order_size(deceased_row);
    for (size_t i = 0; i < currency_count; ++i) {
        const Row currency = world.wallet_order_at(deceased_row, i);
        const double balance = world.wallet_balance_column(deceased, currency);
        if (balance <= 0) continue;
        const std::string& name = world.actors.wallet_currencies[currency];
        if (!heirs.empty()) {
            double remaining = balance;
            for (size_t j = 0; j < heirs.size(); ++j) {
                const double amount = j + 1 == heirs.size() ? remaining : balance / heirs.size();
                remaining -= amount;
                const Row heir = heirs[j].person;
                const Row heir_row = world.actor_row(heir);
                if (heir_row != missing) {
                    world.set_wallet_balance_column(heir, currency,
                        world.wallet_balance_column(heir, currency) + amount);
                } else {
                    Row wallets = world.attribute(heir, "wallets");
                    if (wallets == missing || world.source.is_null(wallets)) {
                        wallets = world.new_dictionary();
                        world.set_attribute(heir, "wallets", wallets);
                    }
                    Row prior = world.dictionary_find(wallets, name);
                    const double old = prior == missing || world.source.is_null(prior)
                        ? 0 : world.source.numeric(prior);
                    world.dictionary_put(wallets, name, world.source.add_number(old + amount));
                }
            }
        } else if (government_agent != missing) {
            const Row government_row = world.actor_row(government_agent);
            if (government_row != missing)
                world.set_wallet_balance_column(government_agent, currency,
                    world.wallet_balance_column(government_agent, currency) + balance);
            else {
                Row wallets = world.attribute(government_agent, "wallets");
                if (wallets == missing || world.source.is_null(wallets)) {
                    wallets = world.new_dictionary();
                    world.set_attribute(government_agent, "wallets", wallets);
                }
                Row prior = world.dictionary_find(wallets, name);
                const double old = prior == missing || world.source.is_null(prior)
                    ? 0 : world.source.numeric(prior);
                world.dictionary_put(wallets, name, world.source.add_number(old + balance));
            }
        }
        if (!heirs.empty() || government_agent != missing)
            world.set_wallet_balance_column(deceased, currency, 0);
    }
}
double settle_deposit_estate(World& world, BankSettlement& banks, Row region, Row deceased_row,
                             uint64_t turn, const std::vector<Heir>& heirs,
                             double* government_receipt) {
    const Row deceased = world.actors.objects[deceased_row];
    Row government = missing, government_agent = missing;
    Row charity = missing, charity_agent = missing;
    const Row institutions = world.field(world.regions.objects[region], "_institutions");
    if (institutions != missing && !world.source.is_null(institutions)) {
        government = world.field(institutions, "gov");
        charity = world.field(institutions, "charity");
        if (government != missing && !world.source.is_null(government)) {
            const Row ref = world.field(world.resolve(government), "agent");
            if (ref != missing && !world.source.is_null(ref)) government_agent = world.resolve(ref);
        }
        if (charity != missing && !world.source.is_null(charity)) {
            const Row ref = world.field(world.resolve(charity), "agent");
            if (ref != missing && !world.source.is_null(ref)) charity_agent = world.resolve(ref);
        }
    }

    double collected = 0;
    for (Row bank = 0; bank < world.bank_objects.size(); ++bank) {
        const double balance = banks.deposit_balance(bank, deceased);
        if (balance <= 0) continue;
        if (heirs.empty() && (government_agent != missing || charity_agent != missing)) {
            double probate = 0;
            if (government_agent != missing) {
                const Row rate = world.attribute(world.resolve(government), "probate_fee_rate");
                if (rate != missing && !world.source.is_null(rate))
                    probate = std::clamp(world.source.numeric(rate), 0.0, 1.0);
            }
            const double public_share = government_agent == missing ? 0
                : charity_agent == missing ? balance : balance * probate;
            const double charity_share = balance - public_share;
            if (public_share > 0) {
                banks.transfer_deposit(world, bank, deceased, government_agent, public_share,
                    {region, turn, "estate_deposit_probate"});
                if (government_receipt) *government_receipt += public_share;
            }
            if (charity_share > 0)
                banks.transfer_deposit(world, bank, deceased, charity_agent, charity_share,
                    {region, turn, "estate_deposit_charity"});
            continue;
        }
        collected += banks.withdraw(world, bank, deceased, balance,
            {region, turn, "estate_deposit_distribution"});
        const double remaining = banks.deposit_balance(bank, deceased);
        if (remaining <= 0) continue;
        if (!heirs.empty()) {
            double assigned = 0;
            for (size_t i = 0; i < heirs.size(); ++i) {
                const double share = i + 1 == heirs.size() ? remaining - assigned
                    : remaining / heirs.size();
                assigned += share;
                banks.transfer_deposit(world, bank, deceased, heirs[i].person, share,
                    {region, turn, "estate_deposit_inheritance"});
            }
        } else if (government_agent != missing || charity_agent != missing) {
            double probate = 0;
            if (government_agent != missing) {
                const Row rate = world.attribute(world.resolve(government), "probate_fee_rate");
                if (rate != missing && !world.source.is_null(rate))
                    probate = std::clamp(world.source.numeric(rate), 0.0, 1.0);
            }
            const double public_share = government_agent == missing ? 0
                : charity_agent == missing ? remaining : remaining * probate;
            const double charity_share = remaining - public_share;
            if (public_share > 0)
                banks.transfer_deposit(world, bank, deceased, government_agent, public_share,
                    {region, turn, "estate_deposit_probate"});
            if (charity_share > 0)
                banks.transfer_deposit(world, bank, deceased, charity_agent, charity_share,
                    {region, turn, "estate_deposit_charity"});
        }
    }
    return collected;
}
double settle_estate(World& world, BankSettlement& banks, InstitutionFood& institutions,
                     Row region, Row actor_row, uint64_t turn, RecordWriter* evidence = nullptr) {
    auto& source = world.source;
    Row deceased = world.actors.objects[actor_row];
    const Row bank = world.regions.banks[region];
    std::vector<Heir> heirs;
    std::deque<Row> pending;
    Row descendants = world.attribute(deceased, "descendants");
    auto append_descendants = [&](Row person) {
        Row list = world.attribute(person, "descendants");
        if (list == missing || source.is_null(list)) return;
        Row items = source.field(world.resolve(list), "items");
        for (uint32_t i = 0; i < source.nodes[items].count; ++i)
            pending.push_back(source.child(items, i));
    };
    if (descendants != missing && !source.is_null(descendants)) {
        Row items = source.field(world.resolve(descendants), "items");
        for (uint32_t i = 0; i < source.nodes[items].count; ++i)
            pending.push_back(source.child(items, i));
    }
    std::vector<uint64_t> seen;
    while (!pending.empty()) {
        Row reference = pending.front(); pending.pop_front();
        Row person = world.resolve(reference);
        Row id_cell = world.field(person, "id");
        uint64_t id = source.integer(id_cell);
        if (std::find(seen.begin(), seen.end(), id) != seen.end()) continue;
        seen.push_back(id);
        Row row = world.actor_row(person);
        bool indexed = row != missing;
        if (indexed && world.actors.alive[row]) heirs.push_back({row, person});
        // Births append to the graph during this turn, while the hot actor
        // columns are rebuilt at the next phase boundary. They remain valid
        // estate heirs even though they have no indexed actor row yet.
        if (!indexed) {
            Row alive = world.field(person, "alive");
            if (alive != missing && world.source.nodes[alive].tag == 't')
                heirs.push_back({missing, person});
        }
        append_descendants(person);
    }

    // Whale extended line of succession (under era1_2_tech_enabled):
    // Any wealthy operation (whale cash/deposits > 100*cpi, corp owner, or >2 acres farm)
    // with no direct descendants searches: (1) living siblings on tile, (2) same-profession
    // apprentice/protegee on tile. If still heirless, emits a whale_heirless_death red-flag warning.
    if (heirs.empty() && world.flag(world.regions.objects[region], "era1_2_tech_enabled")) {
        const double cpi = world.region_cpi(region);
        const double dep_bal = bank != missing ? banks.deposit_balance(bank, deceased) : 0.0;
        const double total_w = std::max(0.0, world.actors.cash[actor_row]) + dep_bal;
        double owned_farm_area = 0.0;
        const uint64_t dec_id = world.actors.ids[actor_row];
        for (Row fr : world.farms.region_rows[region]) {
            if (world.farms.operator_ids[fr] == dec_id) owned_farm_area += world.farms.area[fr];
        }
        const bool is_whale = (total_w > std::max(100.0, 100.0 * cpi))
            || (world.actors.company_owner_slots[actor_row] != missing)
            || (owned_farm_area > 2.0);
        if (is_whale) {
            const Row rbeg = world.regions.actor_offsets[region];
            const Row rend = world.regions.actor_offsets[region + 1];
            // 1. Living siblings sharing the same parent
            const Row par = world.actors.parent_slots[actor_row];
            if (par != missing) {
                for (Row pos = rbeg; pos < rend; ++pos) {
                    Row cand = world.regions.actor_roster[pos];
                    if (cand == actor_row || !world.actors.alive[cand]) continue;
                    if (world.has_actor_role(cand, CorporationRole) || world.has_actor_role(cand, GovernmentRole)) continue;
                    if (world.actors.parent_slots[cand] == par) {
                        heirs.push_back({cand, world.actors.objects[cand]});
                    }
                }
            }
            // 2. Chosen apprentice / protegee in the same profession on the same tile
            if (heirs.empty()) {
                const bool dec_trader = world.has_actor_role(actor_row, TraderRole);
                const Row dec_out = world.actors.outputs[actor_row];
                Row best_apprentice = missing;
                double best_score = -1.0;
                for (Row pos = rbeg; pos < rend; ++pos) {
                    Row cand = world.regions.actor_roster[pos];
                    if (cand == actor_row || !world.actors.alive[cand]) continue;
                    if (world.has_actor_role(cand, CorporationRole) || world.has_actor_role(cand, GovernmentRole)) continue;
                    if (world.has_actor_role(cand, NativeChildRole)
                            && double(turn) - world.actors.birth_round[cand] < 14.0) continue;
                    bool match = dec_trader ? world.has_actor_role(cand, TraderRole)
                        : (!world.has_actor_role(cand, TraderRole) && world.actors.outputs[cand] == dec_out);
                    if (!match) continue;
                    // Prefer an active adult with working experience (not already a mega-whale)
                    const double sc = 1.0 / (1.0 + std::max(0.0, world.actors.cash[cand]) / std::max(1.0, 20.0 * cpi));
                    if (best_apprentice == missing || sc > best_score) {
                        best_apprentice = cand;
                        best_score = sc;
                    }
                }
                if (best_apprentice != missing) {
                    heirs.push_back({best_apprentice, world.actors.objects[best_apprentice]});
                } else if (evidence != nullptr) {
                    *evidence << "{\"turn\":" << turn << ",\"kind\":\"whale_heirless_death\",\"actor_id\":"
                              << dec_id << ",\"region\":" << region << ",\"wealth\":" << total_w
                              << ",\"farm_area\":" << owned_farm_area << "}\n";
                }
            }
        }
    }

    const Row company_row = world.actors.company_owner_slots[actor_row];
    if (company_row != missing && company_row < world.actors.objects.size()) {
        Row company = world.actors.objects[company_row];
        Row successor = missing;
        double greatest_cash = -std::numeric_limits<double>::infinity();
        for (const auto& heir : heirs) {
            const double cash = heir.actor == missing ? number(world, heir.person, "cash")
                                                        : world.actors.cash[heir.actor];
            if (successor == missing || cash > greatest_cash) {
                successor = heir.person;
                greatest_cash = cash;
            }
        }
        if (successor == missing && world.actors.alive[company_row]
                && world.has_actor_role(company_row, CorporationRole)) {
            double earliest_hire = std::numeric_limits<double>::infinity();
            for (Row employee = 0; employee < world.actors.objects.size(); ++employee) {
                if (!world.actors.alive[employee] || world.employer_slot(world.actors.objects[employee]) != company_row)
                    continue;
                const double hired_at = number(world, world.actors.objects[employee], "hired_at", earliest_hire);
                if (successor == missing || hired_at < earliest_hire) {
                    successor = world.actors.objects[employee];
                    earliest_hire = hired_at;
                }
            }
        }
        world.set_attribute(deceased, "company_owned", source.add_null());
        world.actors.company_owned[actor_row] = 0;
        world.actors.company_owner_slots[actor_row] = missing;
        world.actors.actor_state_dirty[actor_row] |= 1;
        if (successor != missing) {
            Row successor_row = world.actor_row(successor);
            world.set_attribute(company, "owner", world.reference(successor));
            world.set_attribute(successor, "company_owned", world.reference(company));
            if (successor_row != missing) {
                world.actors.company_owned[successor_row] = 1;
                world.actors.company_owner_slots[successor_row] = company_row;
                world.actors.actor_state_dirty[successor_row] |= 1;
            }
        } else if (world.actors.alive[company_row]
                && world.has_actor_role(company_row, CorporationRole)) {
            const Row employee_begin = world.actors.employee_offsets[company_row];
            const Row employee_end = world.actors.employee_offsets[company_row + 1];
            for (Row i = employee_begin; i < employee_end; ++i) {
                Row employee = world.actors.employee_rows[i];
                world.set_attribute(world.actors.objects[employee], "employer", source.add_null());
                world.actors.employers[employee] = missing;
            }
            world.actors.employee_index_dirty = true;
            world.set_attribute(company, "owner", source.add_null());
            const Row comp_reg = world.actors.regions[company_row];
            if (world.flag(world.regions.objects[region], "era1_2_tech_enabled")
                    || (comp_reg < world.regions.objects.size()
                        && world.flag(world.regions.objects[comp_reg], "era1_2_tech_enabled"))) {
                world.set_attribute(company, "business_closed", source.add_boolean(true));
                world.actors.business_closed[company_row] = 1;
                world.set_attribute(company, "max_employees", source.add_integer(0));
            } else {
                world.set_attribute(company, "is_corporation", source.add_boolean(false));
                world.actors.role_flags[company_row] &= ~uint8_t(CorporationRole);
            }
            world.actors.actor_state_dirty[company_row] |= 1;
        }
    }

    if (bank == missing) {
        world.set_attribute(deceased, "is_homesteader", source.add_boolean(false));
        if (!heirs.empty()) {
            const double estate_cash = std::max(0.0, world.actors.cash[actor_row]);
            if (estate_cash > 0) {
                const double share = std::floor(estate_cash / heirs.size());
                const double remainder = estate_cash - share * heirs.size();
                for (size_t i = 0; i < heirs.size(); ++i) {
                    const auto& heir = heirs[i];
                    const double amount = share + (i == 0 ? remainder : 0);
                    if (heir.actor != missing) {
                        world.change_actor_cash(heir.actor, amount);
                    } else {
                        world.set_attribute(heir.person, "cash",
                            source.add_number(number(world, heir.person, "cash") + amount));
                    }
                }
                world.set_actor_cash(actor_row, 0);
            }
            settle_wallet_estate(world, region, actor_row, heirs);
        }
        Row estates = world.attribute(world.regions.objects[region], "unclaimed_estates");
        if (estates == missing || source.is_null(estates)) {
            estates = world.new_list({});
            world.set_attribute(world.regions.objects[region], "unclaimed_estates", estates);
        }
        Row items = source.field(world.resolve(estates), "items");
        source.append_child(items, world.reference(deceased));
        return 0;
    }

    inherit_wage_claims(world, region, deceased, actor_row, heirs, turn);
    escheat_parked_goods(world, institutions, actor_row);

    std::vector<Row> living_heirs;
    living_heirs.reserve(heirs.size());
    for (const auto& heir : heirs) living_heirs.push_back(world.reference(heir.person));
    banks.settle_estate_debt(world, world.regions.banks[region], deceased,
                             living_heirs, region, turn);

    double government_receipt = 0;
    double estate_cash = std::max(0.0, world.actors.cash[actor_row]);
    estate_cash += settle_deposit_estate(world, banks, region, actor_row, turn, heirs,
                                         &government_receipt);
    if (!heirs.empty()) {
        if (world.flag(world.regions.objects[region], "era1_2_tech_enabled")) {
            const double cpi = world.region_cpi(region);
            const double exemption = std::max(50.0, 50.0 * cpi);
            if (estate_cash > exemption) {
                Row inst = world.field(world.regions.objects[region], "_institutions");
                Row gov = (inst != missing && !source.is_null(inst)) ? world.field(inst, "gov") : missing;
                if (gov != missing && !source.is_null(gov)) {
                    Row gov_agent = world.resolve(world.field(world.resolve(gov), "agent"));
                    const double b1 = std::min(estate_cash, 5.0 * exemption) - exemption;
                    const double b2 = std::max(0.0, estate_cash - 5.0 * exemption);
                    const double estate_tax = std::min(estate_cash, std::round((b1 * 0.20 + b2 * 0.35) * 100.0) / 100.0);
                    if (estate_tax > 0.0) {
                        banks.change_cash(world, bank, gov_agent, estate_tax);
                        estate_cash -= estate_tax;
                        government_receipt += estate_tax;
                    }
                }
            }
        }
        const double share = std::floor(estate_cash / heirs.size());
        const double remainder = estate_cash - share * heirs.size();
        for (size_t i = 0; i < heirs.size(); ++i) {
            const auto& heir = heirs[i];
            double amount = share + (i == 0 ? remainder : 0);
            if (heir.actor != missing) {
                world.change_actor_cash(heir.actor, amount);
            } else {
                world.set_attribute(heir.person, "cash",
                    source.add_number(number(world, heir.person, "cash") + amount));
            }
        }
    } else {
        Row institution = world.field(world.regions.objects[region], "_institutions");
        Row government = world.field(institution, "gov");
        if (!source.is_null(government)) {
            Row gov_agent = world.resolve(world.field(world.resolve(government), "agent"));
            double probate = 0;
            Row rate = world.attribute(world.resolve(government), "probate_fee_rate");
            if (rate != missing && !source.is_null(rate)) probate = source.numeric(rate);
            double government_cash_receipt = estate_cash * std::clamp(probate, 0.0, 1.0);
            government_receipt += government_cash_receipt;
            Row charity = world.field(institution, "charity");
            if (source.is_null(charity)) {
                const double remainder = estate_cash * (1 - std::clamp(probate, 0.0, 1.0));
                government_cash_receipt += remainder;
                government_receipt += remainder;
            } else {
                banks.change_cash(world, bank, world.resolve(world.field(world.resolve(charity), "agent")),
                                  estate_cash * (1 - std::clamp(probate, 0.0, 1.0)));
            }
            // government_receipt also includes probate deposits already moved by
            // settle_deposit_estate; only the hand-cash share belongs in cash.
            banks.change_cash(world, bank, gov_agent, government_cash_receipt);
        }
        world.set_actor_cash(actor_row, 0);
        const uint32_t begin = world.actors.inventory_offsets[actor_row];
        const uint32_t end = world.actors.inventory_offsets[actor_row + 1];
        Row charity = world.field(institution, "charity");
        Row gov_agent = missing;
        if (!source.is_null(government))
            gov_agent = world.resolve(world.field(world.resolve(government), "agent"));
        Row gov_inventory = missing;
        Row gov_row = gov_agent == missing ? missing : world.actor_row(gov_agent);
        if (gov_row != missing) gov_inventory = world.actors.inventory_offsets[gov_row];
        const auto food = good_index(world, "food");
        for (uint32_t good = 0; good < end - begin; ++good) {
            double amount = world.actors.inventory[begin + good];
            if (amount > 0 && good == food && !source.is_null(charity))
                institutions.receive_charity_food(world, region, amount);
            else if (amount > 0 && gov_inventory != missing) {
                world.actors.inventory[gov_inventory + good] += amount;
                world.set_actor_inventory_graph_number(gov_row, good,
                    world.actors.inventory[gov_inventory + good]);
            }
            world.actors.inventory[begin + good] = 0;
            world.set_actor_inventory_graph_number(actor_row, good, 0);
        }
        settle_wallet_estate(world, region, actor_row, heirs);
        return government_receipt;
    }
    world.set_actor_cash(actor_row, 0);
    settle_wallet_estate(world, region, actor_row, heirs);

    const uint32_t begin = world.actors.inventory_offsets[actor_row];
    const uint32_t end = world.actors.inventory_offsets[actor_row + 1];
    for (uint32_t good = 0; good < end - begin; ++good) {
        double amount = world.actors.inventory[begin + good];
        if (amount <= 0) continue;
        if (!heirs.empty()) {
            std::vector<Heir> recipients;
            for (const auto& heir : heirs) {
                if (world.actor_output_for_object(heir.person) == good) recipients.push_back(heir);
            }
            if (recipients.empty()) {
                recipients = heirs;
            }
            const double share = std::floor(amount / recipients.size());
            const double remainder = amount - share * recipients.size();
            for (size_t i = 0; i < recipients.size(); ++i) {
                const auto& heir = recipients[i];
                double amount = share + (i == 0 ? remainder : 0);
                if (heir.actor != missing) {
                    const uint32_t cell = world.actors.inventory_offsets[heir.actor] + good;
                    world.actors.inventory[cell] += amount;
                    world.set_actor_inventory_graph_number(heir.actor, good,
                        world.actors.inventory[cell]);
                } else {
                    // A newborn can inherit before it is added to actor columns.
                    Row inventory = world.field(heir.person, "inventory");
                    Row items = world.source.field(world.resolve(inventory), "items");
                    std::vector<Row> values;
                    for (uint32_t j = 0; j < world.source.nodes[items].count; ++j)
                        values.push_back(world.source.child(items, j));
                    values[good] = source.add_number(source.numeric(values[good]) + amount);
                    source.replace_children(items, values);
                }
            }
        }
        world.actors.inventory[begin + good] = 0;
        world.set_actor_inventory_graph_number(actor_row, good, 0);
    }
    return 0;
}
}

Mortality::Mortality(World& state, RandomCache& random_cache, Nutrition& nutrition_state,
                     BankSettlement& settlement, Wealth& values, InstitutionFood& institution_food)
    : world(state), random(random_cache), nutrition(nutrition_state), banks(settlement), wealth(values),
      institutions(institution_food) {}

bool Mortality::attempt(Row region, Row actor_row, uint64_t turn,
                        double cost_of_living, size_t current_population,
                        double carrying_capacity, bool* died_of_starvation,
                        double* government_inheritance, TradeRoutes* trade_routes,
                        bool rng_audit, RecordWriter* evidence) {
    if (died_of_starvation) *died_of_starvation = false;
    if (government_inheritance) *government_inheritance = 0;
    if (!world.actors.alive[actor_row]) return false;
    Row object = world.actors.objects[actor_row];
    world.set_attribute(object, "died_of_starvation", world.source.add_boolean(false));

    const double deficit = std::max(0.0, nutrition.deficit(actor_row));
    const double baseline = std::max(1.0, nutrition.baseline_need(actor_row));
    const double reserve = std::max(0.0, nutrition.reserve(actor_row));
    double hazard = 0.0;
    if (world.flag(world.regions.objects[region], "era1_2_tech_enabled")) {
        // Realistic starvation biology: a single mild meal shortfall with healthy body energy
        // reserves drains energy and increments hungry_steps, but does NOT cause instant death.
        // Starvation hazard only activates when reserves are depleted (<2500 kcal) OR after
        // sustained severe multi-turn hunger (hungry_steps >= 3 and deficit >= 50% of need).
        const bool severe_starving = (deficit > 0.0)
            && (reserve < 2500.0 || (world.actors.hungry_steps[actor_row] >= 3 && deficit / baseline >= 0.50));
        if (severe_starving) {
            hazard = std::min(.8, (1.0 - std::exp(-.7 * deficit / baseline))
                                      * std::exp(-reserve / 1500.0));
        }
    } else {
        hazard = std::min(.8, (1.0 - std::exp(-.7 * deficit / baseline))
                                  * std::exp(-reserve / 5000.0));
    }
    const double starvation_draw = hazard > 0 ? random.uniform() : 1.0;
    std::vector<double> audit_draws;
    if (hazard > 0) audit_draws.push_back(starvation_draw);
    auto write_rng_audit = [&] {
        if (!rng_audit || !evidence) return;
        *evidence << "{\"turn\":" << turn << ",\"kind\":\"mortality_rng_audit\",\"region\":"
                  << region << ",\"actor_id\":" << world.actors.ids[actor_row]
                  << ",\"hazard\":" << hazard << ",\"need\":" << baseline
                  << ",\"deficit\":" << deficit << ",\"reserve\":" << reserve
                  << ",\"draws\":[";
        for (size_t index = 0; index < audit_draws.size(); ++index) {
            if (index) *evidence << ',';
            *evidence << audit_draws[index];
        }
        *evidence << "],\"cache_cursor\":" << random.cursor_index() << "}\n";
    };
    const bool starved = hazard > 0 && starvation_draw < hazard;
    bool died = starved;
    bool disease_attributed = false;

    if (!starved) {
        static constexpr double age_risk[] = {.0002, .0003, .0007, .0013, .0025,
                                               .006, .013, .027, .06, .13};
        const double age = std::max(0.0, double(turn) - world.actors.birth_round[actor_row]);
        const size_t band = std::min<size_t>(size_t(age / 15.0), std::size(age_risk) - 1);
        double probability = age_risk[band];
        Row institution = world.field(world.regions.objects[region], "_institutions");
        Row government = world.field(institution, "gov");
        if (!world.source.is_null(government))
            probability *= std::max(0.0, number(world, world.resolve(government), "mortality_multiplier", 1.0));

        const double wealth_value = wealth.value(world, banks, actor_row);
        if (age < 105 && probability > 0 && wealth_value > cost_of_living) {
            const double age_weight = std::max(0.0, 1.0 - std::pow(age / 105.0, 6.0));
            double wealth_factor = std::clamp(std::pow(cost_of_living / std::max(.01, wealth_value), 2.0), .01, 1.0);
            Row parent_wealth = world.attribute(object, "_birth_parent_wealth");
            const double protection_until = number(world, object, "_birth_protection_until");
            if (parent_wealth != missing && !world.source.is_null(parent_wealth)
                    && double(turn) < protection_until) {
                const double inherited_factor = std::clamp(
                    std::pow(cost_of_living / std::max(.01, world.source.numeric(parent_wealth)), 2.0), .01, 1.0);
                const double fade = std::clamp((protection_until - double(turn)) / 25.0, 0.0, 1.0);
                wealth_factor = wealth_factor * (1.0 - fade) + inherited_factor * fade;
            }
            probability *= 1.0 - (1.0 - wealth_factor) * age_weight;
        }
        const double threshold = carrying_capacity * .85;
        if (current_population > threshold) {
            const double overage = current_population - threshold;
            probability *= 1.0 + (overage / (carrying_capacity * .15)) * 4.0;
        }
        const double attrition = std::max(0.0, world.actors.health_attrition[actor_row]);
        if (attrition > 0) probability *= 1.0 + std::min(3.0, attrition * 1.5);
        const double probability_without_disease = probability;
        bool disease_adjusted = false;
        if (world.disease_enabled) {
            Row diseases = world.attribute(object, "diseases");
            if (diseases != missing && !world.source.is_null(diseases)) {
                Row items = world.source.field(world.resolve(diseases), "items");
                bool pestilence = false;
                for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
                    Row disease = world.source.child(items, i);
                    if (world.source.string(disease) == "pestilence") pestilence = true;
                }
                if (pestilence) {
                    probability = std::max(probability, std::min(.65, .35 *
                        (1.0 + .35 * world.actors.hungry_steps[actor_row])));
                    disease_adjusted = probability > probability_without_disease;
                } else {
                    probability *= 1.0 + std::min(4.0, .45 * world.source.nodes[items].count);
                    disease_adjusted = probability > probability_without_disease;
                }
            }
        }

        if (last_of_profession(world, region, actor_row,
                               world.actor_output_name(actor_row))) {
            write_rng_audit();
            return false;
        }
        const double death_draw = random.uniform();
        audit_draws.push_back(death_draw);
        died = death_draw <= probability;
        disease_attributed = died && disease_adjusted && death_draw > probability_without_disease;
    }

    write_rng_audit();
    last_death_disease = false;
    if (!died) return false;
    last_death_disease = disease_attributed;
    world.actors.alive[actor_row] = false;
    world.set_attribute(object, "alive", world.source.add_boolean(false));
    const std::string_view cause = starved ? "starvation"
        : disease_attributed ? "disease" : "age_or_health";
    Row region_object = world.regions.objects[region];
    pending_deaths.push_back({object, std::string(cause), turn, world.regions.names[region]});
    Row cause_counts = world.attribute(region_object, "deaths_by_cause_this_turn");
    if (cause_counts == missing || world.source.is_null(cause_counts)) {
        cause_counts = world.new_dictionary();
        world.set_attribute(region_object, "deaths_by_cause_this_turn", cause_counts);
    }
    Row previous_count = world.dictionary_find(cause_counts, cause);
    const int64_t count = previous_count == missing ? 1 : world.source.integer(previous_count) + 1;
    world.dictionary_put(cause_counts, cause, world.source.add_integer(count));
    world.actor_roster_dirty = true;
    if (starved) {
        world.set_attribute(object, "died_of_starvation", world.source.add_boolean(true));
        if (died_of_starvation) *died_of_starvation = true;
    }
    cleanup_dead_employment(world, actor_row);
    // A bankless estate stays physically attached to its former owner. Python
    // returns from handle_death before route reclamation in that case.
    if (trade_routes && world.regions.banks[region] != missing)
        trade_routes->reclaim_actor_cargo(object);
    double receipt = settle_estate(world, banks, institutions, region, actor_row, turn, evidence);
    if (world.regions.banks[region] != missing) banks.forget_depositor(world, object);
    if (government_inheritance) *government_inheritance = receipt;
    return true;
}
void Mortality::save(World& state) {
    for (const auto& record : pending_deaths) {
        state.set_attribute(record.object, "death_cause", state.source.add_text(record.cause));
        state.set_attribute(record.object, "death_recorded_turn", state.source.add_integer(int64_t(record.turn)));
        if (!record.region_name.empty())
            state.set_attribute(record.object, "death_region", state.source.add_text(record.region_name));
    }
    pending_deaths.clear();
}
}
