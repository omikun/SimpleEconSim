# Relative growth, prices and native-language options

Fresh research on production revision `3b049fc`, seed 4243, normal 81-tile hex
world, all 46 flags enabled and active elite planning. The selected nation is
United States. Its three-tile territory stays unchanged. The complete world runs
for 100 turns with causal recording enabled; this is a new run after the food
fixes and performance changes, not the older inspector campaign.

No gameplay or language-port implementation was changed for this investigation.

## What grows together, and what does not

Price inflation, population growth, physical production and financial-stock
growth are distinct measures. Currencies are kept separate; the following money
and loan figures are USD.

| Measure | Starting observation | Closing observation | Growth |
| --- | ---: | ---: | ---: |
| Population, turns 0 to 100 | 283 | 394 | +39.2% |
| Customer money: cash, USD wallets and deposits | 25,003.12 | 30,885.56 | +23.5% |
| Model currency-conservation total | 32,027.00 | 32,027.00 | effectively 0% |
| Money per resident | 88.35 | 78.39 | -11.3% |
| Gross output at opening quotes, mean per turn | 2,073.63 | 2,472.38 | +19.2% |
| Gross output per resident-turn | 7.163 | 6.328 | -11.7% |
| Outstanding bank-loan principal | 0 | 6,837.15 | percentage undefined from zero |
| Bank principal, turns 10 to 100 | 1,997.80 | 6,837.15 | +242.2% |
| Quoted lending rate per turn | 0.100% | 0.100% | unchanged throughout |
| Quoted deposit rate per turn | 0.050% | 0.050% | unchanged throughout |

Production compares complete crop cycles, turns 1–10 versus 91–100. Each output
per-resident calculation divides cycle output by that cycle's resident-turns:
mean population is 289.5 in the first cycle and 390.7 in the last. It is not
computed by combining a rolling output flow with an unrelated population date.
Output uses physical quantities at fixed opening quotes, includes intermediate
goods, and is **not GDP**. Mixed commodity units are not simply added together.

The narrower home-cash-plus-deposits measure rises from 22,615 to 30,875.31,
or 36.5%. It excludes initially substantial USD FX-wallet balances. The broader
customer-money definition above follows `holdings.wallets` and `money_totals`:
include cash, all USD wallets and customer deposits once, without adding bank
backing cash, reserves, FX pools or loan assets to customer money again.

The currency-conservation audit counts those other physical currency pools and
excludes deposit claims. It stays constant to approximately 2.3e-10 USD across
the run. Customer-money growth is therefore not evidence of newly minted base
currency. Deposit claims and shifts between customer holdings and bank/FX pools
matter. Bank principal reaches 22.1% of closing customer money. Other debts,
including 320.78 of company-store balances, are separate from this bank series.

### Commodity prices and quantities diverge

| Good | Opening mean quote | Turn-100 mean quote | Quote change | Cycle production change |
| --- | ---: | ---: | ---: | ---: |
| Raw food | 1.00 | 1.990 | +99.0% | +38.0% |
| Wood | 1.00 | 6.244 | +524.4% | +27.0% |
| Furniture | 25.00 | 10.742 | -57.0% | -90.2% |
| Prepared food | 1.75 | 36.259 | +1,972.0% | 0 to 11 units/turn |

These are recipe/reference quotes, not transaction-weighted CPI or proof that
every unit sold at that price. A zero opening production quantity has no growth
percentage. Quote floors, caps, demand/supply ratios and inactive markets make
an unweighted average of all quote changes especially misleading.

The main local reference-price writer also names one intermediate variable
`inflation`, but it is actually **demand pressure**:
`0.25 * tanh(demand_ratio - 1)`. It combines this with inventory scarcity, paid
price samples, movement limits and price bounds. It does not directly read
national money growth, population growth or the policy interest rate. Money and
credit affect funded bids indirectly. An inflation-responsive interest rate
would require an explicit additional policy rule.

The path matters. Population peaks at **581 on turn 50**, then falls to 394.
The trailing-cycle output measure peaks earlier and weakens around turns 50–70.
For example, cycle-average output is 2,943.07 at turn 30, 2,113.73 at turn 50 and
1,760.94 at turn 70, before recovering to 2,472.38. Meanwhile bank principal
grows from 2,514.38 at turn 30 to 7,118.82 at turn 70. Food quotes initially fall,
then rise as this production/population path deteriorates. There are 119 underfed
residents at turn 50, 144 at turn 60 and 33 at turn 100.

The interpretation is **uneven sector prices, declining overall output per
resident, and late credit expansion**, rather than one common inflation rate.
This is consistent with shortages, demand and distribution effects alongside
financial changes. This single observational run does not identify how much of
a particular price rise was caused by money, credit, shortages or pricing rules.

### Interest is not responding to inflation

