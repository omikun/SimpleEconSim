# Native population mechanics: plan and status

## Current implementation plan

This is the execution order for the remaining population parity work. Keep the
existing gameplay gates; do not add a second flag layer.

1. **Completed: migration transition parity.** Roster serialization and
   region-opening cash/deposit snapshots match Python across the seed-2
   100-turn run and gate-off/cross-bank controls. The latest run matches
   all 25,306 compared fields and RNG (native 7.15s, Python 14.05s).
2. **Food and farm opening parity is implemented.** Native now prepares and
   saves seeded farm operations before `ensure_operations`, even when crop
   production is off, matching Python food preparation without overwriting
   opening grain or seed reservations. New native farm rows serialize a null
   `employer_id` explicitly. The seed-2 migration-planning credit fixture now
   matches food inventories, farm stocks, work allocation, cash, banks and
   charity. Native now runs a shared firm-contract step at turn opening: it
   enforces legal workday caps, applies Python's half-hour expansion rule and
   updates employee shifts and labor agreements. The profitable credit fixture
   now matches all compared fields and RNG, including firm 1096's 8.5h shift and
   derived history; the exhausted-capacity and migration-off controls also
   match. The negative-outlook decision still moves the same household, but its
   wider state diverges because Python's opening payroll funding/layoff phase
   leaves one worker while native retains three. That generic payroll phase
   remains labor parity work. Seed-2 `--migration`, `--migration-off`, and
   `--migration-cross-bank-arrival` short controls still match all compared
   domain fields and RNG. The planner credit fixture remains pending the
   shared labor behavior.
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
| Birth, aging, mortality, death cleanup, succession | `household_lifecycle` | Eligibility, newborn state, citizenship/access, infant loss and death records; clean employment, tenure and ownership exactly once | Core birth/mortality and basic succession run natively. Newborns are registered for later same-turn phases. Enabled death, gate-off death, no-heir estate, one-heir estate and ten-turn bankless-estate fixtures now match every compared field and RNG. Work snapshots retain pre-death farm operators even when succession updates the live farm record later that turn. Native water-contamination infant mortality records the failed-birth food cost in `food_accounts`; the focused fixture matches 59 losses, their order and semantic transaction fields, fatality history and RNG. Food-account event IDs differ because Python records earlier transactions native does not yet emit; full ledger-prefix parity remains. Age is derived from turn and birth turn; the age-14 eligibility fixture now confirms an age-14 livelihood entry and no entry at age 13 with full domain/RNG parity. Wage details and company ownership succession now match for no-heir and heir estates. Broader succession, cargo and long-run conservation cases remain. |
| Estate closeout | `household_lifecycle` | Settle cash, deposits, loans, wages, cargo and heirs atomically on death; conserve assets and liabilities | Parked goods escheat, queued route cargo returns to export stock, foreign wallets repay matching loans, wage claims pass to descendants/probate, and cross-bank deposits are settled. No-heir and one-heir fixtures match probate/deposit transfers, bank totals, government income and heir cash. Wage detail rows track inherited value and beneficiary rows; heir/probate detail, balances, claim maps and RNG match. Company ownership passes to an heir or earliest-hired employee, with corporation status matching Python. A route/parked-cargo estate fixture forces the full $20 heirless-debt waterfall ($5 capital, $5 deposit haircut, $5 treasury, $5 residual loss); enabled and gate-off comparisons match all compared fields and RNG while trading is disabled. A one-heir $200 debt fixture verifies repayment and the $150.20 loan balance transferred to the heir. Bankless wilderness estates retain the deceased owner's cash and goods outside the roster, matching the ten-turn Python run. Fixed a double count where deposit probate income was also credited as hand-cash; this had funded an erroneous $15 welfare transfer. Remaining: broader end-to-end asset/liability conservation and other succession combinations. |
| Household food and wilderness life | `wilderness` plus dependencies `foraging`, `household_food`, `household_lifecycle` | Rebuild households, share/consume food, forage, record population and mortality; use bankless estate rules | Household membership now rebuilds before active-region work/foraging, and gated household food allocates before meals. Actor state and RNG match through 32 wilderness turns (29,068 fields) and the seed-2 100-turn run (14,002 fields, 1,299 actors); native phase time is 10.624s with recording off. Wilderness class history counts living residents under the existing `serf` key. Hunger histories retain the pre-life-cycle resident sample, matching Python when deaths leave the finalized roster before logging. Fixed zero-valued commons activity snapshots and first-turn dependent-need initialization order. Per-turn food/work metrics reset at turn opening; saving is state-neutral. Uninterrupted/split-resume/save-every-turn wilderness continuation matches state, caches and ordered events. Serialized runtime globals remain different; full-world settlement parity remains. |
| Disease exposure and mortality | `disease`; route spread also requires `trade_epidemic_spread` | Apply onset risks in the health phase, medical treatment, disease records and mortality modifiers | Disease runs after meals, births, deaths, welfare and roster synchronization. Onset, treatment and provider selection use Python's shuffled resident order. Fixed-seed `--disease` matches all compared domain fields, treatment spending and RNG across five turns; all 60 regional shuffle signatures match. `--population-health-trade` matches all compared domain fields and RNG for one turn with route transmission enabled. A 100-turn `population_health` run initially found that native disease-fatality histories stayed at zero despite disease-attributed deaths; the counter is now gathered from death causes and sampled per turn, and all 6,838 compared fields plus RNG match. Neutral tax history now appends only when fiscal settlement did not record a sample, removing the duplicate zero entry. Pollution revolt IDs retain Python's set representation. |
| Household migration | `migration` | Resolve scheduled arrivals before local work; plan moves after trade/forex, reserve destination capacity, carry household and financial state, enforce restrictions and cooldown | Native arrivals have been exercised on a serialized input: actor 4 moved from `r0c3` to `r0c4`, and the source journey cleared. Two-turn seeded planning matches journey decisions after candidate order was aligned to Python's household insertion order. Corporate expected-profit outlook matches Python in positive ($61) and negative (-$30,006) direct fixtures; household outlook matches ($15.97). A matched single-household decision fixture now proves credit affects migration: with a positive vacancy outlook and available bank capacity, actor 6 stays; with the bank frozen or capacity exhausted, actor 6 moves to `r0c4`; a negative outlook with capacity available also moves the same household. Python and C++ journeys and RNG match in all cases. The fixture feeds and shelters other households, closes alternative companies, gives the target firm $30 for its existing payroll, and removes its selected workers' farm tenure, so only vacancy financing controls the target decision. The newly reachable outlook path exposed and fixed C++ decoding of recipe input goods stored as enum objects. A cooldown fixture gives the second next-turn buyer a future migration timestamp; both runtimes suppress that buyer and select [6, 8, 9]. A zero-capacity destination fixture yields no journeys in either runtime and matching RNG. A two-turn `--migration-off` fixture leaves actor 6 at `r0c3` with its scheduled arrival intact in both runtimes; all compared domain fields and RNG match. A two-turn cross-bank arrival fixture deposits $40 for actor 886 at `r3c3` and moves the household to `r4c4`, which uses a separate bank in the same currency. After moving native arrivals behind food/farm opening setup, the enabled `--migration` profile, gate-off profile, profitable credit fixture and exhausted-capacity control match all compared domain fields and RNG; firm shift now matches at 8.5h. The negative-outlook fixture still has a broader payroll layoff difference: Python keeps one worker, native keeps three, producing two employee/social-class/history mismatches despite matching the migration decision and RNG. Trace/schema parity and full gate parity remain open. |
| Chain immigration | `chain_immigration` | Sponsor eligibility, interval and arrival count, identity/trait inheritance, transfers, citizenship and same-turn registration | The isolated 10-turn fixture matches sponsor choices, immigrant state, transfers, inventory, career fields, roster order, all compared domain fields and final RNG state; 20 sponsor decisions and 120 regional shuffle signatures match. The comparator now explicitly checks immigrant IDs, parents, inherited nation/currency/livelihood, scalar traits, identity, bigotry, access field and citizenship. The 10-turn enabled run conserves 3,543 starting population plus 20 immigrants; the gate-off control creates none while matching 63 ordinary births across runtimes. A 100-turn `isolate:chain_immigration` run now matches all 31,909 compared fields and final RNG, creates exactly 200 immigrants, and grows total population from 3,543 to 3,743 in both runtimes. Native phase time is 5.071s, Python wall time 12.41s, causal recording off. Canonical full-state comparison still differs in 14,760 fields, mostly Python runtime globals. C++ refills the shared random cache before raw sponsor draws, initializes primary livelihood and start turn as Python does, and appends immigrants before same-turn shuffle rather than inserting them beside sponsors. The 100-turn `population_immigration` profile also matches all compared domain fields and RNG. Remaining targeted work: configured arrivals-per-interval and sponsor-selection coverage, fuller resident/journey conservation and combined-profile checkpoint coverage. |
| Birth benefits | `birth_benefits` | Apply government-configured baby bonuses and parental leave in Python phase order; pause grants and balances when disabled | Enabled and gate-off seeded two-turn birth fixtures both match all compared domain fields and RNG. The enabled case exercises a $50 bonus and $3 leave payments; the disabled case forces the same birth with no policy effects. The comparator checks newborn ID, parent, inherited nation/currency/livelihood, scalar traits, identity, bigotry, access field and citizenship under the selected policy government in both cases. Native resolves the citizen's nation government for fertility, citizenship, bonus, and leave policy, matching Python's `find_government_for_agent`; newborns enter the next census sample, matching Python's roster publication phase. A 100-turn `population_benefits` run (seed 2) matches all 9,629 compared domain fields and RNG with 1,565 final actors. Native phase time is 14.15s (0.141s/turn) and Python wall time is 13.32s, with causal recording off. The forced newborn check is exercised in enabled and gate-off two-turn fixtures; no fixture-created newborn remains alive at turn 100. Larger cash/population conservation and additional nation-mapping fixtures remain. |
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
   and journey records match. The profitable credit fixture now matches all compared domain fields,
   including the firm contract shift and derived history. Its exhausted-capacity
   control also matches. The negative-outlook control reaches the same migration
   choice but still diverges in payroll layoffs and employee social classes.
   The newly exercised C++ outlook path revealed that recipe inputs are
   serialized as enum objects, not dictionaries; native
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
   follows Python's order. The focused profitable credit-decision fixture now matches all compared
   domain fields and RNG after native added the shared firm-contract ratchet.
   The exhausted-capacity and migration-off controls also match. The negative
   outlook still differs in Python's payroll layoff result (one worker versus
   three in native); implement the generic opening payroll credit/layoff phase
   through the shared credit policy instead of adding a migration-specific fix.
   Trace/schema parity remains open.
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
2. **Lifecycle transition parity** (`household_lifecycle`). The fixed-seed
   infant-loss fixture passes semantic transaction, mortality, order and RNG
   comparisons. Age-14 entry and age-13 ineligibility also match. Next cover
   succession variants. Assert each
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
   The one-heir fixture now seeds $200 of debt against $150 available in estate
   cash and deposits; both runtimes use the estate funds for repayment and pass
   the remaining principal to the heir. Bank liabilities and heir loan
   principal match ($150.20 after interest), as do all compared fields and RNG.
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
   citizenship/access and resident/journey conservation instead.
