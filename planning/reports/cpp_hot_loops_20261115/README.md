# C++ hot-loop conversion, slice 1

Branch: `codex/cpp-hot-loops`, based on `bd0cf4e`.

The first slice moves bank roster identity searches and 32 actor-account
reductions into optional C++17 kernels. Account policy lives in one Python
schema shared by the reference implementation and the native adapter. Native
reductions use parallel payer/recipient/kind/value arrays, a dense ID-to-row
table, and field-major sequential scans with the GIL released. Settlement,
random draws, and each actor's floating-point addition order remain unchanged.
The bank snapshot uses object identity because the original query did too.

Later slices: [causal record construction](trace-construction.md),
[sparse farm work](farm-work.md), and [evidence copying](evidence-copy.md).
Their measurements and limitations are documented separately.

Build with the existing interpreter:

```
PYTHONPATH=. /Users/sli/Code/venv/bin/python setup_native.py build_ext --inplace --build-temp tmp/native-build
```

Missing/stale binaries retain the Python implementation. The loader checks all
C++ source/header bytes; checkpoint manifests also validate that source. Exact
arithmetic parity is tested on CPython 3.13, including its compensated `sum`,
integer/float transitions and cancellation. Fast-math and FMA contraction are
disabled. Generated binaries are not committed.

## Full-recording result

Sequential 32-turn runs, seed 4243, 81 hexes, all 46 gameplay flags, active
planning, full causal recording, final complete GC charged inside turn 32:

| Mode | Mean seconds | Median | Under 1 second |
|---|---:|---:|---:|
| Python account kernels, existing native reads retained | 1.050024 | .949287 | 17/32 |
| C++ account kernels | 1.022886 | .936473 | 19/32 |

This pair shows a **2.6%** improvement, not a large engine speedup. Earlier
account-location-only pairs showed no gain; runs during variable host load
were inconsistent. Do not infer the overall benefit from a kernel microbenchmark.
**The 0.1-second goal has not been achieved.** Next conversions need substantially
larger batches and less Python object construction, especially in market/labor
decisions and causal recording.

The harness now forces `PYTHONHASHSEED=0` in a fresh process, configures its own
checkout even when a shared interpreter's `.pth` file names another checkout,
and records wall/process/main-thread CPU time. Unfixed hash seeds produced
different national audit event ordering despite equal final game state; those
runs are not used as the event-parity proof or the timing pair above.

`fixed-state-proof.json`: all **678,928 canonical objects** match, after only
declared run/treaty identity normalization. Metrics, census and both RNGs match.
`fixed-events.json`: all **939,227 expanded causal records**, including decisions
and inputs, match; each recording's chain/checkpoints also validate. There are
896,474 stored event records and 32 checkpoints.

50 focused tests and all 4 checkpoint tests pass, including fresh-process
continuation. The 98-test wider suite has 95 passes and three existing failures:
one history-pruning observation test and two market-affordability trace tests.
`baseline-existing-failures.txt` reproduces the same three failures using the
pre-change accounting and bank modules. They were not changed as part of a
performance-only conversion.

## GPU and arithmetic predication

`benchmarks/probe_cpp_gpu.mm` is a separate integer eligibility/quantity probe,
not a replacement for the live engine. On this Apple M3 Pro, 2,048 rows took
0.775 microseconds in C++, 1.640 microseconds with arithmetic predication,
and 161.010 microseconds through Metal dispatch/wait. Even at 1,048,576 rows,
CPU branches took .474 ms versus .826 ms for Metal. Buffers were already shared
and allocated; packing Python game data would add cost. See `gpu-probe.json`.

This supports retaining CPU execution for these small, ordered batches.
It does not establish that all GPUs or larger forecast workloads are slower.
Apple's [Metal language specification](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf)
also excludes `double`, so translating money calculations to float32 would
violate the exact arithmetic contract. Guarded decisions are not indiscriminately
converted to arithmetic: both paths may otherwise perform invalid work, and the
measured integer probe was slower with predication.

The regional career-proposal batch is documented in
[career-proposals.md](career-proposals.md), with exact state/event proofs,
focused tests, phase measurements and full-turn timing in the adjacent
`career-*` artifacts. The native proposal phase is faster, but whole-turn
measurements remain noisy and do not establish an end-to-end gain.
