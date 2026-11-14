# Economic decision architecture review

Date: 2026-11-12. Status: implemented and evaluated (updated 2026-11-13).
Branch: `feature/unified-economic-decisions`, based on main
`d2e7001`. Main contains one squash of `feature/elite-operator-runner`; the
original branch and its individual commits remain intact at `f3397ec`.

## Decision

Replace competing economic policies with shared forecasts, financing assessment
and explicit ownership of commitments. Keep the existing bank, auction, labor
contracts, rights, accounting and central configuration. Do not add a new bank,
market, general-purpose rule engine or a separate flag for each repair.

Cash shortage is a **funding requirement**, not proof that a production path is
unreachable. Actors may finance a path under the bank's profitability or
temporary-loss rule. Existing debt must enter the repayment forecast, rather
than exclude the actor from planning. Legitimate bank capacity, legal rights,
physical supply and timing constraints still apply. The search's computation
limit remains a separate, bounded resource.

The underlying problem is mostly duplicated **policy authority**, not excessive
use of small helpers. Splitting a long function preserved several conflicting
decisions; making every helper generic would preserve those conflicts too.
Some long functions also contain settlement and trace evidence, which must not
be discarded merely to reduce line counts.

## Evidence and limits

The [100-turn paired audit](reports/elite_100_turn_20261112/README.md) contains
the observed failure cases. Of 2,902 search-integration requests, only one
expanded states; its result was overridden by a hold rule. No production chain
executed. Thus the run does **not** establish that bounded planning is worse
than ordinary decisions: it primarily tests an ineffective integration. Nor
does it prove the candidate that was overridden would have made a profit.

The firm-1768 example paid wages without producing after declining inputs;
firm 1554 sold its productive wood; owners repeatedly funded companies that
remained unstaffed. These justify reviewing coordination, counterpart demand
and investment economics together. They do not justify disabling borrowing or
creating a special case for either firm, region, seed or commodity.

This is a static architecture review informed by that one campaign. It is not
a fresh multi-seed performance experiment or a proof of every policy defect.
Existing actor statements explicitly mark operating results incomplete; no
cash/debt-only measure in this review is treated as audited net worth.

## Current decision map

Counts below are physical source lines, including comments, execution and
tracing, measured at `d2e7001`. The nine groups contain 42 files / 12,968 lines;
they are a focused economic inventory, not the entire repository size.

| Responsibility | Current files / entry points | Files / lines | Recommendation |
| --- | --- | ---: | --- |
| Elite priority and actions | `capitalist_planner`; `elite_activation`, `elite_decision`, `elite_operator_runner`, `elite_luxury`, `elite_voyage`, `elite_legislation`, `elite_transformation`, `elite_machinery`, `elite_supply`, `elite_investment`, `elite_liquidation`, `elite_cash` in `economy/` | 13 / 1,710 | Retain role-specific choices; replace cash gates, incompatible economic comparisons and hidden priority overrides. |
| Bounded production planning | `elite_planning_state`, `elite_planning_projection`, `elite_plan_search`, `elite_plan_execution`, `elite_plan_hold`, `elite_plan_orders`, `elite_plan_receipts` | 7 / 615 | Keep pure search and observed execution; consolidate feasibility and replace holds with evaluated alternatives. |
| Labor and livelihoods | `micro/region_labor`, `labor_choice`, `career_transitions`, `livelihood_viability`, `work_allocation`; `economy/labor_mobility`; `agents/demographics_career` | 7 / 1,578 | Reuse common career commit/departure ledger; use the same funded payroll and production outlook as firms. |
| Orders, payouts and taxes | `micro/region_market`, `region_finance` | 2 / 3,863 | Separate policy from settlement, keeping existing auction and payment writers authoritative. |
| Credit and banking | `economy/econsim_trade_money`, `credit_policy` | 2 / 1,430 | Extend existing assessment and `Bank.available_credit`; share calculations with `Bank.Borrow`. |
| National policy | `macro/ai_nation`, `production_policy`, `banking_policy` | 3 / 1,822 | Share economic facts and costs; retain sovereign objectives and public-program authorization. |
| Household consumption | `agents/demographics_consumption`, `economy/conspicuous_consumption` | 2 / 549 | Share necessities, obligations and attainable spending; retain nutrition and consumption preferences. |
| Operator ontology and estate allocation | `economy/transformation_graph`, `portfolio_optimizer` | 2 / 1,195 | Keep physical/legal operator metadata; investigate unused allocation path before retaining another valuation policy. |
| Shared arithmetic and transforms | `economy/operator_valuation`, `production_math`, `market_math`, `inventory_transform` | 4 / 206 | Reuse and extend these; avoid another parallel production or valuation implementation. |

