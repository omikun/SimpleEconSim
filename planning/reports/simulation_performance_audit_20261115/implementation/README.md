# Full-recording performance results

The requested **under-one-second average over 32 turns, including full causal
recording**, passes in two fresh sequential processes: **0.976s and 0.989s**.
The earlier recording-off acceptance is superseded by these recording-on runs.
The full-recording baseline averaged **2.086s**, giving a **2.11–2.14× speedup**.

| Unprofiled native step timing | Full-recording baseline | Acceptance | Fresh repeat |
| --- | ---: | ---: | ---: |
| Turns timed | 32 | 32 | 32 |
| Mean | 2.086s | 0.976s | 0.989s |
| Median | 1.961s | 0.893s | 0.900s |
| p95 | 3.035s | 1.459s | 1.480s |
| Maximum | 3.545s | 1.608s | 1.623s |
| Turns below one second | 0 | 19 | 19 |
| Last ten turns, mean | 2.827s | 1.304s | 1.317s |

This meets an **average** target. Later turns still exceed one second. Larger
worlds, other seeds and 100-turn growth need separate measurements. These are
`SimServer.step()` timings: gameplay, normal server history, complete causal
capture/compression/writes and checkpoint waits are included. Both acceptance
runs also charge a final full garbage collection inside turn 32. There are no
profiled or sampled exclusions, deferred recording jobs, or deferred final GC.
Construction, census, diagnostic state export, HTTP responses, rendering and the
separate optional economic-inspector recorder are outside this measurement.

## Workload and unchanged behavior

Both runs use seed **4243**, **81 hex tiles**, **all 46 gameplay flags enabled**,
and **active elite planning** with the original limits: three decisions,
four-turn horizon, 200 states, 2,000 world states and two replans. Population
ends at 1,378 and live firms at 298. The 20-consecutive-unprofitable-turn credit
rule and expected-profit eligibility remain unchanged. No mechanism, search
horizon, decision, diagnostic event, or history observation was removed.

The strict baseline comparison covers **678,928 canonical objects**. All 32
actor/firm/population censuses, economic metrics, Python and NumPy random streams,
settings and flags match. Cash audit violations are empty. Generated recording
prefixes and the one declared treaty identity are normalized; sequence suffixes,
amounts, types, ordering and every other canonical value remain exact.

The complete recording comparison independently verifies both hash chains and
all **32 checkpoints**, then compares **939,227 expanded logical events** from
**896,474 stored records**. All decision evidence, causal references and values
match. Only declared recording/treaty/construction/intent identities are renamed;
checkpoint hashes are verified against each file before their values are excluded
from cross-file equality. The original baseline's extra profiled turn is excluded
using its recorded turn-32 byte boundary, not by trusting the current file end.

## Implementation

- Bound observations to stages with stable inputs. Financing may change wallets,
  so physical facts are shared while each financial assessment gets fresh cash
  observations. End scopes before stock, workforce, rights, price or order writes.
- Reuse immutable basket arithmetic and forecast views, published household order
  books, regional sales/input observations, crop forecasts and trader input quotes.
  Hoist quote metadata, family indexes and pending-case indexes. Preserve original
  sum and transfer order, reasons, rounding, current budgets and mutable public
  order results. Journal retention keeps the same ordered rows with fewer copies.
- Capture ordinary events once as immutable JSON. Keep census/coverage column
  packets, old format readers, strict finite-number/type checks and the public
  canonical JSON contract. The optional pinned `pyrjson` encoder preserves the
  Python fallback, including unusual compatible values and error paths.
- Compress immutable frames on one worker, with at most four bounded payloads.
  The main writer retains frame order, CRCs, digest/count chains and file offsets.
  Checkpoints, queries, digest reads, publication and close drain pending work.
  Finalization tests cover cyclic writers, worker-side finalization, failures,
  partial final packets and interpreter shutdown.
- Optional CPython helpers accelerate dispatch, scoped observations, agent
  extension attributes and food inventory reads. Economic rules and arithmetic
  stay in Python. Class-layout caches contain no actor values, invalidate after
  type mutation, and honor custom inventory descriptors/attribute readers.
  One loader checks the compiled source stamp before installing any helper;
  missing or stale binaries use Python. Checkpoint manifests also check C source.
