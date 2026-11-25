# Native population mechanics: plan and status

## Current implementation plan

### Remaining execution queue

This is the execution contract for the remaining work. Keep it in sync with the
fixture results below; do not add a new gameplay gate for test setup.

1. **Complete — estate asset conservation** (`household_lifecycle`). The existing focused
   fixtures cover separate closeout paths: two-heir inventory with local and
   remote deposits and loans, wage claims, and company succession; plus
   route/parked cargo and actor inventory to government stock. Check per-good
   source and recipient balances, bank assets/liabilities, heir order, claim
   details, and one-time roster removal. Avoid multiplying fixture combinations
   unless a focused case reveals a specific interaction. Two-heir enabled
   5-/10-turn runs and the 5-turn gate-off control match; route-cargo enabled
   and gate-off 2-turn controls match. This slice is complete unless a later
   composed profile exposes an interaction.
2. **Complete — wilderness household transitions** (`wilderness`, with existing
   `foraging`, `household_food`, and `household_lifecycle` dependencies). Add
   an arrival fixture carrying a newborn dependent. Compare household
   membership/order, food access and consumption, journey cleanup, and
   resident-plus-wilderness counts. Enabled and migration-off seed-2 one-turn
   controls match 25,367 fields and RNG. Both move or retain the adult and
   newborn together; total population stays at 3,546. Wilderness does not
   create births in either runtime; native birth
   and benefit creation remains covered by the lifecycle/birth-benefit fixtures.
3. **Complete — population gate composition.** Combine
   `household_lifecycle`, `chain_immigration`, `birth_benefits`, and
   `frontier_claims` under the named `population_growth` profile in the central
   gameplay config and native profile validation. Keep focused per-gate enabled
   and disabled fixtures for claim effects, citizenship, birth identity, and
   government transfers; retain the existing migration-plus-immigration
   composed fixture for cross-region arrival interaction. `population_growth`
   seed-2 one-turn parity matches 25,306 fields and RNG. Existing individual
   enabled/off fixtures continue to check each gate's direct effect.
4. **Complete — combined verification.** Run the composed population profile for 100 turns
   and through split-resume plus save-every-turn continuation. Compare domain
   fields, RNG, ordered gameplay events, and continuation caches; report actor
   summary telemetry separately from gameplay parity and native phase timing.
   The seed-2 100-turn `population_growth` run matches all 9,718 compared domain
   fields and RNG; native phase time is 12.216s (0.122s/turn), with causal
   recording off. The 100-turn checkpoint test matches uninterrupted state,
   continuation caches, ordered gameplay events, and save-every-turn state;
   138,408 gameplay events match, actor summaries have zero mismatches, and
   103,988 summary rows are reported separately.

For each item, first compare a short seeded enabled fixture and its gate-off
control, fix the behavior where it is implemented, then run the longer profile.
Commit a slice only after its checks pass and add the exact evidence here.

The latest multi-heir regression exposed an ordering bug: C++ settled loans in
the actor's loan-list order, while Python settles the source-region bank before
other banks. A small cash balance could therefore reduce different lenders'
liabilities. `BankSettlement::settle_estate_debt` now uses the same local-bank,
then remote-bank order. Enabled seed-2 runs match 26,274 compared domain fields
and RNG at both five and ten turns; the five-turn gate-off control also matches
all fields and RNG. The fixture also checks that 7 wood and 3 furniture clear
from the deceased and match across heirs after death.

Each slice starts with a focused seeded comparison, fixes the behavior at its
owning phase, then runs the enabled/disabled control before entering a longer
profile. Keep the gate schema and phase ordering unchanged unless the plan
identifies a missing dependency that is confirmed by a failing fixture.

**Progress:** Multi-bank deposits now participate in heir estate closeout. The
`--population-multi-heir-estate-death` fixture seeds a second-bank deposit and
compares its closure, bank total, heir cash, local liabilities, domain fields,
and RNG. Python now finds bank accounts through the connected region graph,
withdraws available deposits into the estate pool, and reassigns any balance
that cannot be withdrawn to heirs. The two-turn run matches all 22,464 compared
domain fields and RNG; the ten-turn run matches all 26,299 fields and RNG.
The `--population-estate-death` fixture now also seeds a remote deposit for a
heirless death. Python applies the same probate and charity shares as native;
the two-turn run matches all 25,322 compared fields and RNG. The multi-heir
fixture also seeds a loan at the remote bank. Estate settlement pays that bank
from its matching deposit before transferring residual principal to heirs.
The valid regression is five or ten turns: the target dies on turn four, and
both horizons now match after native settlement was changed to pay the local
bank before remote banks. A two-turn run does not reach the seeded death and
is not counted as estate-closeout coverage. The route-cargo death fixture
includes actor-held wood and furniture. Enabled and gate-off two-turn controls match
25,284 and 25,320 fields plus RNG: death transfers the seven wood and three
furniture units to local government stock, while gate-off keeps the actor and
inventory. World totals are compared across runtimes, allowing unrelated
seeded natural deaths to be counted without masking the target actor check.
The separate fixtures intentionally test heir distribution and cargo escheat
without combining unrelated settlement paths. The combined seed-4243, 100-turn `population_migration_immigration`
regression also remains exact after the estate changes: all 12,199 compared
fields and RNG match, with recording off (native phases 16.554s; Python 13.143s).
The birth-benefits fixture assigns its parent to a separate same-currency
citizen government while leaving the local tile government disabled. Enabled
and gate-off two-turn comparisons each match 25,346 fields and RNG. The enabled
case verifies one $50 bonus and two $3 leave payments from the citizen
government; the disabled case has no policy transfers.