Related decision owners reviewed for integration boundaries:

| Area | Entry points / ownership | Treatment |
| --- | --- | --- |
| Private technology | `technology_adoption.adoption_candidates`, `available_funding`, `commission_private_adoption` | Already separates forecast and construction. Reuse it, replacing copied credit capacity and disconnected reserves. |
| Supply negotiations | `supply_strategy.score_options`; `supply_proposals.propose`, `reservation`, settlement; `crop_credit`; `supply_rights`; `market_concessions` | Keep counterpart consent, plot/water rights and contracts. Replace separate cash-runway and saleability forecasts. |
| Regional and overseas trade | `meso/region_logistics.repoint_traders`, `post_exports_to_route`, `exit_trader`; `triangular_trade.can_charter_voyage`, `charter_voyage`; circuit discovery | Share funded demand, FX, freight and credit facts; retain route arrival and settlement models. Trader exit also has direct-buyer liquidation logic to review. |
| Food/public support | `food_outlook.snapshot`, `food_security.enact_nation_food_response`, `production_needs.needs`, `meso/food_logistics` | Reuse seasonal crop/access forecasts, program escrow and shipments. Food access and national shortage are distinct. |
| Collective bargaining | `agents/collective_action._offer`; `micro/labor_resistance` | `_offer` already calls `Bank.available_credit`; extend its outlook without bypassing worker consent or actual payroll review. |
| Politics and social responses | `macro/election`, `coup`, `ai_nation`; `agents/unrest`, `popular_resistance`; `micro/pollution_response`; scenario rivalry policies | Keep political utility, rights, uncertainty and authored scenario behavior distinct. Share applicable funding/cost observations rather than impose a corporate profit objective. |
| Orchestration | `core/sim_engine`; `micro/region/{opening,production,society,health,closeout}_phase`; scenario `CapitalismModule` | Review ownership and repeat invocation, preserving real phase order and scenario contracts. |

Largest relevant functions: `region_market.trade` 868 lines,
`clear_discriminatory` 571; `transformation_graph.initialize_default_transformation_ontology`
749; `region_finance.collect_tax` 415; `ai_nation.decide_turn` 394;
`career_transitions.step_careers` 159. These include settlement, metadata and
trace code; they are not 868/749/415 lines of pure AI policy.

## Actual turn and credit contracts

Opening runs ordinary labor funding/incorporation/wage quotes, then elite
actions, the shared career pass and work allocation. Production phase prepares
public advances, clears business/input markets, allocates work, produces,
settles crop claims, dispatches exports, pays wages/arrears, distributes owner
payments, settles named obligations and runs the post-payroll food market.
Forecasts must follow these boundaries. Current production cannot fund an
earlier input purchase unless an actual advance or loan supplies liquidity.

At the review baseline, `economy/credit_policy.py` permitted positive **recent**
operating results (three-account average), or 20 distinct turns with actual
borrowing under nonpositive/unknown results. Several loans in one turn counted
once; a positive trailing result reset the counter. Idle loss turns did not
consume it.
`Bank.available_credit()` and `Bank.Borrow()` both consult this policy, but
repeat the bank-capacity formula. Sovereigns have a separate eligibility rule.

The requested expected-profit rule was missing from that backward-looking
assessment. The implementation adds plan-backed expected profitability to the same bank-owned
assessment, so both its quote and actual lending agree. A borrower cannot
approve itself merely by asserting that a plan will be profitable. Forecasts
must derive from recipes, work, actual contracts or reachable funded demand,
costs and debt terms; missing evidence is unknown, not positive profit.

