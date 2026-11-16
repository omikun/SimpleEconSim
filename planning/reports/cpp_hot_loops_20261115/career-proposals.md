# Regional career proposal batches

The existing `codex/cpp-hot-loops` feature branch now packs one frame per
read-only regional career phase. Worker facts, current returns, household food
inputs, firm offers and recipe-wide gates are shared across candidates.
`reservation_inputs` and `independent_recipe_gate` remain the common Python
policies, avoiding separate native versions of those business rules.

`career_proposal_frame.py` prepares bounded numeric columns and Python evidence
references. Financial funding quotes and independent-business forecasts still
use their original policies. Borrowable payroll is not rejected for zero cash;
the consecutive-loss grace period and profitable-borrower rules are unchanged.
Viability assessments have an optional preview mode so preparation does not
persist pressure observations before the phase is accepted.

`career_columns.cpp` validates and owns the input arrays. `career_rank.cpp`
compares nutrition access and returns and selects the same stable first choice
as the Python sort, including familiar occupations, setup requirements and
equal-offer ties. Its inner loops use native struct-of-arrays columns, integer
row indexes, and no Python objects or dictionary lookups. Native computation
releases the GIL after copying inputs into owned vectors; result buffers carry
selected indexes, gains and per-offer statuses together.

`career_proposal_batch.py` reconstructs the required decision evidence in the
original worker/firm order and persists viability at each worker's original
publication point. The scalar collector remains available for missing/stale
binaries, custom actor types, patched policies and unsupported numeric inputs.
Hiring, quits, financing, capacity rechecks and occupation mutation continue
through the existing live commit phase. No gameplay feature was disabled.

The benchmark compares against the actual pre-conversion `evaluate_offer` and
`independent_return` bodies extracted from revision `4d14ceb`. This avoids making
the scalar reference slower with the new shared-helper calls. The temporary
policy replacements are restored before canonical-state capture. Source
extraction, profiling and state export are outside measured turns.

The phase benchmark includes forecasts, quotes, packing, solving, result
conversion and decision-log construction. It excludes disk recording; full
32-turn runs include full recording, all 46 flags, active planning and final GC.
Matched runs are repeated in reverse order. Timing and complete correctness
proofs are recorded in the adjacent `career-*` artifacts.

## Measurements and parity

The final complete phase benchmark, including forecast/quote work, packing and
decision evidence, had median native-to-Python ratios of 0.65 (32 workers/4
firms), 0.55 (128/16) and 0.51 (512/64). This is roughly 1.5–2x faster inside
this phase. It excludes disk recording; the whole-turn runs below include it.

Across repeated 32-turn runs, the full-turn result was noisy: earlier matched
pairs improved by about 2–3%, while the final guarded build measured 1.316 s
per turn versus 1.284 s for the original scalar reference. The independent
baseline run measured 1.293 s per turn. This does not demonstrate a reliable
whole-simulation speedup, and the 1-second target is not met. See
`career-timing.json` for run settings, individual timings and fingerprints.

Exact comparison against the original baseline reports matching metrics,
census, Python and NumPy RNG, and all 678,928 canonical objects (normalized
state digest `f85e9b71…75f208`). Event comparison verifies matching digests for
all 939,227 logical records and each recording's chain/checkpoints. The 38
focused career, food-security and native-adapter tests pass; details are in
`career-focused-tests.txt`.
