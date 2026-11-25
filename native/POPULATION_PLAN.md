# Native population mechanics: plan and status

## Current implementation plan

This is the execution order for the remaining population parity work. Keep the
existing gameplay gates; do not add a second flag layer.

1. **Completed:** close the 100-turn `migration` parity gaps. Serialize only the current
   region roster (while retaining unsynchronized newborn/immigrant references)
   and persist start-cash/deposit snapshots immediately at the Python-equivalent
   region-opening phase so later moves retain the last active snapshot. The
   seed-2 100-turn run and the gate-off and cross-bank-arrival controls now
   match all compared domain fields and RNG.
2. **Food and farm opening parity is implemented.** Native now prepares and
   saves seeded farm operations before `ensure_operations`, even when crop
   production is off, matching Python food preparation without overwriting
   opening grain or seed reservations. New native farm rows serialize a null
   `employer_id` explicitly. The seed-2 migration-planning credit fixture now
   matches food inventories, farm stocks, work allocation, cash, banks and
   charity; its only remaining differences are firm 1096's `shift_hours`
   (Python 8.5, native 8.0) and the derived `avg_shift_hours_log`. Python's
   `micro/labor_contract.evaluate_firm_contracts` raises this cash-constrained
   corporation's shift by 0.5h during `run_labour`; native does not yet mirror
   that labor-market behavior. Track that as labor parity work, not as a
   migration exception. Seed-2 `--migration`, `--migration-off`, and
   `--migration-cross-bank-arrival` short controls still match all compared
   domain fields and RNG. A 100-turn `--migration` run matches all 25,306
   compared fields and RNG (native 6.62s, Python 13.64s). The planner credit
   fixture remains pending the shared labor behavior.
3. Complete lifecycle / estate conservation cases under
   `household_lifecycle`: births, infant loss, aging, succession, death cleanup,
   and transfers of cash, deposits, loans, wages, goods, cargo, ownership and
   citizenship. Check identity/order and conservation, not just totals.
4. Complete wilderness household and food transitions under the existing
   `wilderness`, `foraging`, `household_food` and `household_lifecycle` gates;
   cover arrivals and newborns, resident/journey conservation, starvation and
   bankless estates.
5. Harden chain immigration, birth benefits and frontier claims with targeted
   enabled/disabled and combined-profile conservation checks. Preserve the
   existing gate dependencies and phase order.
6. Run the 100-turn combined population profiles and checkpoint/resume parity;
   report domain-field and RNG results separately from serialized runtime
   globals, plus average/p95 turn time with recording mode stated.

Each numbered slice is implemented and committed separately after its focused
comparison passes. If a slice reveals a new mismatch, add it to this plan
before broadening the enabled profile.

This plan completes population behavior in the C++ turn loop against the
Python implementation. Native and Python must use the existing shared flag
schema in `core/gameplay_schema.inc`; no feature gets an ad hoc second switch.
Each slice is implemented and compared in isolation before it is enabled in a
larger profile.

## Scope and gates