`Bank.__init__` sets lending interest to `.001` per turn and base deposit interest
to `.0005`. `PayDepositInterest` can reduce the deposit quote according to the
deposit-to-circulating-cash ratio, then caps actual payouts by funding/capital.
Those quote reductions never trigger in the selected bank during this run.
Both quoted rates remain flat while prices change substantially. There is no
inflation-targeting policy reaction in this lending-rate implementation.

Rates are **per simulation turn**, not annual percentages. The deposit quote is
not a guarantee of receiving that return: actual payments can be smaller. Bank
capital ends essentially at zero, within floating-point rounding.

## How much is Python costing?

There is no defensible single number for "all interpreter overhead" from this
profile. Python-defined functions execute useful economic rules as well as
incurring dispatch, object allocation and lookup costs. Many dictionary and
attribute operations are themselves C implementations of Python object behavior.

The controlled experiment toggles only the optional read/dispatch helpers. Both
arms retain all features, active planning, full causal recording, native JSON,
native compression, the same collection policy and final full GC inside turn 32.
They are fresh, sequential processes, with no state export or concurrent timing
workload. All 32 censuses, economic metric/RNG signatures and configurations
match. Both produce 939,227 expanded events.

| Current code, 32 native turns | Mean seconds |
| --- | ---: |
| Python read implementations | 1.076793 |
| Optional native read helpers | 1.001644 |
| Saving | 0.075149, or 6.98% |

The earlier matched experiment on an intermediate version measured 1.131471
versus 1.060792, a 6.25% saving. Small compiled read kernels have a reproducible
but modest effect. This measures those kernels, **not** the potential gain from
giving an entire phase native state and native loops.

The latest native reading is slightly above one second. The earlier isolated
acceptance runs remain 0.975680 and 0.988521; the practical performance margin
around the 32-turn threshold is thin, not a hard one-second guarantee.

The observer-free extra turn 101 reports **14,625,540 function/C-call events**,
including approximately 3.05 million `getattr` calls and 1.70 million dictionary
`get` calls. About 69.6% of cProfile self time is attributed to Python files and
30.4% to native/builtin entries. That is **not 69.6% removable overhead**: it
includes the actual model, and profiling changes execution costs and boundary
attribution. Observer functions are absent from this profile.

Concrete remaining examples:

- `Bank._region_for_account` searches regions and actor lists by identity;
  its inner generator executes approximately 1.67 million times in the profiled
  turn. An explicit account/location index could reduce work in Python too.
- `agriculture._seed_requirements` is called 2,351 times. Scope-local batching
  and typed farm/operator tables are candidates before translating its rules.
- `technology_adoption.observe_firm_market` is called 654 times and repeatedly
  filters retained journals. An ordered settlement index is a structural option.
- `RunTrace.emit` is called 32,161 times; JSON capture 33,076 times. Encoding and
  compression already use native libraries, while event construction and
  provenance indexing still create and traverse Python objects.

Cyclic-GC pauses in the native 32-turn arm average **0.0227s**, approximately
2.3% of step time, including the final full collection. This excludes allocation
and reference-counting costs; it does show that cyclic collection alone is no
longer the dominant problem.

The observed 100-turn run averages **2.055s** with full recording and diagnostic
observers; their measured callbacks average 0.0449s inside each step. Additional
collection happens outside the step timer. This is not an isolated latency
acceptance run. The 32-turn target does not imply all 100 turns average under one
second. The raw recording contains 3,792,701 expanded events at the turn-100
boundary, followed by the extra profiled turn; use the recorded byte boundary.

## Swift, C++ or Rust?

All three can host an efficient simulation engine. This investigation has not
ported a complete phase to any of them, so there is no measured winner or honest
whole-engine speedup estimate yet. My recommendation is a **staged Rust engine
core**, with C++ a strong alternative and Swift a valid platform-driven choice.

| Choice | Fit for this repository | Main migration cost |
| --- | --- | --- |
| Rust | Preferred long-term core: explicit ownership, typed state and a direct Python bridge through PyO3 | Replace the cyclic mutable Python graph with owned tables and stable IDs; avoid reproducing it as pervasive `Rc<RefCell<...>>` |
| C++ | Strong alternative: close to the current CPython extension and straightforward array/buffer integration using pybind11 | Lifetime, aliasing and memory safety need deliberate design; deterministic container/commit order still matters |
| Swift | Plausible efficient core, particularly if Apple client integration is a primary product goal; it also supports Linux and Windows | Benchmark the Python/native boundary here and control reference/copy costs; SwiftUI or an Apple UI rewrite is not required to speed up this Python server |