The following historical implementation notes document completed groundwork
and should not override the remaining execution queue above.

1. **Migration and labor transitions.** Arrival, migration planning and the
   post-grace corporate outlook now match on the targeted enabled/disabled
   fixtures. Native labor contracts apply Python's shift ratchet and safety
   rules. Opening payroll uses accessible deposits and shared credit policy;
   reverse-order layoffs and empty-firm closeout return assets to the owner.
   Seeded positive/negative outlook, payroll-shortfall, capacity-exhausted,
   gate-off and 100-turn immigration comparisons pass all checked fields and
   RNG. Insolvent local-currency wage arrears now settle available cash, write
   off the remainder and update claim maps/details to match, including claims
   paid through a foreign-bank wallet. Claim-map and liability-detail helpers
   now live in the shared `wage_claims` module with firm arrears liquidation,
   used by payroll closeout and estate settlement. The focused foreign-wallet
   comparator still matches all compared domain fields and RNG after extraction.
   Event/trace parity remains open.
2. **Food and farm opening parity is implemented.** Native prepares and saves
   seeded farm operations before `ensure_operations`, even when crop production
   is off, matching Python food preparation without overwriting opening grain
   or seed reservations. New native farm rows serialize a null `employer_id`.
   The two-turn migration, gate-off and cross-bank arrival controls match all
   compared domain fields and RNG.
3. **Lifecycle and estate parity: core targeted fixtures now pass.** The
   estate cash double-count is fixed, and work snapshots preserve pre-death
   farm ownership through succession. Enabled starvation death, no-heir
   estate, one-heir estate, gate-off death and ten-turn bankless-estate fixtures
   match all compared fields and RNG. Water-contamination infant loss already
   existed in the native birth path; native now also records its failed-birth
   food loss in the shared `food_accounts` ledger with Python's reason and
   source details. The one-turn `--population-infant-loss` fixture now matches
   all compared domain fields and RNG across 59 infant losses, including
   actor order, one-unit amounts, reasons and fatality history. The source
   ledger event IDs differ because Python records 150 earlier food-account
   events that native does not yet emit; compare population transaction
   semantics separately and retain full food-ledger prefix parity as open
   work. The `--population-age-boundary` fixture now compares a resident at
   age 14, who enters a livelihood, with one at age 13, who remains ineligible;
   all compared fields and RNG match. Wage arrear detail rows now update
   during inheritance/probate: the original worker row records inherited value
   and final status, and each beneficiary receives a linked detail row. One-
   heir and no-heir estate fixtures match Python's claim balance, beneficiary
   map, ordered detail rows, and all compared domain fields and RNG. The same
   estate fixtures now give the company to the heir when one exists, or to its
   earliest-hired worker otherwise; both owner IDs and corporate status match
   Python. Continue with other succession variants, cargo liabilities and
   asset/liability conservation. Route cargo reclamation now also works when
   regional and local trading are off: the existing lifecycle gate constructs
   the route index for estate cleanup without advancing shipments. The enabled
   death fixture reclaims and clears the route shipment; its gate-off control
   keeps the resident and shipment. The same fixture transfers parked food to
   public stock and parked wood/furniture to the neighboring government's
   inventory; its gate-off control retains the goods. Both cases match domain
   fields and RNG.
   Check identity/order and conservation, not just totals. The heirless
   bad-debt slice now matches Python's seniority waterfall (shareholder
   capital, pro-rata depositor bail-in, treasury recapitalization, then
   residual negative equity). The route-cargo death fixture forces all four
   stages with a $20 loan and $5 at each of the first three stages; enabled
   and gate-off comparisons match all compared fields and RNG. Heir debt now
   matches repayment and transfer to descendants; bankless wilderness estates
   retain cash and inventory outside the resident roster. Continue with broader
   asset/liability conservation across combined succession cases.
4. **Turn-boundary state and checkpoint parity.** Per-turn `food_foraged`,
   `food_purchased`, and `temporary_work_share` resets now run at turn opening,
   rather than as a side effect of saving. This preserves wilderness state
   when snapshots are taken mid-run. The seed-2 32-turn wilderness comparison
   matches 29,068 fields and RNG; the 100-turn `isolate:wilderness` comparison
   matches all 14,002 compared fields and RNG with 1,299 actors across 81
   regions. Native phase time is 10.624s (0.106s/turn), plus 0.199s load and
   0.038s engine rebuild; Python wall time is 15.69s. Causal recording is off.
   Canonical serialized state still differs in 284,664 fields, mostly Python
   runtime globals. Uninterrupted, split-resume, and save-every-
   turn wilderness continuations match reachable state, execution caches, and
   ordered events. The 100-turn `population_benefits` continuation also
   matches across uninterrupted, split-resume, and save-every-turn runs:
   218,149 reachable objects, 263,675 ordered events, and identical execution
   caches. State fields, cache continuation, and event ordering are checked
   independently.
5. Complete wilderness household and food transitions under the existing
   `wilderness`, `foraging`, `household_food` and `household_lifecycle` gates;
   cover arrivals and newborns, resident/journey conservation, starvation and
   bankless estates.
6. Harden chain immigration, birth benefits and frontier claims with targeted
   enabled/disabled and combined-profile conservation checks. Preserve the
   existing gate dependencies and phase order.
7. Run the 100-turn combined population profiles and checkpoint/resume parity;
   report domain-field and RNG results separately from serialized runtime
   globals, plus average/p95 turn time with recording mode stated.

