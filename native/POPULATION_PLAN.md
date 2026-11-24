# Native population mechanics plan

This plan completes population behavior in the C++ turn loop while preserving
the shared gameplay flag schema in `core/gameplay_schema.inc`. Each mechanism
must have an isolated native profile and a Python comparison before it is
included in a combined profile.

## Existing native population slice

`household_lifecycle` currently gates natural births, mortality, and farm
succession. Age is derived from the current turn and birth turn. Foraging runs
under its existing `foraging` gate. The current native
profile only covers the native loop's explicitly wired mechanisms, so this is
not yet complete Python population parity.

Implementation status: foraging has an isolated native profile and mortality
records death cause, turn, and region. Failed water-contaminated births update
the infant fatality history. A `population_health` profile applies the Python
disease mortality modifiers to diseases already present on actors. Disease
progression and parity comparisons remain outstanding.
The shared `birth_benefits` gate now controls native and Python baby bonuses
and parental leave. Native benefit transfers follow government policy, and
version 3 native snapshots upgrade with their former policy-controlled benefit
behavior enabled.
Chain immigration now has an independent shared gate and profile. Native
arrival records, sponsor cash and food transfers, citizenship, identity and
trait inheritance, and same-turn actor registration are implemented.
Company ownership now passes to the living descendant with the most cash, or
the earliest-hired living employee. A company without a successor dissolves
and releases its employees. Wage arrears during dissolution and the remaining
estate debt, cargo, and heir settlement rules are still outstanding.
Local bank loans now settle against the decedent's cash and deposits. Unpaid
principal transfers in equal shares to living descendants, or is removed from
bank liabilities when no heirs exist. Foreign-currency wallet repayment,
cross-bank tracing, wage claims, cargo, and final estate reconciliation remain.
The isolated wilderness profile rebuilds local households, shares household
food, consumes meals, records mortality, and preserves bankless estates as
unclaimed. Its schedule now keeps wilderness tiles out of settled processing
even when they belong to a province. The comparison fixture seeds an adult and
dependent on a stocked commons tile. Their tested food, hunger, energy,
population, forage, food-production, and GDP values match Python for one turn.
The one-turn native phase took 0.055 s and Python took 0.158 s. Full-world
comparison remains red because settlement roster and career-event order,
settlement work allocations, and tax-log lengths still differ. These timings
are smoke-check data, not a parity or performance claim.

## Work slices

1. **Finish births, deaths, and records.** Match Python eligibility, newborn
   initialization, citizenship and customary access, failed-birth food costs,
   infant fatality accounting, death causes, and exactly-once death records.
   Keep death cleanup within `household_lifecycle`, including employment,
   tenure access, farm succession, and graph roster synchronization.
2. **Complete estates after mortality.** Port company succession, wage claims,
   loan and other debt settlement, parked goods and route cargo, then heir,
   government, or charity distribution. Cover bankless regions and heirs whose
   runtime actor columns have not yet been appended. Keep these effects atomic
   with the death transition and conserve all assets and liabilities.
3. **Gate chain immigration.** Add `chain_immigration` to the shared schema.
   Port sponsor eligibility, interval, count, trait inheritance, asset
   transfers, citizenship, and same-turn registration. Disabled immigration
   pauses the intake clock and does not create residents.
4. **Gate birth benefits.** Add `birth_benefits` to the shared schema. Port
   baby bonuses and parental leave grants and payments in Python phase order.
   Preserve government policy as the source of eligibility and amounts. When
   disabled, do not start new leave or advance existing leave balances.
5. **Complete wilderness residents.** Implemented under the existing
   `wilderness` profile and its `foraging`, `household_food`, and
   `household_lifecycle` dependencies. The seeded wilderness household matches
   on the population and food outputs listed above. Settlement mismatches in
   the same whole-world run and checkpoint verification remain.
6. **Gate household migration.** Port `meso/migration.py` under the existing
   `migration` flag. Plan journeys after trade and forex, reserve destination
   capacity, and apply arrivals before local work on the next turn. Preserve
   IDs, household membership, employment, citizenship, bank portability,
   currency balances, movement restrictions, wilderness transitions, and
   journey cooldown. Keep frontier claims under `frontier_claims`.
7. **Integrate disease with mortality.** Add active-disease mortality
   modifiers and attribution to native mortality under `disease`, after
   verifying identical infection states. Port disease progression separately
   in Python phase order. Keep trade transmission controlled by its existing
   `trade_epidemic_spread` dependency on `disease`.

## Flag and profile rules

All switches and dependencies belong in the existing shared schema and
`core/world_config.py`. Increment the schema version when adding switches and
define an explicit upgrade rule for saved native snapshots. The exporter,
profile validator, and native flag validation must agree on each isolated
profile. A feature only enters a combined profile after its isolated parity
comparison passes.

The two proposed new flags are `chain_immigration` and `birth_benefits`.
Natural births and registered resident mortality remain under
`household_lifecycle`. Migration, wilderness, disease, and frontier claims
reuse their existing flags. Avoid adding a second gate for estate settlement,
which must follow a death when lifecycle is enabled.

## Verification and completion criteria

- For each slice, compare fixed-seed Python and native runs with the mechanism
  enabled and disabled. Compare actor IDs and per-turn events before aggregate
  totals.
- Reconcile every regional census against births, deaths, immigration, and
  migration. Internal migration must conserve world population.
- Reconcile cash, deposits, debt, inventory, and citizenship across birth,
  death, estate, and migration transitions.
- Run a 100-turn combined population profile and a checkpoint continuation.
- Report average and p95 turn duration and label whether full causal recording
  was enabled. Retain the existing target of less than 0.5 seconds per turn.