The user clarified the allowance on 2026-11-13: **consecutive unprofitable
turns**, including turns without borrowing. Sealed current-turn results now
advance/reset an idempotent clock. Expected profit permits credit without
resetting actual losses. Legacy saves seed the new clock from the retained old
counter; unavailable earlier account history cannot be reconstructed. The actor
records clock version 2 once a new account seals.

## Conflicts to remove

1. **Cash-only planning versus credit.** `_production_parameters` rejects any
   nonempty loan list, snapshots omit deposits, `input_bid` cancels on loans,
   and `region_market.borrow_inputs` skips active plans. Those restrictions
   contradict legitimate working credit. Replace them with a funding schedule
   and current debt service, including paid versus outstanding loans.
2. **Hiring versus payroll.** `labor_choice.evaluate_offer` requires current
   cash for the enlarged payroll plus one input batch. Payroll later withdraws
   deposits and borrows. `independent_return` also has cash-only input/setup
   gates. Use shared attainable funding; retain actual vacancies, rights,
   profession floors and commitment rechecks.
3. **Unused search allocation.** `prepare_turn` preallocates 200 states per
   alive corporate record, including closed, unsupported and not-due firms;
   rejection does not return the allowance. `search_firm` tests allocation
   before eligibility. Queue due eligible requests, charge actual expansions,
   return unused slices and preserve deterministic fairness across cadence.
4. **Search versus hold.** `review_plan` computes `hold_reason` after search
   and lets it override a valid candidate. The hold compares one-period gross
   contribution against capacity-wide material costs. Represent wait, buy,
   reduced work and pause as alternatives under the same horizon/costs.
5. **Pause versus employment.** Zero input demand does not cancel wages or
   release workers. Owner expansion and hiring can undo a pause later in the
   same opening. The firm's approved workforce/input/capacity commitments
   must agree; employment changes still use labor agreements and the career
   ledger, rather than changing lists from inside the search.
6. **Investment versus realized bottlenecks.** `scan_sectors` has a separate
   gross-margin calculation and a 0.05 supply penalty; `expand_company` injects
   up to 50, increases wages and raises headcount without checking a measured
   bottleneck. Ordinary `region_labor.incorporate` has different cash, wage,
   equity and loan rules. Share founding/expansion economics and one commit
   path, with explicit owner/company budgets and entity lifecycle checks.
7. **Technology versus bank approval.** `technology_adoption.credit_terms`
   copies capacity without borrower eligibility, unlike bargaining's existing
   `available_credit` call. `commission_private_adoption` can withdraw deposits
   before a denied/partial loan. A pure quote must model withdrawal's capacity
   effect; commitment must explicitly handle remaining liquid funds and any
   debt if terms change, without treating partial funding as a completed action.
8. **Liquidation versus demand/reservations.** `elite_liquidation.first_buyer`
   selects a live wallet, not an interested buyer; liquidation can sell needed
   productive inputs. Trader-exit disposal has a related direct-buyer path.
   Submit ordinary offers against available surplus and observe real fills.
   Preserve explicit estate/exit transfers where ownership law requires them.
9. **Supply alternatives versus ordinary production.** `supply_strategy`
   independently guesses saleability, delivery, finance cost and cash runway.
   Keep real acceptance/default risk, but share production/demand/cost facts
   and compare spot, contract and pause alternatives consistently.
10. **Payouts versus commitments.** `distribute_profits` uses cash/deposit
    deltas for retained earnings, while owner financing and loans also move
    cash. Reconcile the source of these deltas against account events before
    calling them profit. Share obligation/reserve schedules with investments
    and payroll; principal/equity inflows are financing, not operating income.
11. **Role/ordering versus authority.** Elite stages stop at the first action:
    luxury, voyages/politics, lord transforms, machinery, supply, frontier,
    investment/liquidation. This is not a global economic optimum. Make
    obligations and competing use of the same resources explicit, retaining
    role preferences instead of assigning incomparable prestige/power/profit
    scores to one arbitrary scalar. A lord/corporation hybrid remains one
    balance sheet with several rights/objectives.
    `TransformationOperator.can_agent_execute` also mixes rights/physical
    prerequisites with immediate cash and inventory tests, while operator
    stages add their own cash thresholds. Separate **can execute now** from
    **can become executable through funded prerequisites**. The bounded search
    currently uses purchase/phase transitions, not the operator graph; keeping
    that registry does not make it a generic graph planner. New operator
    families need explicit pure effects/timing before search may use them;
    arbitrary `on_execute` callbacks must never run while exploring candidates.