The cross-bank + immigration composition matches all compared domain fields
and RNG through 100 turns after native career quota lookup began falling back
from missing `output` to `primary_livelihood`. The comparator treats absent
bank depositor keys and explicit zero balances as equivalent; nonzero balances
remain compared. A separate seed-4243, 28-turn migration + immigration run
now matches every compared domain field and RNG. The prior turn-23 mortality
mismatch was caused earlier, at turn 22: native admitted actor 955 as a trader
without Python's prepared career-departure ledger, so trader-cap eligibility
consumed a different draw in the next region. Native trader entry now checks
the shared departure budget after the same random draw and records the same
decision order. Native farm succession now preserves absentee ownership when
an operator migrates away and dies in a different region, matching Python's
region-local estate settlement. On seed 4243, the 40-turn regression and both
100-turn combined profiles now match all compared domain fields and RNG.

Each numbered slice is implemented and committed separately after its focused
comparison passes. If a slice reveals a new mismatch, add it to this plan
before broadening the enabled profile.

This plan completes population behavior in the C++ turn loop against the
Python implementation. Native and Python must use the existing shared flag
schema in `core/gameplay_schema.inc`; no feature gets an ad hoc second switch.
Each slice is implemented and compared in isolation before it is enabled in a
larger profile.

Age does not have its own state-update loop or gameplay gate: Python derives
`Agent.age(turn)` from `turn - birth_round`, and native uses the same clock and
birth turn. Remaining age work means testing the existing lifecycle thresholds
(child-to-adult eligibility, fertility, and age-banded mortality), not adding a
separate aging subsystem or flag.

## Scope and gates