- Central runtime settings use allocation threshold **56,000**, retain generation
  thresholds **10/10** and keep collection enabled. Thread scheduling uses
  **0.0001s** so the bounded compressor resumes promptly during event bursts.

## Costs and compatibility

The acceptance trace is **105.1 MB**, versus **79.5 MB** at baseline (**32.1% more
storage**). This trades compression ratio for latency while retaining all evidence.
Packets remain bounded by 512 KiB and JSON batches by 1,024 rows; at most four
compression payloads are pending. Simulation peak RSS before diagnostic state
export is about **522 MB**. Exporting the large verification state takes extra
memory and time outside the measured steps.

The new captured-JSON packet is version 3 inside the existing V5 container.
The updated reader still reads old recordings; older readers do not understand
this newly introduced packet. Default V5 compression is level 1, with explicit
level overrides retained. Legacy V3/V4 behavior is retained.

The accepted performance uses **CPython 3.13.1**, the built optional read helper
and **pyrjson 0.4.0** in the existing environment. Python fallbacks are supported
and tested but do not establish this performance target. Rebuild the helper after
changing its source or upgrading Python; the binary is intentionally not committed.

## Validation

**192 focused tests pass**, covering scopes and mutations, native/Python read
contracts, type mutation, stale/missing helpers, recording/finalization, household
orders, food/relief, markets/routes, career decisions, account retention, credit
rules and web checkpoints continuing across fresh processes. **99 additional
checks pass with the native helper blocked**, exercising the Python fallback.
`git diff --check` passes.

These are focused regression results, not a claim that the entire repository is
green. Two market-auction fixture errors were reproduced with the pre-change
`c97fc9b` market module: missing mock actor IDs and missing mock region agents.
The separate native-desktop checkpoint test fails on the existing missing
`NativeSimulation.gameplay_flags` interface; its adapter is unchanged from
`c97fc9b`. Seven trace/wilderness expectations also fail in the old column-capture, level-6
control; their output is retained in the current validation file. Two crop-journal
failures on audit revision `3400785` remain in the historical validation. None of
these checks is claimed repaired or passing by this performance work.

## Reproduction and artifacts

Branch: `codex/simulation-performance-audit`. Production source is committed
through **969871d**. Both accepted runs have identical gameplay, recording, C
source and compiled-binary signatures; full signatures are in the summary.
Run processes sequentially without concurrent profiling or comparison jobs.

```sh
# Use the same interpreter for dependencies, building, tests and the simulation.
python -m pip install -r requirements-performance.txt
python setup_native.py build_ext --inplace

env PYTHONPATH=. PYTHONHASHSEED=0 MPLCONFIGDIR=/private/tmp/engineering-mpl \
  SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  python -m benchmarks.profile_turn_budget \
  --turns 32 --trace --state --final-gc --gc-stats \
  --output tmp/performance-budget/full-recording-acceptance

# Repeat the same command with a fresh output directory.
env PYTHONPATH=. PYTHONHASHSEED=0 \
  python -m benchmarks.compare_turn_budget \
  tmp/performance-budget/recording-baseline \
  tmp/performance-budget/full-recording-acceptance --changed-source \
  --output tmp/performance-budget/full-recording-state-proof.json

env PYTHONPATH=. PYTHONHASHSEED=0 \
  python -m benchmarks.compare_recording_events \
  tmp/performance-budget/recording-baseline \
  tmp/performance-budget/full-recording-acceptance \
  --output tmp/performance-budget/full-recording-events-proof.json
```

`full-recording-summary.json` retains every turn, configuration and source/build
signature for baseline and both acceptance runs. `full-recording-verification.json`
and `full-recording-repeat-verification.json` retain the strict graph comparisons;
`full-recording-events.json` retains the full recording proof.
`full-recording-validation.txt` retains commands, test results and known failures.
Raw states and recordings remain under ignored `tmp/performance-budget/`.
The original `summary.json`, `verification.json` and `validation.txt` are retained
as **historical recording-off audit artifacts**, not current acceptance evidence.

No HTTP server, browser or iOS simulator was started for this work. All benchmark,
comparison and test processes exited; the final process inventory found no matches.
