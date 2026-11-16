# C++ evidence copying and rejected prototypes

The next retained conversion moves recursive copying of ordinary recorded
evidence into `core/native_kernels/json_freeze.cpp`. It walks exact builtin
containers directly, preserves field/list order and Unicode budget accounting,
and keeps immutable scalar references. The Python reference remains available
for subclasses, shared evidence, non-string keys, unusual budgets, cycles and
deep trees. A rejected native attempt cannot partially change the byte budget.
Budget aliases also take the reference path. Owned references and live list
length checks protect traversal when allocation runs garbage collection.
The copier does not change recording coverage, financial arithmetic or rules.

`benchmarks/benchmark_json_freeze.py` measures actual labor-census shapes with
alternating reference/native ordering. `freeze-micro.json` contains its samples.
Full-turn acceptance uses the existing fresh-process harness, all 46 gameplay
flags, active planning, full recording and a final complete GC inside turn 32.

| Final matched run | Mean wall seconds | Mean main-thread CPU seconds |
|---|---:|---:|
| Python evidence copy | 1.279421 | 1.267071 |
| C++ evidence copy | 1.292525 | 1.261359 |

This is **not a demonstrated whole-simulation speedup**. The isolated copy loop
is faster, but full-turn wall timing remains mixed and the CPU difference is
small. The earlier exploratory pair measured 1.280870 versus 1.270727 before
the final GC hardening; it is not the final-version acceptance result. The
0.1-second target remains unmet. `freeze-timing.json` records final source and
binary fingerprints, settings, observation-cache counters and measurements.
Cache counters include construction and diagnostics before the extra profile.

`freeze-pair-proof.json` compares the final reference and native paths.
`freeze-state-proof.json` compares against the previously retained farm kernel.
`freeze-events.json` compares every logical record and verifies both recordings.
The earlier checkpoint comparison caught a changed configuration timestamp:
restoring missing checkout files had changed `externalities_shadow_prices.json`
mtime, which is captured by `ShadowPriceManager`. The original timestamp was
restored from the earlier acceptance state and both final runs were repeated.
No additional state field was ignored or normalized for this conversion.

All **678,928 canonical objects** match the preceding implementation and the
reference path, including both RNG states. The retained baseline comparison
has normalized stream hash
`f85e9b71348a6f8b49a3d69ecb5a180144357d07b3a0451c4cc73d23ba75f208`.
The 73-test regression run passes, including all four live checkpoint tests
and fresh-process continuation; see `freeze-regression-tests.txt`.
All **939,227 logical records** also match, with normalized event digest
`d1eb329b64d13450d63b38ac111982df52a9e917e9ca3b7f1ecbd31456ccb720`;
both recordings independently validate their chains and 32 checkpoints.

Two prototypes were removed from application code:

* A household column snapshot averaged 1.315761 seconds in the reference and
  1.334506 in the prototype. It did not reduce the household-demand profile cost.
* Reusing observation-key tuples averaged 1.331348 versus 1.329143 seconds;
  main-thread CPU increased. It served 2,518,057 shortcut hits out of 6,715,927
  total observation calls, but the extra lookup machinery erased the benefit.
  Custom hashing also required extra compatibility guards. Only inexpensive
  cache counters were retained to guide future profiling.

Their metadata are in `household-experiment.json` and
`observation-experiment.json`. Experimental application integrations and tests
are archived locally under ignored `tmp/cpp-kernels`, outside production builds.

The larger remaining costs span market/production, career proposals, and record
provenance. Whole-phase Cython experiments already showed that compiling the
same object-heavy operations is insufficient. Subsequent gameplay conversions
need larger typed input batches at existing read-scope boundaries, including
packing and materialization in their measurements. Sequential settlement, RNG
draws, learning and causal event order must remain intact; internal column
scans can change without reordering those visible effects.