| Mechanic | Gate | Required behavior | Current status |
| --- | --- | --- | --- |
| Birth, aging, mortality, death cleanup, succession | `household_lifecycle` | Eligibility, newborn state, citizenship/access, infant loss and death records; clean employment, tenure and ownership exactly once | Core birth/mortality and basic succession run natively. Newborns are registered for later same-turn phases. Enabled death, gate-off death, no-heir estate, one-heir estate, two-heir estate and ten-turn bankless-estate fixtures match every compared field and RNG. Work snapshots retain pre-death farm operators even when succession updates the live farm record later that turn. Native water-contamination infant mortality records the failed-birth food cost in `food_accounts`; the focused fixture matches 59 losses, their order and semantic transaction fields, fatality history and RNG. Food-account event IDs differ because Python records earlier transactions native does not yet emit; full ledger-prefix parity remains. Age is derived from turn and birth turn; the age-14 eligibility fixture confirms an age-14 livelihood entry and no entry at age 13 with full domain/RNG parity. Wage details and company ownership succession match for no-heir, one-heir and two-heir estates. Short enabled and gate-off fixtures assert the seeded actor's identity, death state, roster change, and resident-plus-wilderness totals against Python/native; unrelated natural deaths are retained in the totals. The 10-turn bankless-estate case also matches whole-world population after ordinary lifecycle changes. Broader multi-institution financial conservation remains. |
| Estate closeout | `household_lifecycle` | Settle cash, deposits, loans, wages, cargo and heirs atomically on death; conserve assets and liabilities | Parked goods escheat, queued route cargo returns to export stock, foreign wallets repay matching loans, wage claims pass to descendants/probate, and deposits at connected banks are settled. No-heir, one-heir and two-heir fixtures match deposit transfers, bank totals, government income and heir cash. New cross-bank fixtures verify heir distribution, heirless probate, and repayment of remote-bank loans from matching deposits: enabled 2- and 10-turn cases match all compared fields and RNG. The two-heir case divides the $150.20 local debt and $8 wage claim across descendants and compares each heir's cash and loan balance; the remote $30 loan leaves $10.03 principal after the $20 deposit repayment. Wage detail rows and company succession match. A route/parked-cargo death fixture now also seeds $7 wood and $3 furniture in the actor's inventory; enabled and gate-off two-turn controls match all fields and RNG, including government receipt and retention when disabled. The same fixture forces the $20 heirless-debt waterfall ($5 capital, $5 deposit haircut, $5 treasury, $5 residual loss). Bankless wilderness estates retain the deceased owner's cash and goods outside the roster. Remaining: mixed inventory and cargo conservation across multi-bank estates. |
| Household food and wilderness life | `wilderness` plus dependencies `foraging`, `household_food`, `household_lifecycle` | Rebuild households, share/consume food, forage, record population and mortality; use bankless estate rules | Household membership now rebuilds before active-region work/foraging, and gated household food allocates before meals. Actor state and RNG match through 32 wilderness turns (29,068 fields) and the seed-2 100-turn run (14,002 fields, 1,299 actors); native phase time is 10.624s with recording off. Wilderness class history counts living residents under the existing `serf` key. Hunger histories retain the pre-life-cycle resident sample, matching Python when deaths leave the finalized roster before logging. Fixed zero-valued commons activity snapshots and first-turn dependent-need initialization order. Per-turn food/work metrics reset at turn opening; saving is state-neutral. Uninterrupted/split-resume/save-every-turn wilderness continuation matches state, caches and ordered events. Serialized runtime globals remain different; full-world settlement parity remains. |
| Disease exposure and mortality | `disease`; route spread also requires `trade_epidemic_spread` | Apply onset risks in the health phase, medical treatment, disease records and mortality modifiers | Disease runs after meals, births, deaths, welfare and roster synchronization. Onset, treatment and provider selection use Python's shuffled resident order. Fixed-seed `--disease` matches all compared domain fields, treatment spending and RNG across five turns; all 60 regional shuffle signatures match. `--population-health-trade` matches all compared domain fields and RNG for one turn with route transmission enabled. A 100-turn `population_health` run initially found that native disease-fatality histories stayed at zero despite disease-attributed deaths; the counter is now gathered from death causes and sampled per turn, and all 6,838 compared fields plus RNG match. Neutral tax history now appends only when fiscal settlement did not record a sample, removing the duplicate zero entry. Pollution revolt IDs retain Python's set representation. |
| Household migration | `migration` | Resolve scheduled arrivals before local work; plan moves after trade/forex, reserve capacity, transfer household and financial state, enforce restrictions and cooldown | Positive/negative corporate outlooks, frozen bank, exhausted capacity, cooldown, destination capacity, gate-off and cross-bank arrival controls match Python's selected households, destinations, journeys and RNG. The shared C++ corporate forecast handles enum-shaped recipe inputs and ignores zero-stock suppliers. Two-turn migration and gate-off profiles match all compared domain fields and RNG. The 100-turn migration + immigration + cross-bank composition also matches domain fields and RNG after native career quota lookup began falling back from missing `output` to `primary_livelihood`, as Python does. The comparator ignores zero-only depositor-key shape differences while checking all nonzero balances. The contract shift and negative-outlook layoffs now match after implementing generic contract, payroll funding, reverse-order layoffs and insolvent-firm closeout. Positive payroll shortfall borrows matching principal after the 20-turn loss window; capacity exhaustion closes the firm and returns stock to its owner. Insolvency wage claims also match cash settlement, write-off details, claim maps, creditor cleanup and wallet routing. Payroll funding decisions and ordered layoff evidence now compare against Python in positive-credit and exhausted-capacity fixtures. Positive and negative outlook comparisons now cover both wood-to-furniture and wool-to-cloth chains. The iron chain did not qualify for the seeded positive-outlook case and is not counted as covered. Remaining: full trace/schema parity beyond these payroll events and additional production models. |
| Chain immigration | `chain_immigration` | Sponsor eligibility, interval and arrival count, identity/trait inheritance, transfers, citizenship and same-turn registration | The isolated 10-turn fixture matches sponsor choices, immigrant state, transfers, inventory, career fields, roster order, all compared domain fields and final RNG state; 20 sponsor decisions and 120 regional shuffle signatures match. The comparator now explicitly checks immigrant IDs, parents, inherited nation/currency/livelihood, scalar traits, identity, bigotry, access field and citizenship. The 10-turn enabled run conserves 3,543 starting population plus 20 immigrants; the gate-off control creates none while matching 63 ordinary births across runtimes. A 100-turn `isolate:chain_immigration` run matches all 31,909 compared fields and final RNG, creates exactly 200 immigrants, and grows total population from 3,543 to 3,743 in both runtimes. Native phase time is 5.071s, Python wall time 12.41s, causal recording off. Canonical full-state comparison still differs in 14,760 fields, mostly Python runtime globals. C++ refills the shared random cache before raw sponsor draws, initializes primary livelihood and start turn as Python does, and appends immigrants before same-turn shuffle rather than inserting them beside sponsors. The 100-turn `population_immigration` profile also matches all compared domain fields and RNG. A ten-turn schedule fixture verifies interval batching: with an interval of three and two arrivals per interval, both runtimes create the same six immigrants (IDs 1096–1101), conserve population at 3,549 and match all compared fields and RNG. The gate-off variant creates no immigrants; its 3,606-person population, including ordinary lifecycle changes, also matches with identical RNG. A one-turn single-sponsor fixture creates two immigrants with the same sponsor ID (4), confirming selection with replacement; parent identity, population (3,545), compared fields and RNG match. Journey lists match their pre-run state across enabled and gate-off interval-batch fixtures. The composed `population_migration_immigration` profile uses the existing lifecycle, migration and immigration gates together. Its ten-turn run creates 20 immigrants and plans three household journeys; Python and native match journey membership/order, 3,626 resident population, all compared domain fields and final RNG. The 32-turn version creates all 64 configured immigrants and ends with 3,754 residents; all compared domain fields and final RNG match. The 100-turn version creates 200 arrivals and ends with 2,851 residents in both runtimes; all compared fields and RNG match. Native phases take 18.89s (0.189s/turn) versus 13.91s Python wall time, with recording off. Native creation records let the comparator include arrivals that later die and leave the roster. Separate fixture regions prevent migration setup from clearing the immigration sponsor's cash. The 32-turn checkpoint/resume comparison matches gameplay state, caches and ordered non-summary events when actor-turn summaries are treated as telemetry. The cross-bank + immigration composition also matches through 100 turns after the migration quota fallback fix; only zero-valued deposit-key shape needed canonicalization in the comparator. |
| Birth benefits | `birth_benefits` | Apply government-configured baby bonuses and parental leave in Python phase order; pause grants and balances when disabled | Enabled and gate-off two-turn birth fixtures use a parent who is a citizen of a separate same-currency government. They match all 25,346 compared fields and RNG; enabled pays one $50 bonus and two $3 leave installments from the citizen government's treasury, while disabled makes no policy transfers. The comparator checks parent/newborn citizenship, newborn identity/traits/access, and ordered transfer payer/recipient. Python and native both resolve leave payments from the parent's citizen government. The 100-turn seed-2 run now matches all 9,452 compared fields and RNG with 1,565 actors (native phases 14.385s; Python 12.705s). The retained event journal is bounded, so expected seeded benefit totals are asserted in short fixtures and retained transfer events are compared in long runs. Larger cash/population conservation and additional nation mappings remain. |
| Frontier claims | `frontier_claims` | Apply claims and settlement after migration according to existing rules | Enabled and disabled two-turn fixtures for successful adoption, repulsion and native displacement match every compared domain field and RNG. Repeated repulsion verifies ordered logs and casualty/promise memories. With six native residents, native claim code creates the same three dispossessed actors (matching IDs, traits, class and turn roster) and distributes the three refugees to the same adjacent wilderness tiles. Successful claims transfer the tile out of its wilderness schedule group, adopt active-region history bindings at the turn boundary, initialize identity factions and record reciprocal FX desk history through the regular closeout sampler without enabling FX trading. Claim-time non-trader wallet conversion uses the normal bank-backed FX helper; enabled and gate-off foreign-wallet fixtures match wallet, cash, every compared domain field and RNG. Claimants update the runtime citizen→government lookup as well as the serialized citizen set. Native fresh-province construction now creates the province, zero-capital bank, government and charity, seats their agents, updates nation/province schedule membership, and assigns the same province/city names as Python. Enabled and gate-off seed-2 foundation comparisons match all compared domain fields and RNG at two and ten turns. A same-nation, two-settler simultaneous-claim fixture matches all compared fields and RNG in enabled and gate-off runs at two and ten turns. A capacity-race fixture makes the first claim consume the last slot in a shared province and the second found a province; both gate states match through ten turns. Remaining: broader institution/bank/account checks, full identity/faction event behavior and claim-specific event/trace details. Enabled and disabled fixtures now assert resident-plus-wilderness population conservation for displacement and capacity races. Keep the gate disabled in combined profiles until the remaining claim transitions pass. |