12. **Legacy code versus real callers.** Career entry points now delegate to
    the once-per-turn scheduler; do not introduce a second hiring pass.
    `learned_switch_choice`, `endangered_professions` and apprenticeship subsidy
    helpers have no production call sites beyond compatibility imports/aliases.
    `build_employer_cache` still runs before demographics but its former hiring
    consumer ignores that cache. `EstatePortfolioOptimizer` is exported and
    constructed in the scenario module, but its allocation methods have no
    production call sites found. Remove dead work/exports only after checking
    tests, dynamic consumers and checkpoint compatibility; construction alone
    is not proof the allocation policy is used.

## Target responsibilities

Use a small set of explicit records and functions in the existing modules;
module names below describe ownership, not a requirement to create new files.

1. **Observe:** extend `elite_planning_state` and existing domain snapshots
   with current cash/deposits, outstanding debt/interest schedule, payroll and
   arrears, named dues, input/output stock, work, rights, market observations,
   currency and commitments. Store provenance/completeness, not live mutable
   objects in a search node. Reuse crop/food forecasts for seasonal production.
2. **Propose:** role policies enumerate ordinary production, wait, reduced work,
   pause, funding, surplus sale and investment alternatives. Candidate
   generation can include a funding deficit; it must not discard a business
   opportunity merely because current cash is small.
3. **Project and fund:** reuse production/market arithmetic and extend
   `credit_policy` / bank quoting to assess a dated funding schedule. Simulate
   deposits, withdrawal-induced bank capacity changes, loans, repayment and
   the loss allowance without issuing real loans. Assess expected profit
   after operating costs and interest, excluding principal/equity flows.
   Model existing debt; cap every loan by available bank capacity. Quote and
   execution must share the same eligibility/capacity calculation.
4. **Compare:** compare executable alternatives and ordinary policy at the same
   phase boundary and horizon, using the same financing rules. Report expected
   operating result, liquidity gaps, debt service, inventory/terminal value and
   uncertainty separately. New loan cash is offset by debt, never a score gain.
   Distinguish unsupported, physically impossible, funding denied, no improvement
   and computation limit; a timeout is not an economic rejection.
5. **Commit:** retain one `_active_plans` owner for the firm's instructions.
   Verify bank terms, counterpart consent, resources and worker availability
   against live state, then use existing bank, auction and labor writers. An
   owner offers financing to the company; it cannot concurrently overwrite the
   company's staffing/inputs. Quotes do not reserve bank capacity for every
   borrower. Requote after earlier commitments consume capacity; explicit
   replan/failure and partial-loan handling are required. Avoid issuing credit
   for every hypothetical candidate or reserving the same funds twice.
6. **Observe execution/replan:** existing receipts advance the one plan from
   actual fills, work, wages and sales. Changed funding causes reassessment,
   not automatic cancellation solely because a loan exists. Persist committed
   terms, debt/counter state, progress and deterministic scheduling; forecasts
   stay distinct from posted accounts.

Career departure limits, consent, statutory wages/hours, title/water rights,
nutrition and one worker's available time remain real constraints. Bank approval
permits an action but does not force a household to borrow for luxuries or a
firm to expand. Different role objectives and prudent risk preferences remain
legitimate; duplicate cash-solvency formulas do not.

Reuse `core/world_config.py` and its existing `ElitePlanningConfig` off/shadow/
active modes plus relevant gameplay flags. Put configurable credit/decision
parameters there through the existing configuration/checkpoint path as needed,
with a single source for the 20-turn limit. Do not create another flags registry
or leave copied literal `20` values in lending traces. Financial counters are
actor state, not configuration, and computation allowances are not loan budgets.

## Ordered migration and deletion gates