| Mechanic | Gate | Required behavior | Current status |
| --- | --- | --- | --- |
| Birth, aging, mortality, death cleanup, succession | `household_lifecycle` | Eligibility, newborn state, citizenship/access, infant loss and death records; clean employment, tenure and ownership exactly once | Core birth/mortality and basic succession run natively. Newborns are registered into actor columns at the end of the lifecycle phase so later same-turn systems can see them. Wage claims and cross-bank estate closeout are implemented. A paired seeded starvation-death/gate-off fixture now compares actor alive state, roster membership and death histories. Broader event parity and conservation checks remain. |
| Estate closeout | `household_lifecycle` | Settle cash, deposits, loans, wages, cargo and heirs atomically on death; conserve assets and liabilities | Parked goods escheat to government, queued route cargo returns to export stock, foreign wallets repay matching loans then pass remaining balances to heirs/government, wage claims pass to descendants or probate beneficiaries, and inventory transfers mark graph cells for persistence. Estate debt settlement now uses deposits at each lender bank; remaining cross-bank deposits are collected or transferred to heirs/probate beneficiaries. Death cleanup removes zero-balance deposit keys from every native bank, matching Python. A focused cross-bank debt fixture repaid 44 from a 50 deposit and left 6. A no-heir death fixture with a $50 deposit matches Python's probate split ($15 government, $35 charity), bank totals and government inheritance income. A separate one-heir fixture matches the deceased account closeout, bank total, heir cash and government income. A ten-turn bankless death fixture retains the dead resident with $23 cash and 5 wood in the unclaimed estate, removes it from the roster, and matches death histories, every compared field and RNG. The fixtures exposed and fixed native probate deposits being converted into cash, a government-income overwrite, and wilderness death histories being appended when Python leaves them unchanged. Full death integration/parity, detailed wage-liability history, no-institution wallet escheat beyond retained estates and end-to-end asset/liability conservation remain. |
| Household food and wilderness life | `wilderness` plus dependencies `foraging`, `household_food`, `household_lifecycle` | Rebuild households, share/consume food, forage, record population and mortality; use bankless estate rules | Household membership now rebuilds before active-region work/foraging, and gated household food allocates before meals. Actor state, every compared domain field and RNG match through 32 wilderness turns. Wilderness class history counts living residents under the existing `serf` key. Hunger histories retain the pre-life-cycle resident sample, matching Python when deaths leave the finalized roster before logging. Fixed zero-valued commons activity snapshots and first-turn dependent-need initialization order. Full-world settlement parity, checkpoint continuation and long-run parity remain. |
| Disease exposure and mortality | `disease`; route spread also requires `trade_epidemic_spread` | Apply onset risks in the health phase, medical treatment, disease records and mortality modifiers | Disease runs after meals, births, deaths, welfare and roster synchronization. Onset, treatment and provider selection use Python's shuffled resident order. Fixed-seed `--disease` matches all compared domain fields, treatment spending and RNG across five turns; all 60 regional shuffle signatures match. `--population-health-trade` matches all compared domain fields and RNG for one turn with route transmission enabled. A 100-turn `population_health` run initially found that native disease-fatality histories stayed at zero despite disease-attributed deaths; the counter is now gathered from death causes and sampled per turn, and all 6,838 compared fields plus RNG match. Neutral tax history now appends only when fiscal settlement did not record a sample, removing the duplicate zero entry. Pollution revolt IDs retain Python's set representation. |
| Household migration | `migration` | Resolve scheduled arrivals before local work; plan moves after trade/forex, reserve destination capacity, carry household and financial state, enforce restrictions and cooldown | Native arrivals have been exercised on a serialized input: actor 4 moved from `r0c3` to `r0c4`, and the source journey cleared. Two-turn seeded planning matches journey decisions after candidate order was aligned to Python's household insertion order. Corporate expected-profit outlook matches Python in positive ($61) and negative (-$30,006) direct fixtures; household outlook matches ($15.97). A matched single-household decision fixture now proves credit affects migration: with a positive vacancy outlook and available bank capacity, actor 6 stays; with the bank frozen or capacity exhausted, actor 6 moves to `r0c4`; a negative outlook with capacity available also moves the same household. Python and C++ journeys and RNG match in all cases. The fixture feeds and shelters other households, closes alternative companies, gives the target firm $30 for its existing payroll, and removes its selected workers' farm tenure, so only vacancy financing controls the target decision. The newly reachable outlook path exposed and fixed C++ decoding of recipe input goods stored as enum objects. A cooldown fixture gives the second next-turn buyer a future migration timestamp; both runtimes suppress that buyer and select [6, 8, 9]. A zero-capacity destination fixture yields no journeys in either runtime and matching RNG. A two-turn `--migration-off` fixture leaves actor 6 at `r0c3` with its scheduled arrival intact in both runtimes; all compared domain fields and RNG match. A two-turn cross-bank arrival fixture deposits $40 for actor 886 at `r3c3` and moves the household to `r4c4`, which uses a separate bank in the same currency. After moving native arrivals behind food/farm opening setup, the enabled `--migration` profile, gate-off profile and cross-bank arrival fixture all match every compared domain field and RNG. The focused credit fixture has only a Python labor-contract shift-ratchet residual (8.5h versus native 8.0h, plus its derived log); trace/schema parity and full gate parity remain open. |
| Chain immigration | `chain_immigration` | Sponsor eligibility, schedule, household size, identity/trait inheritance, transfers, citizenship and same-turn registration | The isolated 10-turn fixture matches sponsor choices, immigrant state, transfers, inventory, career fields, roster order, all compared domain fields and final RNG state; 20 sponsor decisions and 120 regional shuffle signatures match. A matching gate-off fixture configures an active schedule but produces no arrivals, decisions, domain differences or RNG differences. C++ refills the shared random cache before raw sponsor draws, initializes primary livelihood and start turn as Python does, and appends immigrants before same-turn shuffle rather than inserting them beside sponsors. A 100-turn `population_immigration` run (seed 2) matches all 9,718 compared domain fields and final RNG; serialization-level canonical state still differs in 167,984 fields, largely because native does not preserve Python runtime globals. |
| Birth benefits | `birth_benefits` | Apply government-configured baby bonuses and parental leave in Python phase order; pause grants and balances when disabled | Enabled and gate-off seeded two-turn birth fixtures both match all compared domain fields and RNG. The enabled case exercises a $50 bonus and $3 leave payments; the disabled case forces the same birth with no policy effects. Native resolves the citizen's nation government for fertility, citizenship, bonus, and leave policy, matching Python's `find_government_for_agent`; newborns enter the next census sample, matching Python's roster publication phase. A 100-turn `population_benefits` run (seed 2) matches all 9,628 compared domain fields and RNG, with 1,565 final actors. Larger conservation and additional nation-mapping fixtures remain. |
| Frontier claims | `frontier_claims` | Apply claims and settlement after migration according to existing rules | Enabled and disabled two-turn fixtures for successful adoption, repulsion and native displacement match every compared domain field and RNG. Repeated repulsion verifies ordered logs and casualty/promise memories. With six native residents, native claim code creates the same three dispossessed actors (matching IDs, traits, class and turn roster) and distributes the three refugees to the same adjacent wilderness tiles. Successful claims transfer the tile out of its wilderness schedule group, adopt active-region history bindings at the turn boundary, initialize identity factions and record reciprocal FX desk history through the regular closeout sampler without enabling FX trading. Claim-time non-trader wallet conversion uses the normal bank-backed FX helper; enabled and gate-off foreign-wallet fixtures match wallet, cash, every compared domain field and RNG. Claimants update the runtime citizen→government lookup as well as the serialized citizen set. Native fresh-province construction now creates the province, zero-capital bank, government and charity, seats their agents, updates nation/province schedule membership, and assigns the same province/city names as Python. Enabled and gate-off seed-2 foundation comparisons match all compared domain fields and RNG at two and ten turns. A same-nation, two-settler simultaneous-claim fixture matches all compared fields and RNG in enabled and gate-off runs at two and ten turns. A capacity-race fixture makes the first claim consume the last slot in a shared province and the second found a province; both gate states match through ten turns. Remaining: broader institution/bank/account checks, full identity/faction behavior, event/trace details and population conservation. Keep the gate disabled in combined profiles until all claim transitions pass. |