## Remaining population work, ordered by gate

These are slices of the existing gates above, not new runtime flags. Keep each
mechanic independently runnable through the existing `isolate:<gate>` profile
where available, and also verify it with the gate disabled. A slice is done
only when the comparator checks transition identities and ordering as well as
final totals; equal population counts alone are not parity.

1. **Migration decision parity and credit outlook** (`migration`). The shared
   credit policy now governs vacancy borrowing after 20 consecutive loss turns,
   using recent results or the corporate operating outlook. Seeded positive and
   negative outlooks, frozen bank, exhausted lending capacity, cooldown,
   destination capacity and gate-off fixtures cover the decision boundaries.
   Positive outlook suppresses actor 6's move; negative outlook, frozen bank and
   exhausted capacity allow it. The native outlook now handles enum-shaped
   recipe inputs and excludes zero-stock suppliers from input asks. Candidate
   household order, selected IDs, destination, journey logs, cross-bank arrival
   state, all compared domain fields and RNG match on the targeted controls.
   Opening payroll is now covered by a generic labor step: a positive-outlook
   payroll-shortfall fixture asserts equal outstanding loan principal after the
   loss window; capacity-exhausted and frozen-bank variants verify reverse-order
   layoffs, company closure and owner inventory recovery. A seeded $5 arrears
   claim against $2 cash verifies $2 paid, $3 written off, liability details,
   claim maps and creditor cleanup; a separate fixture also verifies wallet
   routing through another bank. Remaining: trace/schema parity and broader
   multi-sector forecast coverage. Trader entry also checks and consumes the
   shared career-departure allowance after its eligibility draw, matching
   Python when a candidate is blocked. This corrected a turn-22 trader entry
   that had shifted RNG and caused a false starvation death at turn 23. The
   seed-4243, 28-turn migration + immigration comparison now matches every
   compared domain field and RNG. The same seed's 100-turn run matches all
   compared domain fields and RNG after native farm succession was scoped to
   the deceased operator's current region. The combined run's timing and
   checkpoint status are reported separately below.
2. **Lifecycle transition parity** (`household_lifecycle`). The fixed-seed
   infant-loss fixture passes semantic transaction, mortality, order and RNG
   comparisons. Age-14 entry and age-13 ineligibility also match. Next extend
   conservation checks across mixed succession assets and liabilities. Assert each
   resident enters/leaves the roster once; employer, tenure, ownership,
   citizenship, household membership, wages, cargo, deposits, loans, and
   estates transition in Python phase order. Seeded no-heir and one-heir deaths
   now check deposit closeout, government and charity shares, bank totals,
   heir cash and inheritance income. Wage detail transfer and company ownership
   succession now match in heir and no-heir cases. Route and parked cargo now
   have enabled and gate-off parity checks. A bankless ten-turn fixture also
   checks retained cash/inventory and unchanged death histories. Heirless bad
   debt now follows Python's capital/depositor/treasury/residual waterfall; the
   route-cargo death fixture forces each stage and enabled/gate-off comparisons
   match all compared fields and RNG. Add broader per-death conservation for
   mixed debt, inventory and liabilities; bankless wilderness estates already
   cover retained no-institution property and unchanged death histories.
   The one-heir fixture seeds $200 of debt against $150 available in estate
   cash and deposits; both runtimes use the estate funds for repayment and pass
   the remaining principal to the heir. Bank liabilities and heir loan
   principal match ($150.20 after interest), as do all compared fields and RNG.
   A two-heir variant splits the debt, wage claim and succession across two
   descendants; both heirs' cash and loan balances, claim maps/details, company
   owner, all compared fields and RNG match over two turns. Continue with
   broader inventory/cargo conservation.
3. **Household food and wilderness** (`wilderness`, with `foraging`,
   `household_food`, and `household_lifecycle`). Compare household rebuilding,
   dependent food allocation, consumption, forage/access rights, starvation,
   mortality, census, and histories. Cover both established residents and
   arrivals/newborns; verify resident + journey population conservation and
   bankless estate handling.