Rust's ownership system provides memory safety without a tracing garbage
collector. PyO3 supports native parallel work detached from the interpreter, but
its own performance guide warns about conversions, Python-string allocations
and repeated interpreter access. These advantages depend on doing meaningful
work on native-owned data. [Rust ownership](https://doc.rust-lang.org/book/ch04-00-understanding-ownership.html),
[PyO3 performance](https://pyo3.rs/main/performance),
[PyO3 parallelism](https://pyo3.rs/main/parallelism.html).

pybind11 can expose shared buffers and NumPy-compatible storage without copying.
Calls into C++ retain the GIL unless explicitly released; callbacks into Python
reacquire it. A C++ loop repeatedly calling Python getters preserves much of the
current cost. [Buffer integration](https://pybind11.readthedocs.io/en/stable/advanced/pycpp/numpy.html),
[GIL behavior](https://pybind11.readthedocs.io/en/stable/advanced/misc.html#global-interpreter-lock-gil).

Swift is cross-platform and supports C++ interoperability. That makes it viable,
but does not demonstrate a speed advantage for this workload. Its interoperability
documentation also describes cases where container traversal/calls copy storage;
measure ownership and handoff costs in any mixed implementation.
[Swift platforms](https://www.swift.org/platform-support/),
[Swift/C++ interoperability](https://www.swift.org/documentation/cxx-interop/).

Free-threaded Python is another experiment, not an automatic fix. It does not
parallelize the existing ordered bank/market mutations, and native dependencies
must support it. The current 3.13 build and extension were designed for the GIL.
[Python 3.13 free-threading guidance](https://docs.python.org/3.13/howto/free-threading-python.html).

## Proposed conversion plan

1. **Define the engine boundary.** Keep Python scenarios, configuration, analysis
   and the existing web protocol. Define typed agent, firm, farm, bank, quote,
   transaction and evidence records with stable IDs. Preserve current numeric
   semantics and deterministic ordering. Do not change money rules during a port.
2. **Prototype one complete batch.** Start with market quote formation and its
   food/farm forecasts, including the associated explanation inputs. Take one
   immutable regional snapshot, return ordered proposals and evidence, and keep
   Python settlement as the initial reference implementation. Make one call per
   region/stage, not one per field read. Measure snapshot construction, copies,
   computation, result conversion and recording together.
3. **Compare Rust and C++ on that same boundary.** Keep Swift in the comparison if
   Apple engine/client sharing is a priority. Use actual replay inputs and the
   same numeric/order checks; synthetic arithmetic loops do not settle this choice.
4. **Gate promotion on complete parity and meaningful end-to-end improvement.**
   Use the 32-turn full-recording workload and multiple 100-turn seeds. Compare
   decisions, amounts, stocks, actor relationships, RNG consumption and causal
   evidence. Retain the Python reference during migration. A proposed initial
   acceptance is at least 20% end-to-end improvement including handoffs, with no
   changed game results; this is a criterion to agree, not an observed speedup.
5. **Move ownership only after the first slice proves worthwhile.** Native-owned
   inventories, accounts, employment and ordered settlement remove boxing and
   pointer chasing across the rest of the engine. Retain scenario hooks outside
   hot loops, then migrate production, labor, credit and planning incrementally.
6. **Parallelize read-only proposals last.** Shared banks, households, trade and
   world planning budgets couple regions. Compute independently where valid,
   then apply changes in the original deterministic order.

For scale, the checked-in simulation/server/recording folders contain about
**83,000 Python lines in 266 files**, plus roughly 15,000 scenario lines. This
includes comments, blanks and legacy code; it is not an executed-code count.
The web JavaScript and desktop/rendering layers add separate scope. A literal
whole-repository translation is a large compatibility project.

Even a fivefold speedup in a kernel covering half a turn yields only about
1.67× overall before handoff costs. More substantial gains require moving a
large fraction of work and its data representation, not merely changing the
language of the existing getters.

## Artifacts and checks

- `series.json`: 101 boundaries, with separate stocks, quote prices, rates,
  production-cycle measures and sector ownership. It contains observed zeros
  and explicit nulls for unavailable opening production flows.
- `summary.json`: definitions, growth calculations, exact run metadata, full
  native/Python arm reports, RNG/metric checks, source/build signatures and the
  raw 100-turn capture checksum. Both arms have identical current source, every
  census, all economic metrics and both RNG streams.
- Raw current observations and extra-turn profile:
  `tmp/economic-language-review/overview.json`, `profile.json`, `turn-101.prof`.
  The task-local `run.py` and `analyze.py` there reproduce the investigation.
- Native read A/B reproduction: run `benchmarks.profile_turn_budget --turns 32
  --trace --final-gc --gc-stats` twice into fresh directories, adding
  `--python-reads` only to the second arm. Use the existing Python environment,
  `PYTHONHASHSEED=0`, dummy SDL drivers, and sequential processes.
- Four interactive chart configurations pass schema, literal-import, JavaScript
  syntax and DOM-reference checks. Exact numerator/base calculations and default,
  changed, invalid-saved and restored control states pass offline checks. Browser
  rendering was not inspected and is not claimed visually verified.

The 100-turn capture matches the previously verified economic metric signature
at turn 32. No new full 100-turn canonical-control comparison is claimed. This
is a single illustrative seed, not a multi-seed causal economic experiment.
No server, browser or simulator was started for this investigation.

All simulation and benchmark sessions completed. The final scoped process
inventory found no matching research or benchmark processes.
