# Production performance results

The original audit's 32-turn average target is met in two fresh sequential runs:
**0.851s and 0.836s per turn**. Every gameplay flag is enabled, with active elite
planning and the same seed 4243 / 81-tile hex world. All 32 turns are unprofiled.

**Full causal recording remains above the target: 2.055s per turn.** It is still
the web server default. No recording setting or server default was changed.
The sub-second acceptance applies to the recording-off setup used in the audit;
it does not establish a sub-second default web client or HTTP round trip.

| Native timing | Acceptance | Fresh repeat | Full recording |
| --- | ---: | ---: | ---: |
| Turns timed | 32 | 32 | 32 |
| Mean | 0.851s | 0.836s | 2.055s |
| Median | 0.746s | 0.744s | 1.897s |
| p95 | 1.282s | 1.228s | 2.935s |
| Maximum | 1.413s | 1.357s | 3.432s |
| Turns below one second | 22 | 22 | 0 |

The last ten turns in the acceptance run average 1.174s. This is an average
target, not a guarantee that each later turn finishes within one second. Larger
worlds, other seeds, 100-turn growth and connected-client snapshot work still
need their own timing campaigns. Construction, census and diagnostic state
serialization are outside step timings. Normal server history work is included.

The original audit measured 30 unprofiled turns; turns 30 and 32 were profiled.
Comparing those exact 30 turn numbers gives **3.933s → 0.818s**, a **4.81× speedup**.
The acceptance figures above include all 32 turns, with no profiled exclusions.

## Changes

- `core/read_observations.py` bounds observations by their dependencies. Full
  read-only stages share all observations. Financing stages share physical facts
  while each nested assessment gets fresh wallet observations. Marked stages
  end before inventory, roster, rights, work or price changes. Runtime caches are
  excluded from saves and the canonical economic graph.
- Migration, career proposals and food outlook reuse forage eligibility, food
  surplus, household needs and farm facts. Migration also builds offers once and
  preserves the original family and sum order; reservations remain live.
  Career commitments start after their observation scope ends.
- Numeric credit limits avoid forecasting when the existing grace, sovereign,
  or recorded-profit rule already fixes capacity. Post-grace expected-profit
  limits and interest calculations remain. Full recorded loan assessments retain
  their reasons and evidence. Unrecorded loans skip unused explanations.
- Farm queries share living-actor, operator, planting-demand and seed-obligation
  indexes within fixed stages. Private claim totals refresh between stages.
  Bank repayments and other cash changes do not invalidate physical facts.
- Household basket allocation is separated into complete immutable inputs and
  pure arithmetic with a bounded cache. Every result gets independent mutable
  orders. Prices, stock, available budgets, reserves, tie order and rounding are
  retained. No actor or live wallet is retained by the arithmetic cache.
- Sector scans share latest-sale and buyer indexes, retain every sector
  evaluation, reuse input supply and avoid evaluating empty offers or demand.
  Forecasts skip unused budget work for households not ordering that good.
  Indexed histories refresh after pruning and retain out-of-order sale handling.
- Journal retention filters only the potentially evicted prefix, retaining the
  same ordered tail and protected current-turn entries. Markets avoid building
  unused zero-order explanations when no recorder consumes them.

The changes introduce no new gameplay exception, reduced search horizon,
decision sampling, disabled mechanism, or persistent whole-turn forecast cache.
The 20-consecutive-unprofitable-turn rule and profitable recovery eligibility
remain the same.

## Correctness and checks

The strict comparison against the pre-optimization baseline passes for **678,928
canonical objects**. Only a generated treaty ID and its reference differ before
the verifier's declared identity normalization. Every other canonical value and
object ordering matches. All 32 actor/firm censuses, economic metrics, both random
streams, settings and gameplay flags match. Cash audit violations are empty.

The fresh repeat and full-recording run also have identical final metric, RNG
and configuration digests. Their full graphs were not separately compared.
The graph proof is an end-state and census check, not a comparison of every
intermediate trace event. It uses the existing canonical-state normalization.

Regression coverage includes scope exit and exception cleanup; current cash
after financial writes; moved farm and paid-claim observations; changed basket
prices/stocks and result mutation isolation; latest and pruned sales history;
credit grace boundaries; food purchasing; farming; planning; journal retention;
recorded bank closing; and save continuation in fresh processes.
The exact final test count and command are retained in `validation.txt`.

Two crop-credit journal tests already fail on audit revision `3400785`, expecting
missing `crop_lien_settlement` and `crop_share_rent` journal rows. Their failures
were reproduced with the original changed modules reloaded from that revision;
they are not claimed as passing or repaired by this performance work.

A JSON encode/decode replacement for trace capture was slower on 20,000 real
rows (0.340s versus 0.220s) and was discarded. Collector pauses averaged 0.043s
per turn in a diagnostic run; collection policy was left unchanged.

## Reproduction and artifacts

Gameplay revision: `9e88d30`, branch `codex/simulation-performance-audit`.
Use the same Python 3.13.1 environment, seed and hash seed; run arms sequentially.
No HTTP server, browser or iOS simulator is needed.

```sh
env PYTHONPATH=. PYTHONHASHSEED=0 MPLCONFIGDIR=/private/tmp/engineering-mpl \
  SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  /Users/sli/Code/venv/bin/python -m benchmarks.profile_turn_budget \
  --turns 32 --state --output tmp/performance-acceptance

env PYTHONPATH=. MPLCONFIGDIR=/private/tmp/engineering-mpl \
  /Users/sli/Code/venv/bin/python -m benchmarks.compare_turn_budget \
  tmp/performance-budget/baseline tmp/performance-acceptance --changed-source \
  --output tmp/performance-acceptance-proof.json
```

Repeat into a new output directory without `--state` for a fresh timing check;
add `--trace` for the recording-on check. Use `--profile-after` for an extra
profiled turn after the comparison boundary, leaving the timed 32 turns intact.
`--gc-stats` adds collector diagnostics without altering collector policy.

`summary.json` retains every acceptance timing, configuration and digest plus
iteration summaries. `verification.json` retains the strict graph proof. Large
state files and raw profiles remain in ignored `tmp/performance-budget/`.