4. **Chain immigration** (`chain_immigration`). The seeded ten-turn comparison
   matches 20 sponsor decisions, all compared domain fields and final RNG;
   all 120 regional shuffle signatures match. Explicit checks now compare
   immigrant identity and inherited fields plus citizenship. The enabled
   fixture adds exactly 20 immigrants to 3,543 starting residents; the
   gate-off control has no arrivals and matches its 63 ordinary births. A
   100-turn isolated run creates 200 immigrants and matches 31,909 compared
   fields/RNG, with total population rising from 3,543 to 3,743 in both
   runtimes. A ten-turn gate-off fixture
   configures an active schedule but produces no arrivals, sponsor decisions,
   state differences or RNG changes. Immigrants are individual agents, not
   variable-sized household units; validate configured arrivals per interval,
   sponsor selection with replacement, inherited identity/traits,
   citizenship/access and resident/journey conservation instead. The composed migration + immigration profile now matches these transitions for ten turns; extend the cross-gate check through continuation and cross-border arrival cases.
5. **Birth benefits** (`birth_benefits`). Enabled and gate-off two-turn fixtures
   verify one birth, configured bonus, leave payments, fiscal/account
   transfers, history phase, newborn identity/traits/access/citizenship and RNG
   parity. The comparator checks the exact ordered parent transfer journal:
   two $3 parental-leave installments and one $50 bonus when enabled, and no
   policy transfers when disabled. Native now records both benefits in the
   shared economic ledger with Python-compatible source IDs. Add additional
   citizen/nation mappings and longer-run population/cash conservation.
6. **Frontier claims** (`frontier_claims`), in bounded transition slices:
   (a) verify eligible-claimant counting, strict-majority/force checks,
   rejection memories and ordered claim logs; enabled and disabled two-turn
   repulsion fixtures now pass those checks. (b) adopt a zero-native-population
   claim into a neighboring province with capacity, converting settlers,
   citizenship, cash, bank charter and reciprocal FX desks; (c) rebind the
   claimed tile's active-region history, work schedule, charity and actor
   caches at the turn boundary; (d) settle displaced residents and distribute
   refugees to neighboring wilderness while conserving population; enabled and
   disabled two-turn displacement fixtures now match resident IDs, traits,
   roster publication, refugee destinations/counts and RNG. (e) create a
   province and seat/register its government when no adjacent province has
   room (implemented; enabled and gate-off two-turn fixtures pass); (f) convert
   every non-trader foreign-currency wallet and refresh
   province/nation membership (wallet conversion now has enabled and gate-off
   parity fixtures); (g) verify simultaneous claims and multi-turn
   continuation. A two-settler same-nation claim fixture now passes enabled
   and gate-off two- and ten-turn runs; the capacity-race fixture now makes the
   first claim consume the final host-province slot and the second create a new
   province, with parity in both gate states through ten turns. The comparator
   now counts living residents plus wilderness population before and after
   claims: enabled and gate-off two-turn displacement conserve all 3,480 people;
   the ten-turn capacity race matches Python/native at 3,410 after one natural
   birth from 3,409. Keep exact no-birth/no-death conservation assertions on
   short fixtures, and add broader population-conservation cases. Each slice
   needs an enabled and gate-off seeded comparison,
   checking actor identity/order, region ownership, citizen membership, money,
   bank equity, population and RNG. Do not enable the combined profile until
   all claim transitions are covered.
7. **Combined population profile.** The seed-2 100-turn composed
   `population_migration_immigration` run matches all compared domain fields
   and RNG, creates 200 immigrants, and ends at 2,851 residents. Native phase
   time is 18.89s (0.189s/turn); Python wall time is 13.91s, with recording
   off. Its 32-turn checkpoint run also matches 149,635 reachable objects,
   execution caches, and 44,194 ordered gameplay events across uninterrupted,
   split-resume, and save-every-turn runs when actor-turn summaries are treated
   as telemetry. The checker reports 1,392 differing actor summary events out
   of 39,478; these values do not feed simulation behavior. Remaining: make
   those work-summary metrics stable across reload and gather
   causal-recording-on plus average/p95 timing evidence. The cross-bank arrival
   + immigration fixture also passes through ten turns with 20 arrivals, six
   additional household journeys, 3,634 residents, matching bank-reference and
   cash state, all compared fields and RNG. Keep `<0.5s/turn where feasible` as
   a measured target, not a parity substitute.
## Current implementation checkpoint (2026-11-25)

- The seed-4243 28-turn `population_migration_immigration` comparison now
  matches all compared domain fields and RNG. The cause was an inherited trader
  conversion that bypassed Python's prepared career-departure ledger. Native
  conversion now checks and consumes the shared allowance after the eligibility
  draw, preserving both decision order and random consumption.
- The seed-4243 40-turn regression and 100-turn combined profile now match all
  compared fields and RNG after native farm succession was scoped to the
  deceased operator's current region. Actor 192 moved from `r0c4` to `r0c3` at
  turn 29 and died at turn 39; Python retained the source farm under absentee
  owner 192, while native previously reassigned it to lord 106. The 100-turn
  native phase takes 16.22s (0.162s/turn), Python 13.54s, recording off.
- The 100-turn cross-bank migration + immigration composition also matches all
  12,469 compared domain fields and RNG. Native phases take 17.60s and Python
  takes 13.73s, with recording off. Its seeded cross-bank actor died before
  arrival, while wallet and bank references still match.

- The latest seed-2 100-turn `--population-immigration` run, after payroll and
  insolvency closeout, matches 9,718 compared fields and RNG with 1,301 actors.
  Latest phase time is 12.04s native and Python wall time is 11.64s, recording off.
  Focused short comparisons now cover positive payroll borrowing and
  capacity-exhausted closure. A seed-2 100-turn `isolate:migration` run with
  the profitable credit-outlook fixture also matches all compared domain fields
  and RNG; native phases take 5.86s and Python takes 13.12s, with recording off.
  A 100-turn checkpoint/resume run from the population-immigration input also
  matches 215,486 reachable objects, 242,396 ordered events, and execution
  caches across uninterrupted, split-resume, and save-every-turn runs. The earlier 100-turn `--migration` run matched
  25,306 fields before those labor changes; rerun it in the final combined
  verification pass.

