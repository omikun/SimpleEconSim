# Sparse C++ farm work indexing

`agriculture.produce` previously scanned every worker's activity dictionary for
each farm to total work, calculate practice and find contributors. The new
adapter reads sparse activity entries once and builds farm-grouped CSR positions
over parallel person, work-value and numeric-type columns. Farm loops use those
groups; actual production, transfers, learning and evidence remain in their
original order. In particular, practice is read again after each prior farm's
learning. The index does not freeze proficiency or settle farms in parallel.

Ordinary finite numeric data takes the native path. Unsupported inputs retain
the original dense loops, including their failure behavior. The numeric adapter
is shared with account reductions. No new gameplay flags or balance rules were
introduced, and the frame is local to one production call.

`farm-micro.json` measures packing, eligibility checks and actual proficiency
reductions. Native sparse work divided by the original dense work is:

| Farms | People | Median time ratio |
|---:|---:|---:|
| 20 | 128 | .1017 |
| 100 | 512 | .0218 |
| 400 | 2,048 | .00617 |

These are focused workload results, not whole-engine speedups. Full 32-turn
timing is mixed under the variable execution conditions observed in this session.
The first pair is .981724 s dense versus 1.239844 s sparse; a reversed-order
repeat is 1.393651 s sparse versus 1.420973 s dense. There is **no conclusive
whole-engine gain** from those pairs. All four runs use identical source/binary,
seed, full recording, active planning, all 46 flags and a charged final GC, and
produce the same metrics and RNG states. The sparse loop is retained for its
demonstrated scaling benefit; it does not meet the .1-second goal.

`farm-state-proof.json` proves all 678,928 state objects match the preceding
recording slice. `farm-events.json` proves all 939,227 logical audit records
match, with the same normalized state/event hashes as the original baseline.
All 92 regression tests pass, including the four checkpoint tests. A specific
two-farm test checks that the second operation sees learning from the first.

The remaining Python phase work and recording dominate the full run. The next
experiment compiles an unchanged phase into C++ while keeping the array kernel,
so larger amounts of work can stay within one native boundary. Generated code
stays outside the repository; it must pass the same numeric/state/event checks
before any production activation is considered.