## Remaining population work, ordered by gate

These are slices of the existing gates above, not new runtime flags. Keep each
mechanic independently runnable through the existing `isolate:<gate>` profile
where available, and also verify it with the gate disabled. A slice is done
only when the comparator checks transition identities and ordering as well as
final totals; equal population counts alone are not parity.

1. **Migration decision parity and credit outlook** (`migration`). Complete the
   expected-profit vacancy outlook after the consecutive 20-turn loss window;
   use the shared credit policy for eligibility. Compare Python and C++
   candidate household order, selected buyer IDs, destinations, reason,
   household member order, reservations, jobs, and cash/deposit/loan changes.
   Add positive-outlook, negative-outlook, frozen-bank, exhausted-capacity,
   cooldown, destination-capacity, and gate-off fixtures. The comparator now includes
   `subsistence_journeys` and `subsistence_migration_log`; its latest seeded
   case first exposed differing selected household IDs; matching household
   insertion order removed the journey/log mismatch in the next comparison.
   A direct forecast fixture now compares the native corporate outlook against
   Python with positive and negative outcomes; the first comparison found and
   fixed an input-ask mismatch where zero-stock suppliers inflated native
   costs. The matched credit fixture now retains one hungry household, sets the
   source commons capacity to zero without changing land tenure, feeds other
   residents, and closes competing firms. Its target firm has enough cash for
   its current payroll but not the added vacancy; its selected workers give up
   their farm tenure so the Python operating outlook can evaluate the firm.
   With a positive outlook, both runtimes suppress actor 6's move; freezing or
   exhausting bank capacity makes both plan the move to `r0c4`. The
   negative-outlook control also moves actor 6 despite available capacity. RNG
   and journey records match. The credit fixture now matches food inventories,
   farm records and work allocation; only the labor-contract shift ratchet and
   derived shift history differ. The newly exercised C++ outlook path revealed
   that recipe inputs are serialized as enum objects, not dictionaries; native
   migration now reads the enum's `name` field directly and retains support for
   dictionary-shaped inputs. A separate
   cooldown fixture gives the second
   next-turn buyer a future migration timestamp; the unsigned C++ turn
   subtraction was corrected to match Python cooldown suppression, and both
   runtimes then select [6, 8, 9]. A zero-capacity destination fixture produces
   no journeys in either runtime. The funded-vacancy control now suppresses
   the same buyer in both runtimes, while frozen-bank, exhausted-capacity, and
   negative-outlook controls allow the move. Whole-domain state still differs
   in unrelated cash, bank settlement, farm, and history fields. The gate-off
   fixture matches every compared domain field and RNG while retaining the
   seeded journey. The cross-bank arrival fixture confirms matching location,
   origin zero-account retention, destination account absence and bank
   reference; after aligning arrival order behind food/farm opening, it also
   matches all compared fields and RNG. The fresh seed-2, two-turn
   `--migration` profile now matches all compared domain fields and RNG. The
   first divergence was a moved operator's source farm: Python created opening
   farms before arrivals, while native moved the household first. Native now
   follows Python's order. The focused credit-decision fixture now matches inventory, farm setup and
   work allocation. Its only residual is the separate labor-contract shift
   ratchet and derived history. Trace/schema parity remains open.
   The two-turn `isolate:migration` fixture now matches Python journey/log
   decisions after preserving rebuilt household order. A two-turn
   `isolate:household_lifecycle` comparison also exposed and fixed disabled
   disease-history shape; the profile now matches all compared domain fields
   and RNG. These short fixtures are regression checks, not the full gate
   completion criteria below.
   The two-turn `--wilderness` profile now also matches all compared fields
   and RNG after matching zero-valued commons activity records and the Python
   ordering between opening food initialization and dependent-need updates.
   The two-turn `population_benefits` fixture forces a birth, $50 bonus, and
   leave payment and now matches every compared domain field and RNG. Native
   government resolution follows the citizen's nation government for fertility
   and birth policy, and histories follow Python's pre-roster-publication census
   phase. A matched gate-off fixture now forces the same birth while preserving
   cash and leave state. Longer-run cash/population conservation and additional
   nation-mapping cases remain.