- Birth benefits match enabled and disabled forced-birth fixtures; chain
  immigration matches enabled and disabled ten-turn fixtures.
- In the active-region path, rebuild household membership before work and
  foraging whenever household food or foraging is enabled. This matches
  Python's `food_economy.begin_turn` timing, so children who age into household
  buyers are eligible for foraging on the same turn.
- Allocate household food in active regions before meals when the existing
  `household_food` gate is enabled, matching Python's pre-meal household food
  phase. The two-turn wilderness fixture remains exact.
- Wilderness `social_class_log` is intentionally still represented as a
  `serf` count, matching Python's wilderness sampling path, but now counts
  living residents rather than every actor-roster slot. Active regions retain
  the full social-class update/distribution path.
- Hunger histories preserve the resident order at the start of the life-cycle
  phase. Python's hungry count includes an actor that dies during that phase,
  even though the finalized roster excludes that actor before other histories
  are sampled. Native population totals still use the finalized roster.
- Frontier claim conversion runs after reciprocal desks are connected, through
  `ForexCycle`'s bank-backed resident wallet helper without a second FX market
  cycle. A foreign-wallet claim fixture and gate-off control both match every
  compared domain field and RNG; the enabled case verifies wallet and cash.
  Claimants also enter the runtime citizen→government lookup at the same time
  as the serialized citizen set. Fresh province foundation now creates and
  names the new province, bank and institutions, and registers both
  institution agents. Enabled and gate-off two-turn comparisons now match all
  compared domain fields and RNG, including reciprocal desk histories; both
  gate states also match through ten turns. Two independent same-nation claims
  in one turn also match all domain fields and RNG in both gate states through
  ten turns. A capacity race confirms deterministic host selection and fresh
  province foundation on the second claim; enabled and gate-off results match
  through ten turns. Population-conservation checks remain.
  The duplicate passive log writer was removed; `CoreCloseout` already samples
  reciprocal desks after topology refresh. Direct fixture assertions compare
  nation province lists, government/charity agent IDs and new-bank capital.
  Bank-member and capacity-conflict checks remain before treating the broader
  frontier-claim gate as complete.
- Seed-2 enabled starvation death, gate-off death, no-heir estate, one-heir
  estate and ten-turn bankless-estate fixtures now match all compared domain
  fields and RNG. Fixes: the estate's deposit probate share no longer gets
  credited a second time as cash (which had triggered an extra $15 welfare
  distribution), and work-allocation snapshots retain farm operators from the
  work phase even if death succession changes the live farm operator later in
  the turn.
- At two turns, the enabled fixture keeps the actor absent and records the
  same cumulative death histories in both runtimes; the gate-off control keeps
  the actor present and records no deaths. Final RNG still matches in both
  cases, which checks that estate/death handling is not repeated next turn.
- Estate cleanup removes dead actors' zero-balance deposit entries from all
  native bank dictionaries, matching Python. This eliminated the bank-deposit
  mismatches in the seeded death fixture; conservation with nonzero cross-bank
  balances remains a separate required check.
- Heirless loan write-off now removes the outstanding principal from bank
  liabilities and applies Python's loss waterfall: positive capital absorbs
  first, deposits are reduced pro-rata next, available government cash
  recapitalizes the bank, and any remaining loss reduces capital below zero.
  The route-cargo estate fixture sets a $20 loan and $5 in each of the first
  three sources to force residual loss. Enabled and lifecycle-off seed-2 runs
  match all compared domain fields and RNG; the latter confirms the fixture's
  loan and bank state remain untouched when death cleanup is gated off.