Each row is a separate, reviewable implementation commit with its associated
tests. Do not add a second policy beside the old one indefinitely.

| Step | Change | Code/rules retired | Acceptance |
| --- | --- | --- | --- |
| 1 | Specify and implement one bank credit quote/admission contract, including expected profitability and the clarified grace clock; use it from both quote and lending. | Duplicate capacity arithmetic and literal credit limits; ambiguous loss-counter semantics. | Quote/execution parity, positive forecast despite recent losses, grace boundary/reset, unknown evidence, existing debt, frozen bank and partial capacity. |
| 2 | Make pure projections financing-aware, with dated obligations and balance-sheet scoring. | Blanket loan exclusions, cash-only state and artificial unfunded baseline comparison. | Low-cash profitable borrower remains reachable; loan proceeds cannot improve net assets; repayments/interest/deposits and auction phase ordering match settlement. |
| 3 | Repair eligibility, due-request scheduling and actual-work accounting. | Upfront allocations to every corporate record and discarded capacity. | Closed/unsupported/not-due actors consume no search expansions; deterministic bounded fairness under five-turn cadence and checkpoint continuation. |
| 4 | Compare input/work/wait/pause alternatives together; one commitment owner. | Post-search `hold_reason` vetoes and uncoordinated input holds. | Rejecting inputs never silently assumes payroll disappears; partial fills and best-known bounded results remain coherent. |
| 5 | Route input funding, payroll and funded vacancies through the shared schedule. | Active-plan borrowing suppression, loan-triggered cancellation, hiring/independent-trade cash-only funding tests and copied reserves. | Hiring and work are funded through deposits/approved credit; no capacity or payroll double counting; real rechecks preserve profession floor/worker rights. |
| 6 | Consolidate surplus offers and exit-sale demand. | Forced-wallet inventory sales and contradictory input disposal. | No unwilling buyer is debited; reserved inputs retained unless the approved alternative disposes of them; only actual market fills produce revenue. |
| 7 | Unify incorporation, expansion, technology and owner funding economics. | Automatic cash injection/headcount increases, parallel startup writers and technology capacity formula. | Select a measured bottleneck with reachable labor/input/demand and financing; denied/partial funding leaves explicit valid state; transfers never counted as profit. |
| 8 | Migrate supply contracts, trade and estate alternatives to shared facts and costs. | Copied runway/saleability/finance heuristics where replaced; unused allocation engine if confirmed. | Consent and rights survive; route/crop timing, FX and default risk are explicit; no fictional immediate local sales. |
| 9 | Align household/public/political callers and remove dead adapters/work. | Obsolete career weighting/subsidy/cache work and duplicate policy owners after caller migration. | Household nutrition, seasonal production, departure budgets, public authorization and sovereign policy remain intact; no duplicate scenario/main-loop execution. |
| 10 | Consolidate traces/configuration and run release validation. | Superseded helper modules, compatibility aliases proven unused and old policy gates; do not drop accounting events. | Default-off/shadow observational parity, saved-state recovery and behavioral evidence below. |

Do not hold steps 1–7 hostage to rewriting diplomacy or social dynamics. The
broader map establishes integration boundaries; migrate shared economic facts
there when the core contract works. Splitting market clearing, taxes or national
strategy into smaller responsibility-based functions can follow their owner
migration; a mechanical file split alone is not a decision-quality fix.

## Validation and enablement

Retain the [twenty-case economic review](reports/elite_planner_acceptance/README.md)
as historical evidence. Add 20 complete-turn financing/coordination decisions:
four profitable credit-funded input cases, four temporary-loss boundary cases,
four deposits/existing-debt/timing cases, four coordinated work/wait/pause cases,
and four market-demand/investment cases. Include genuine refusals and losses;
do not manufacture twenty wins. Assert reached search, selected action, executed
funding, actual receipts/payroll/output, debt and end-of-turn assets separately.