2. **Lifecycle transition parity** (`household_lifecycle`). Finish fixed-seed
   birth, infant-loss, aging, death, and succession fixtures. Assert each
   resident enters/leaves the roster once; employer, tenure, ownership,
   citizenship, household membership, wages, cargo, deposits, loans, and
   estates transition in Python phase order. Seeded no-heir and one-heir deaths
   now check deposit closeout, government and charity shares, bank totals,
   heir cash and inheritance income. A bankless ten-turn fixture also checks
   retained cash/inventory and unchanged death histories. Add per-death
   conservation for debt, inventory and liabilities, plus non-retained
   no-institution estate cases.
3. **Household food and wilderness** (`wilderness`, with `foraging`,
   `household_food`, and `household_lifecycle`). Compare household rebuilding,
   dependent food allocation, consumption, forage/access rights, starvation,
   mortality, census, and histories. Cover both established residents and
   arrivals/newborns; verify resident + journey population conservation and
   bankless estate handling.
4. **Chain immigration** (`chain_immigration`). The seeded ten-turn comparison
   now matches 20 sponsor decisions, all compared domain fields and final RNG;
   all 120 regional shuffle signatures match. A ten-turn gate-off fixture
   configures an active schedule but produces no arrivals, sponsor decisions,
   state differences or RNG changes. Extend targeted checks for household-size
   distribution, inherited identity/traits, citizenship/access and resident/
   journey conservation.
