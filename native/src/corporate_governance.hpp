#pragma once
#include "bank_settlement.hpp"
#include "core_histories.hpp"
#include "funds.hpp"
#include "ordering.hpp"
#include "reproduction.hpp"
#include "trace_writer.hpp"
#include "world.hpp"

namespace coc::corporate_governance {

// Tech- and institution-driven Coasean organizational span of control (L_span).
// Replaces hardcoded max_employees caps with natural managerial/tech scaling.
double span_of_control(const World& world, Row region);

// Smooth marginal efficiency multiplier for the (current_workers + 1)-th worker,
// combining Coasean span-of-control drag and Cobb-Douglas capital crowding.
double org_marginal_efficiency(size_t current_workers, double machinery_level, double base_span);

// Natural scale-invariant desired headcount bounded by MRPL >= wage,
// working-capital/credit funding, machinery crowding, Coasean span of control,
// and the city's living adult labor pool (no arbitrary hardcoded ceiling).
size_t desired_headcount(const World& world, Row region, Row firm_row,
                         double wage, double base_mrpl, double liquid_funding,
                         size_t city_adults);

// Dissolves idle 0-employee shells, executes 3-component deposit-aware M&A
// buyouts, and enforces materiality + conduct-based Standard-Oil antitrust
// spin-offs (with no hardcoded employee count cutoff).
void step_corporate_ma_and_antitrust(World& world, BankSettlement& banks, Funds& funds,
                                     ActorOrder& order, Reproduction& reproduction,
                                     Row region, uint64_t turn, RecordWriter& evidence);

// Issues working-capital microloans to solo input-dependent artisans when
// expected output revenue comfortably covers input cost + loan interest
// and local demand is sufficient (prevents cash-trap starvation spirals).
void issue_artisan_working_capital_loans(World& world, BankSettlement& banks,
                                         Row region, uint64_t turn, RecordWriter& evidence);

// Runs internal upstream production (e.g. iron_ore -> iron inside a tools corp)
// for vertically integrated firms before their main downstream stage.
// Returns the number of worker slots consumed by upstream divisions (100% labor-conserving).
size_t produce_vertical_inputs(World& world, CoreHistories& histories, Row region,
                               Row firm_row, size_t available_workers,
                               uint64_t turn, RecordWriter& evidence);

// True if a vertically integrated corporation produces `good` internally at lower
// marginal unit cost than `market_price` (make-or-buy preference over open market).
bool prefers_internal_production(const World& world, Row region, Row firm_row,
                                 std::string_view good, double market_price);

} // namespace coc::corporate_governance
