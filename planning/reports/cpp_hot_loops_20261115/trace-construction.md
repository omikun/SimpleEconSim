# C++ causal-record construction

The second retained slice extracts record construction from `RunTrace.emit`.
A directly bound C++ callable creates the same ordered fields. It retains a
compact Unicode-key dictionary prototype, fixed key references, and the exact
Python fallback; it owns no game state, clock mutations, provenance indexes or
I/O. Custom clocks/phases and unsupported shapes use the reference. Subtraction
still invokes the original numeric type's operation, and extra fields retain
their overriding and insertion-order behavior.

The initial wrapper erased almost all construction benefit. Binding once avoids
that Python frame and repeated loader/schema calls. A generic presized dictionary
also inflated a representative record from 448 to 1,152 bytes; the retained
implementation preserves the 448-byte compact layout. Unit tests check memory
size alongside values, types, ordering, keyword calls, fallback errors and GC
reference cycles.

`benchmark_trace_rows.py` extracts the actual original inline block from commit
`2741222` and compares it against the current call site. Alternating order and
thread CPU time reduce scheduling bias. `trace-row-micro.json` contains every
paired observation, rather than presenting only a best result. This benchmark
excludes formula replay, provenance, encoding, compression and I/O.

The full 32-turn pair in `trace-timing.json` retains all 46 flags, active planning,
full recording and final GC. The Python row builder averages **5.213193 s** and
the native builder **5.060811 s**, a **2.9%** difference in this single pair.
These runs occurred during a much slower execution period: unchanged Python
functions also took several times longer in profiles. They must not be mixed
with the earlier approximately one-second runs to claim an absolute engine gain.
No scheduling priority, background application or gameplay setting was changed
for this comparison. The 0.1-second goal remains outstanding.

`trace-state-proof.json` compares the new implementation directly with the first
C++ slice: all **678,928 state objects** match. `trace-events.json` checks all
**939,227 logical records**, including chain/checkpoint verification; the
normalized event digest remains
`d1eb329b64d13450d63b38ac111982df52a9e917e9ca3b7f1ecbd31456ccb720`.
All 4 checkpoint tests pass, including fresh-process continuation. There are
21 focused native tests and 45 recording/command regression tests passing.

An earlier presized-record run was retained only as diagnostic data in `tmp`;
an interrupted, heavily delayed run is not an acceptance result. Neither is used
for the final pair or the proof above. The farm work-allocation conversion is
next; its sparse activity structure can eliminate full worker scans per farm.