5. **Birth benefits** (`birth_benefits`). A two-turn fixture now verifies one
   birth, configured bonus, leave payments, fiscal/account transfers, history
   phase and RNG parity. A gate-off two-turn fixture also matches without
   changing treasury cash or leave state. Add additional citizen/nation
   mappings and longer-run population/cash conservation.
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
   province, with parity in both gate states through ten turns. Add broader
   population-conservation cases. Each slice needs an enabled and gate-off seeded comparison,
   checking actor identity/order, region ownership, citizen membership, money,
   bank equity, population and RNG. Do not enable the combined profile until
   all claim transitions are covered.
7. **Combined population profile.** A 100-turn `population_immigration` run
   (seed 2) matches all compared domain fields and RNG: 9,718 comparisons, no
   mismatches. It took 12.82 seconds native and 11.85 seconds Python with
   causal recording off (128 ms and 119 ms per turn). A 100-turn
   `population_health` run (same seed, recording off) now matches all 6,838
   compared domain fields and RNG; native took 15.94 seconds (159 ms/turn),
   Python 11.63 seconds (116 ms/turn). Both are under 0.5 seconds per turn in
   this setup, but native is slower than Python. A 100-turn
   `population_benefits` run matches 9,628 fields and RNG with 1,565 final
   actors; native took 15.81 seconds and Python 13.26 seconds. Canonical full-state
   comparison for `population_immigration` still reports 167,984 differences,
   mostly Python runtime globals and serializer-only fields; this is not full
   serialized-state parity. Remaining: checkpoint/resume, population and
   financial conservation, causal-recording-on timings, and average/p95
   measurements. Keep `<0.5s/turn where feasible` as a measured target, not a
   parity substitute.

## Implementation order

1. **Disease slice verified; preserve the RNG audit.** Native cache refill now
   occurs before the first resident shuffle, matching Python's first-use
   refill point. `isolate:disease` also activates the native disease system.
   A five-turn isolated comparison matches all 60 shuffle RNG signatures,
   end RNG state, disease records, and treatment spending. A one-turn
   `population_health_trade` comparison with route transmission matches disease
   state and RNG. Neutral tax history is appended only if fiscal settlement
   did not already write that turn's sample; both isolated comparisons now
   have no domain-field mismatches.
2. **Implement household migration.** Reuse `migration`. Native scheduled
   arrivals resolve after food/farm opening setup and before regional turns; native
   departures are planned after trade/forex using the Python viability rules,
   capacity reservations and deterministic destination tie-break. Seeded
   `--migration` and `--migration-planning` fixtures cover arrivals and
   subsistence failures. Funded-vacancy suppression now checks the career
   departure slot, payroll and input costs, accessible deposits and the current
   credit loss window through the shared `market_credit_limit` policy helper,
   avoiding a duplicate local interpretation of the 20-turn consecutive-loss
   rule. Native corporate outlook now excludes zero-stock suppliers when
   estimating input asks, matching Python's offered-supplier set; direct
   positive/negative fixtures pass. The integration fixture now has a
   decision-phase buyer: profitable outlook suppresses that buyer's move when
   credit is available, while frozen-bank and no-capacity variants permit the
   move. A gate-off fixture verifies that scheduled journeys and actor location
   remain unchanged with `migration` disabled. A cross-bank arrival fixture
   confirms destination-bank reassignment, origin zero-account retention, and
   cash parity with same-turn charity donations suppressed. The seed-2
   two-turn `--migration` and `--migration-off` profiles and cross-bank arrival
   fixture now match all compared domain fields and RNG after moving native
   arrivals after food/farm opening. Food inventories, farm assignment and
   work allocation now match in the focused credit-outlook fixture; only the
   separate Python labor-contract shift ratchet (and derived shift history)
   remains, as described above.
   Move household members together, detach employment, update
   citizenship and wilderness access, port deposits and currencies without
   creating or destroying value, and retain cooldown and journey fields. Keep
   frontier claims separately gated.