- The one-heir estate fixture now also seeds a $200 loan while the estate has
  $150 available across cash and deposits. Python and C++ repay the same amount
  from the estate and transfer the remaining $150.20 principal (including the
  turn's interest accrual) to the heir. The comparator explicitly checks bank
  total liabilities and heir loan principal, in addition to heir cash, deposit
  closeout, the full domain projection and RNG.
- Native now skips route-cargo reclamation when the deceased region has no
  probate bank, matching Python's early return that retains the estate with
  its owner. The existing ten-turn wilderness bankless-estate comparison still
  matches all compared fields and RNG, retaining the deceased actor's $23 cash
  and five wood units outside the active roster.
- The isolated wilderness run matches all compared actor fields, domain fields
  and RNG through 32 turns. Latest timing with full comparator instrumentation:
  Python 4.23 s total and native core phases 3.06 s total. This is not the
  combined 100-turn performance result, and comparator overhead is included in
  Python orchestration time. The seed-2 100-turn wilderness run also matches
  14,002 compared fields and RNG with 1,299 actors; native phase time is 10.624s
  (0.106s/turn), Python wall time 15.69s, recording off. Canonical serialized
  state differs by 284,664 fields, mainly because native omits Python runtime
  globals.
- Frontier claim native path handles a forced zero-native-population claim into
  an adjacent province with room, defense repulsion, displacement, and fresh
  province foundation when no neighbor has room.
  Enabled and gate-off two-turn fixtures match all compared domain fields and
  RNG. A claimed
  tile now leaves its wilderness turn group, joins the host province schedule,
  rebinds its active-region history handles after the completed turn, and gains
  identity-faction records. Passive reciprocal forex desk logs are added at
  the next turn boundary without activating FX trading. Six native residents
  generate three displaced actors and three refugees; IDs, traits, roster,
  neighboring wilderness counts, event history and RNG match in both gate
  states. Two-turn enabled and gate-off displacement now explicitly conserve
  all 3,480 residents plus wilderness population. A ten-turn capacity-race run
  grows from 3,409 to 3,410 through one birth, matching the same total in both
  runtimes. Foreign-wallet conversion and fresh foundation have enabled and
  gate-off parity fixtures; province identity/name, ownership, reciprocal desk
  histories and RNG match. Remaining: focused institution/bank assertions,
  broader identity/faction parity,
  event/trace details and simultaneous claims.
- A 100-turn `isolate:chain_immigration` run creates 200 immigrants, matching
  all 31,909 compared fields and RNG. Population rises from 3,543 to 3,743 in
  both runtimes. Native phase time is 5.071s; Python wall time is 12.41s with
  causal recording off. Canonical state differs by 14,760 fields,
  primarily Python runtime globals.

## Phase ordering

## Implementation sequence for remaining work

1. **Labor entry and payroll parity:** keep using the existing labor and
   population gates. The shared contract-ratchet step applies legal shift caps,
   shift expansion, safety mandates and agreement updates. Generic opening
   payroll funding now uses the shared credit policy, accessible deposits and
   corporate outlook after the 20-turn loss window, then lays off from the end
   of the employee roster until funded. Negative and positive outlook plus
   gate-off migration controls match. A positive-outlook payroll-shortfall
   fixture forces borrowing after 20 loss turns; the comparator asserts positive
   outstanding principal and matches its amount. A capacity-exhausted version
   lays off workers, closes the empty insolvent firm and returns its inventory
   to its owner, matching all compared fields and RNG. Local-currency
   wage-arrears settlement/write-off fields now match in the same fixture.
   Foreign-wallet handling and labor trace parity remain. Do not special-case
   migration fixtures.
2. **Close the already implemented population gates:** fill targeted gaps in
   migration credit and decision ordering, lifecycle conservation, wilderness
   resident/journey counts, immigration sponsor and transfer checks, birth
   benefit nation mapping, and frontier-claim institution/faction transitions.
   Add no new gates: each remains attached to its existing gameplay gate.
3. **Cross-gate verification:** after every isolated slice matches enabled and
   disabled behavior, run the existing combined profile with checkpoint/resume
   coverage, reconcile population and financial totals, then refresh the
   100-turn performance and parity record. Keep each commit scoped to one
   generic responsibility with its evidence in this document.

- The labor contract ratchet is committed (`8382075`). Native now also runs a
  generic opening payroll-funding/layoff step: cash shortfalls draw on accessible
  deposits, then bank loans allowed by the shared capacity and consecutive-loss
  policy; after the 20-turn loss window it uses the shared corporate operating
  outlook and subtracts the interest cost of the requested payroll loan. Any
  remaining shortfall releases workers from the end of the roster, deactivates
  their agreements and appends the labor-status transition. The negative- and
  positive-outlook migration fixtures plus the `--migration-off` two-turn
  control compare all domain fields and RNG. In the negative fixture, employees
  61 and 62 are released while employee 60 stays, matching Python. The
  capacity-exhausted arrears fixture pays $2 against a $5 claim, writes off $3,
  and matches liability detail, claim maps and worker creditor cleanup.
  Payroll funding decisions and layoff status evidence now match the fixture
  firm's Python event sequence for both positive-credit and capacity-exhausted
  cases. Broader trace/schema parity remains. Keep funding requirements aligned
  with Python's `contractual_payroll` calculation. These
  behaviors use shared credit and closeout rules, not migration-specific paths.
- The seed-2 100-turn `--population-immigration` run after the contract ratchet,
  payroll funding and insolvency closeout compares 9,718 fields and RNG exactly.
  Latest native phase time is 12.04s and Python wall time is 11.64s, with causal
  recording off. These labor changes did not alter immigration decisions or
  the final actor count (1,301).

- Scheduled migration arrivals happen after food endowment and farm-operation
  initialization, matching Python's `prepare_food_region` phase, but before
  regional consumption and work. New departures are planned after trade and
  foreign-exchange settlement and arrive next turn.
- A seed-2, two-turn `--migration` profile exposed the arrival/farm-opening
  order difference: Python creates a source farm before its operator departs.
  Moving native arrivals after farm initialization resolved all 10 cash,
  27 inventory, hunger, farm, food-opening, bank, charity, government-stock and
  work-history mismatch groups in that profile. The gate-off and cross-bank
  arrival controls also match every compared domain field and RNG.
- Disease progression follows Python's health phase after meals, births, deaths,
  welfare, succession and resident roster synchronization.
- Births, deaths and estate settlement remain an atomic lifecycle transition;
  newborns enter native actor columns before later same-turn phases.
- Opening payroll funding and layoffs run before the firm contract ratchet,
  matching Python's `borrow_or_layoff` before `evaluate_firm_contracts` order.
- Immigration and benefits remain at their existing Python-equivalent points
  and must register new actors before later phases read actor columns.

## Verification and completion criteria

- For every slice, compare fixed-seed Python and native runs with the feature
  enabled and disabled. Start with actor IDs, household membership and ordered
  transition events, then compare fields and aggregate totals.
- Regional population must reconcile as opening residents + births + arrivals
  - deaths - departures. World population must conserve across internal moves.
- Cash, deposits, debt, inventory, food, citizenship and bank liabilities must
  reconcile across birth, death, immigration and migration transitions.
- Keep the full combined profile gated until isolated comparisons pass; list
  all outstanding mismatches in the report rather than masking them.
- Run the 100-turn combined profile and checkpoint continuation after all
  slices pass. Report average/p95 turn duration and the recording mode.
