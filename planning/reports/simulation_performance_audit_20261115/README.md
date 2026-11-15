# Simulation turn budget — 15 November 2026

Production implementation and repeated acceptance results are now documented in
[the implementation report](implementation/README.md). The investigation below
records the earlier baseline and prototype, before production changes.

The one-second target is not met. Repeated population scans are a substantial
avoidable cost: an isolated prototype halved native turn time without changing
the compared canonical economy. Repeated profitability forecasts and recording
remain large costs. Production gameplay code is unchanged in this investigation.

## Measurements

Default full 81-tile hex world, seed 4243, active elite planning, every gameplay
flag on. Fresh sequential Python 3.13.1 processes on this Mac. The server's
`step()` is timed, including its normal history pipeline; HTTP, browser work,
economic-inspector callbacks, map construction, census, profiles saved to disk,
and final state serialization are outside the measured steps.

Thirty-two turns per arm, with turns 30 and 32 profiled. Instrumentation distorts
latency, so those two turns are excluded from the native statistics below.
Detailed disk tracing is off in this comparison. No simulator was launched.

| Native step time | Baseline | Read-scope prototype |
| --- | ---: | ---: |
| Mean, 30 unprofiled turns | 3.933s | 1.933s |
| Median | 3.077s | 1.489s |
| p95 | 7.759s | 3.788s |
| Maximum | 8.895s | 4.655s |
| Under 1s | 0 / 30 | 5 / 30 |
| Mean, unprofiled turns within 23–32 | 6.918s | 3.367s |

By turn 32 the simulation has 1,378 people and 298 live corporations. The
prototype's average improvement is 50.9%; the late window improves 51.3%.
These are single ordered arms on one machine and seed, not a repeated campaign
or a guarantee for larger populations. A subsequent five-turn baseline averaged
3.47s versus 3.21s for the original first five, illustrating timing variation.

An older, pre-household-food-fix 100-turn unobserved run averaged 9.58s, with
p95 15.43s. It motivates testing late growth but is not paired with this prototype.

## What the prototype proves

`benchmarks/read_scope_prototype.py` patches query functions only during audited
read scopes. It shares the eligible-forager count and capacity within migration,
career proposals, and food-outlook queries. Migration also reuses each person's
food surplus. Existing loops retain their original order and exact formulas.
Career caches are disabled before `prepare_budgets` starts commitment. Nothing
persists across scopes; the original functions are restored before final capture.

Across 32 turns, 3,477,224 surplus requests needed only 42,614 actual computations.
406,372 forage requests needed 103,904 individual computations and 780 population
eligibility scans. This removes repeated observations rather than game mechanisms.

The complete canonical graph comparison covers **678,928 objects**. Only two raw
objects differ: a randomly generated treaty ID and its reference. The verifier
renames only declared treaty identities. Every other canonical value and object
ordering matches exactly. Per-turn actor counts, economic metrics, Python and
NumPy random streams, settings, and flags match. Both runs have no cash violations.
This is an end-state and census check, not a comparison of every intermediate
decision or causal trace; later acceptance must cover those too.

Three boundary tests pass: eligibility scans are shared; reads refresh after
scope exit or explicit invalidation; patches are restored after an exception.
This benchmark uses temporary patches to test the idea. Production should use
explicit local observation objects, with read scopes visible in the call graph.

## Remaining costs and implementation order

Profile values below are **instrumented cumulative seconds**, not native
latency. Parent and child rows overlap and must not be added together.

| Function at turn 32 | Calls, baseline → prototype | Profile seconds, baseline → prototype |
| --- | ---: | ---: |
| `migration.run_migrations` | 1 → 1 | 10.487 → 0.597 |
| `career_transitions.step_careers` | 24 → 24 | 9.683 → 6.637 |
| `agriculture.seed_gap` | 179,735 → 16,084 | 5.693 → 0.494 |
| `households.demand` | 337,126 → 202,717 | 7.681 → 4.472 |
| `credit_policy.assessment` | 2,285 → 2,285 | 11.113 → 11.274 |
| Full profiled turn | 1 → 1 | 30.446 → 16.800 |

1. **Ship bounded observation scopes first.** Start with migration's fixed
   rosters, household lookup, forage capacity and food surplus, then career
   proposals and food outlook. Keep migration's reservation accounting live;
   discard observations before employment, rights, food, or cash changes.
   The prototype demonstrates the combined opportunity; it does not isolate
   the speedup of each scope. Commit and verify each production change separately.