5. **Birth benefits** (`birth_benefits`). A two-turn fixture verifies one
   birth, configured bonus, leave payments, fiscal/account transfers, history
   phase, newborn identity/traits/access/citizenship and RNG parity. A gate-off
   two-turn fixture also creates the same newborn and matches parent, inherited
   state and citizenship without changing treasury cash or leave state. Add
   additional citizen/nation mappings and longer-run population/cash
   conservation.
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
7. **Combined population profile.** The latest seed-2 100-turn runs with
   causal recording off match all compared domain fields and RNG: `population_immigration`
   9,718 fields (12.80s native, 11.62s Python), `population_health` 6,838
   fields (14.94s native, 11.61s Python), and `population_benefits` 9,628
   fields with 1,565 final actors (15.47s native, 12.79s Python). Native is
   slower than Python in these profiles, though each remains below 0.5s/turn.
   Canonical full-state comparison for `population_immigration` still reports
   167,984 differences, mostly Python runtime globals and serializer-only
   fields; this is not full serialized-state parity. Remaining: checkpoint/
   resume, population and financial conservation, causal-recording-on timings,
   and average/p95 measurements. Keep `<0.5s/turn where feasible` as a measured
   target, not a parity substitute.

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
   arrivals after food/farm opening. The profitable credit-outlook fixture and
   exhausted-capacity variant now match all compared fields after native added
   the generic firm-contract ratchet. The negative-outlook variant still needs
   Python's opening payroll credit/layoff phase; its migration choice matches,
   while employee count, social classes and derived histories differ.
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
  fields and RNG. Native core phases took 7.15 seconds; Python took 14.05
  seconds. Migrated residents retain the last active-region `_start_cash` and
  `_start_deposits` values because native now writes them at region opening,
  matching Python. `ActorOrder::save` serializes the current actor roster and
  explicitly queued unsynchronized actors, rather than reviving stale entries
  from the previous graph-list tail. The `--migration-off` and
  `--migration-cross-bank-arrival` two-turn controls also match all compared
  fields and RNG. The profitable migration credit-outlook fixture now also
  matches its labor-contract shift; the negative-outlook payroll layoff
  difference remains in the open labor parity work.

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
   to its owner, matching all compared fields and RNG. Remaining: wage-arrears
   liquidation/write-off and labor trace parity. Do not special-case migration
   fixtures.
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
  61 and 62 are released while employee 60 stays, matching Python. Remaining
  labor parity: liquidate wage arrears on company closure and match corresponding
  trace records. Keep funding requirements aligned with Python's
  `contractual_payroll` calculation. Implement these via shared credit and
  closeout rules, not migration fixture conditions.
- The seed-2 100-turn `--population-immigration` run after the contract ratchet,
  payroll funding and insolvency closeout compares 9,718 fields and RNG exactly.
  Native phase time is 11.943s and Python wall time is 11.82s, with causal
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