3. **Finish lifecycle and estates.** Complete wage arrears, cargo and parked
   goods, foreign-currency balances, nonlocal bank claims and heir/government/
   charity distribution. A death is a single transition: its roster, employer,
   tenure, company ownership, household, bank and history effects must not be
   repeated on later turns.

   Estate work is split into reviewable sub-slices under the existing
   `household_lifecycle` gate: (a) parked-goods escheat to the local government
   stock at the tile holding the goods; (b) route shipment reclamation to the
   export inventory that supplied it; (c) unpaid wage claims and foreign-wallet
   debt settlement; (d) cross-bank deposit and loan closeout (implemented;
   focused loan settlement verified); and (e) fixed-seed conservation and
   event-order comparison. No estate sub-slice introduces a
   second gate. If the world lacks a probate bank, preserve the existing
   bankless unclaimed-estate behavior.
4. **Finish wilderness and births.** Resolve remaining Python differences in
   access/customary rights, newborn setup and bankless estates. The newborn
   census phase now matches on a forced-birth fixture. Preserve the existing
   dependency set rather than adding another wilderness-only lifecycle flag.
5. **Harden immigration and benefits.** Compare turn schedules, event order,
   cash and food transfers, identity fields, citizenship, leave counters and
   same-turn actor-column registration in both enabled and disabled modes.
   Chain immigration now has an `isolate:chain_immigration` native profile and
   a seeded ten-turn comparator fixture with sponsor, transfer, roster, domain
   and RNG parity, plus a matching gate-off run. Birth benefits match enabled
   and disabled two-turn forced-birth fixtures; longer-run conservation checks
   remain.
6. **Run combined population verification.** Exercise the complete population
   profile for 100 turns and checkpoint/resume it. Track average and p95 turn
   time, marking whether causal recording is enabled; retain the target of
   less than 0.5 seconds per turn where feasible.

## Current implementation checkpoint (2026-11-24)

- The seed-2 100-turn `--migration` run now matches all 25,306 compared domain
  fields and RNG. Native core phases took 6.62 seconds; Python took 13.64
  seconds. Migrated residents retain the last active-region `_start_cash` and
  `_start_deposits` values because native now writes them at region opening,
  matching Python. `ActorOrder::save` serializes the current actor roster and
  explicitly queued unsynchronized actors, rather than reviving stale entries
  from the previous graph-list tail. The `--migration-off` and
  `--migration-cross-bank-arrival` two-turn controls also match all compared
  fields and RNG. This completes the first implementation-plan slice; the
  migration credit-outlook fixture still has its separately documented
  Python labor-contract shift-ratchet difference.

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
- The one-turn seed-2 starvation fixture kills actor 6 in both Python and C++;
  both remove the actor from the regional roster and append matching death and
  starvation histories. The paired `--population-starvation-death-off` case
  leaves that actor alive in both, with no death-history increment. After farm-opening alignment, the one-turn enabled death fixture has one
  `work_allocations` mismatch; actor death, roster and histories match and RNG
  is equal. The gate-off fixture matches all compared fields and RNG. No-heir
  and heir estate fixtures match the focused deposit closeout, bank totals and
  inheritance outcomes, but whole-domain checks still find cash-distribution
  differences (94 actor cash values plus cash histories/log and one work
  allocation in the no-heir case; one work-allocation field in the heir case).
  The ten-turn bankless estate case matches all fields and RNG.
- At two turns, the enabled fixture keeps the actor absent and records the
  same cumulative death histories in both runtimes; the gate-off control keeps
  the actor present and records no deaths. Final RNG still matches in both
  cases, which checks that estate/death handling is not repeated next turn.
- Estate cleanup removes dead actors' zero-balance deposit entries from all
  native bank dictionaries, matching Python. This eliminated the bank-deposit
  mismatches in the seeded death fixture; conservation with nonzero cross-bank
  balances remains a separate required check.
- The isolated wilderness run matches all compared actor fields, domain fields
  and RNG through 32 turns. Latest timing with full comparator instrumentation:
  Python 4.23 s total and native core phases 3.06 s total. This is not the
  combined 100-turn performance result, and comparator overhead is included in
  Python orchestration time.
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
  states. Foreign-wallet conversion and fresh foundation have enabled and
  gate-off parity fixtures; province identity/name, ownership, reciprocal desk
  histories and RNG match. Remaining: focused institution/bank assertions,
  broader identity/faction parity,
  population conservation, event/trace details and simultaneous claims.

## Phase ordering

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