2. **Separate credit eligibility from expensive evidence construction.**
   `funding_quote → credit_limit → assessment → expected_result` repeatedly
   forecasts an applicant's livelihood. Issuance then calls `credit_limit` and
   `assessment` again. `household_economics.operating_outlook` repeatedly calls
   `funded_sales → household_baskets → household_plan`. On turn 32 this builds
   183,929 household plans; credit assessment accounts for roughly two-thirds
   of the remaining instrumented time.

   First investigate a simpler numeric-limit calculation: for an available,
   nonclosed actor still within the 20-consecutive-loss-turn grace window,
   the current formula returns lending capacity regardless of the forecast.
   A numeric quote need not build an unused forecast. Preserve availability
   checks and the existing post-grace profit/interest limit. Full assessments
   still need the same evidence and reasons when recorded or actually used.
   This algebraic simplification is a candidate, not yet implemented or proven.

   Next, pass one household basket/market observation through immutable proposal
   windows, using the existing optional `baskets` parameter in `funded_sales`.
   Recompute at cash, deposit, inventory, household, or price changes. Actual
   withdrawals and loans must still use current bank balances. Do not reuse a
   pre-withdrawal assessment blindly: deposits and debt costs have changed.
   Preserve profitable-plan eligibility and the consecutive 20-turn loss clock.

3. **Batch household and agricultural observations.** `households.demand`
   repeatedly sums family needs/stocks and scans farms for reserve eligibility.
   `seed_gap` rebuilds the entire living-actor map and scans every farm per
   queried person during planting phases. Build local actor and farm/funder
   indexes once per read stage; share household needs once per household there.
   Account for harvest/planting, crop closure, seed use, farm control, company
   ownership/closure, deaths, and household changes. The prototype already cuts
   much of migration's seed work; avoid counting that benefit twice.

4. **Measure and reduce recording overhead with coverage preserved.** In a
   separate sequential five-turn check, tracing off averaged 3.473s and tracing
   on 4.396s: about 0.922s extra per turn, or 26.6%. Both economic metric and RNG
   digests match; full canonical states were not compared for this short check.
   This is an early-world estimate, not late-game overhead. Profile event
   construction, repeated input snapshots, encoding and writes separately;
   reuse unchanged inputs and batch encoding/writes while retaining event
   order, causes, querying, and full debugging coverage. Turning recording off
   alone cannot meet the target: the core timing already exceeds it.

5. **Re-profile before lower-priority work.** After those changes, examine
   market good/actor loops, recent-sale scans, account-history queries, and UI
   snapshot cost only if they remain material. `funded_sales` repeatedly scans
   retained sales events and builds buyer maps. A sales index must respect
   pruning of event history, or forecasts change. Elite bounded search itself
   is not the leading hotspot in these profiles. Parallel turn execution is
   a poor first step: trades, credit and employment depend on sequential state.

## Acceptance for the one-second target

Use multiple fixed seeds over at least 100 turns, including planting and harvest,
growth and expansion. First run ordinary timing arms sequentially; use separate
profile runs to avoid perturbing the latency sample. Compare the canonical
economy, both random streams, decisions, loan outcomes, cash and food accounting.
Include a representative recording-on run and the actual web step/snapshot path.
Report per-turn time, median, p95 and maximum; do not accept a fast early average
while later turns exceed the target. Recheck scaling with population and firm
counts. No finite benchmark can establish a hard bound for arbitrary world sizes.

For the measured late window, this prototype still needs about 3.4× improvement
in mean time, before additional recording/UI costs. The remaining credit work is
large enough to justify the next experiment, but sub-second performance has not
been established. Keep the initial production scope small and remeasure each step.

## Reproduction and evidence

Run from the repository, substituting the local Python environment path. Run
each arm sequentially, with the same environment and no other simulation active.

```sh
env PYTHONPATH=. PYTHONHASHSEED=0 MPLCONFIGDIR=/private/tmp/engineering-mpl \
  SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  /Users/sli/Code/venv/bin/python -m benchmarks.profile_turn_budget \
  --turns 32 --profile-turns 30 32 --state --output tmp/budget-baseline

# Repeat with --prototype read-scans and a different --output directory.
env PYTHONPATH=. MPLCONFIGDIR=/private/tmp/engineering-mpl \
  /Users/sli/Code/venv/bin/python -m benchmarks.compare_turn_budget \
  tmp/budget-baseline tmp/budget-read-scans --output tmp/budget-proof.json

env PYTHONPATH=. MPLCONFIGDIR=/private/tmp/engineering-mpl \
  /Users/sli/Code/venv/bin/python -m unittest tests.test_read_scope_prototype -q
```

For the recording check, run the budget tool twice with `--turns 5`, once with
`--trace` and once without, into separate output directories. Do not add
`--profile-turns` there. Production runs normally enable recording by default.

`summary.json` retains timings, digests, settings and compact profile evidence.
`verification.json` retains the strict paired-state proof. Raw `.prof` files and
large state dumps remain in ignored `tmp/performance-budget/`. Benchmark source
and tests are committed; no gameplay flags or production files changed.