Run focused credit, projection, labor, market, technology, supply, accounting and
checkpoint suites per migration. For release, compare active/off/shadow from
identical starts over 100 turns across multiple seeds, with normal defaults and
the authored labor/supply scenarios. Record actual expansions and coverage,
operating/closed/seasonal company status, work and payroll (cash/scrip/arrears),
input fills/output/sales, debt service/defaults, owner transfers, household food
access/deaths, and forecast error. Keep currencies separate and reconcile
financing versus income. Record death causes before attributing mortality to AI.

The experiment stays off by default until search actually executes financed
choices and the complete-turn evidence supports enabling it. Do not accept
passing unit tests or twenty hand-picked profitable forecasts as proof that the
whole economy makes good decisions.

## Review verification

On the review branch, the existing credit-policy, planner-mode/projection,
career-transition, technology-adoption and elite-economic-account suites pass:
49 tests. Relative documentation links and `git diff --check` pass. These checks
establish a baseline and document integrity, not implementation of the proposed
credit or decision changes. No runtime behavior or defaults changed in this review.

## Implementation log

2026-11-13: the first implementation reuses bank funding quotes in inputs,
contractual payroll, job attachment and technology funding; makes projections
include deposits, outstanding loan terms, interest and dated payments; shares
workshop rounding with execution; schedules due supported firms and charges
actual search expansions. Work/wait/pause alternatives replace the removed hold
module. Active operating commitments precede discretionary elite actions and
coordinate staff/input budgets. Repricing triggers a fresh comparison.

Account sealing preserves all events from the current turn even beyond the
historical retention cap. Scrip wages and newly accrued wage arrears enter the
credit operating result, so noncash payroll cannot masquerade as profitability.
Campaign observations now include closure, loss clocks, death causes, food access
and production at common initial quotes, separately by currency. Performance
validation and the remaining policy migrations are still pending; this log is
not a claim that active planning outperforms off.

The first complete tuning campaign at `2df4a6e` failed the improvement gates;
see the [validation record](reports/unified_decisions/README.md). Later changes
unify supply/credit operating outlooks and owner-distribution accounting, count
actual household earning capacity, remove inactive career/estate decision paths,
and retire the unused quantitative-goal adapter. The corporate search now chooses
dated staffing changes and commits them through the labor writer. Private company
founding and luxury consumption are household decisions, while government
spending retains its public authorization path. Loan refinancing uses installment
liquidity needs rather than negative net worth; loan journal dates follow the
actual issuance turn. Household meal credit now covers cultivators' real food
gaps through the same bank policy and bid allowance. Final validation is pending.


### Final validation policy clarification

The user subsequently chose company profitability as the primary success
criterion and asked that household costs remain visible. The original six
campaign diagnostics remain in the results; passing the business criterion
must not be described as passing every welfare/production diagnostic. The
current frozen validation, completed tuning failures, exact revisions and
limits are recorded in [the implementation report](reports/unified_decisions/README.md).

Later fixes replaced ordinary corporate/public consumption with explicit role
boundaries, matched account cash windows to opening balances, included shared
rental/cross-region receipts in credit accounts, and replaced unjournaled legacy
transport settlement with the common auction. No region/actor/seed exceptions
or separate feature-flag registry were introduced. The `af2bbb5` focused regression passed 342 tests plus four full checkpoint
checks. Runtime revision `c2fc5bd` adds bank posting context and limits production
commitment updates to actual production/input/wage/sale receipts. Its focused
53-test checks and four full checkpoint checks pass. All eight frozen final
100-turn campaigns completed; shadow/off matches exactly on two seeds. The
declared profit-first check passes with a mean surplus-change/off-sales index
of +0.02698 (two winning seeds, one losing), while household costs total 64
additional starvation deaths and 312 additional underfed person-turns. Expanded tests identified a supply
fixture whose imaginary unstaffed profitability no longer meets the shared
forecast contract, and a separate labor-offer failure reproduced on main.
The release report retains both rather than presenting an entirely green suite.

Final release evidence is in [the validation report](reports/unified_decisions/README.md).
The expanded regression has 299 passes and one failure reproduced on main;
the unsupported speculative-input fixture is corrected. Runtime source remained
fixed at `c2fc5bd`; subsequent edits are tests and reports only. Remaining public
account posting residuals, narrow search coverage and the unchanged default-off
gate are explicit limits, not omitted validation failures.
