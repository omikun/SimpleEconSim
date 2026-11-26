# Standalone C++ simulation migration

> **Contributor entry point:** Read [ONBOARDING.md](ONBOARDING.md) first for
> the current native scope, architecture, supported profiles, and a clean
> comparison workflow. This README retains implementation notes accumulated
> during migration; some status notes below predate recent population and
> estate work.

The migration loads a `core` world into a C++17 library and executable.
`roundtrip` verifies importing; `core-preview` exercises the integrated turn
loop while the remaining bookkeeping and game-event schemas are ported.
Build artifacts go in `tmp/native-game`. The native build uses a C++17 compiler,
an archiver and zlib. Python and C++ share the definitions for gameplay flags
and bank policy in `core/gameplay_schema.inc`. Python prepares the starting
snapshot and checks the result.

From the repository root, build the executable and then create and check a
reference snapshot with the project's interpreter:

```sh
native/build.sh
PYTHONPATH=. venv/bin/python scripts/export_native_world.py --seed 4243 --output tmp/native-game/world.coc
PYTHONPATH=. venv/bin/python scripts/check_native_world.py tmp/native-game/world.coc --output tmp/native-game/import-proof.json
```

In the temporary feature checkout, use `/Users/sli/Code/venv/bin/python` for the
interpreter and set `PYTHONPATH` to that checkout's absolute path. Set
`MPLCONFIGDIR` to a writable directory if needed by world initialization.

The executable can be called directly:

```sh
tmp/native-game/coc-native roundtrip tmp/native-game/world.coc tmp/native-game/restored.coc
```

This writes the reconstructed snapshot and a `.index.json` containing the
materialized columns. The checker compares every column against an independent
traversal of the exported world, compares the entire decoded snapshot, and
requires identical wire bytes. It also records the executable hash.

## Representation

The exporter uses `simulation_semantics.canonical_state`, the same economic
object graph used by existing continuation comparisons. It includes world
relationships, recipes, institutions, inventories, claims, gameplay globals and
Python/NumPy RNG state. The envelope adds the seed, turn, resolved flags, flag
schema version and commodity IDs. Graph references retain cycles and aliases.
Existing canonical normalization and omitted cache/observation fields are
reported in the snapshot and verification report. Byte-valued objects and
function code retain the canonical representation (hashes and symbols). This
is a semantic import format. Native preview saves now support fresh-process
continuation of the implemented mechanisms. Python callback restoration and a
complete game checkpoint remain subsequent work. The versioned
`native_execution` envelope preserves wealth caches by public actor ID;
these influence donation timing and are omitted by the semantic graph.

The binary format begins with `COCWORLD` and little-endian version 1. Tagged
values contain null, bool, decimal arbitrary-width integer, IEEE double,
UTF-8 text, list or string-keyed object. Lengths are uint32. Explicit limits
bound file-driven allocations and nesting. The native loader rejects unknown
schema versions, enabled/unknown/missing flags, invalid object IDs, dangling
references, duplicate keys and actor identities, and lossy integer conversion
into double columns. The flag schema header is generated from the existing
central config at build time.
The importer recognizes `isolate:local_market` and the `market_trade` execution
profile. `market_trade` enables only local markets, regional trade and forex in
the shared gameplay config. `meal-market-preview` uses the profile to run the
native local-market turn, route shipment lifecycle and bank-backed FX desk
cycle.
The `isolate:taxation` profile exercises fixed per-person cash-tax assessment
and claim settlement plus deficit-based top-decile income-tax collection. Native
collection ranks living actors by current wealth, caps the effective rate at the
reserve deficit, debits cash before deposits, records loss carryforwards, and
applies living-descendant deductions. Receipts follow the Python national,
provincial, and municipal split rules and enter each government's income
history. Detailed tax calculation traces remain unported.

The `isolate:food_spoilage` profile applies perishable stock loss at the start
of each region turn: 0.1% for household food, 2% for prepared food, and 0.05%
for farm grain, with thousandth-unit carry remainders and `storage_loss` food
account entries. Compare it with Python using `scripts/compare_native_core.py --food-spoilage`.

The `isolate:foraging` profile applies tenure and access-right eligibility,
seasonal commons replenishment, household meal gaps, and residual work budgets.
Gathered food moves through the shared food-account ledger and updates actor,
region, and activity histories. Compare it with Python using
`scripts/compare_native_core.py --foraging`.

The `population_health` profile runs household births and mortality with the
existing disease mortality modifiers enabled. It uses the shared `disease`
flag and does not enable trade epidemic spread. Compare it with Python using
`scripts/compare_native_core.py --population-health`.

The `population_benefits` profile runs household lifecycle with government
baby bonuses and parental leave enabled by the shared `birth_benefits` flag.
Previous gameplay flag version 3 and 4 snapshots are upgraded with this flag
enabled to preserve their policy-controlled behavior. Compare with Python using
`scripts/compare_native_core.py --population-benefits`.

The `population_immigration` profile enables household lifecycle and the
`chain_immigration` gate. Government interval, intake count, sponsor selection,
and asset transfers are applied before household aid and meals. Arrivals join
the actor columns for that turn. Compare with Python using
`scripts/compare_native_core.py --population-immigration`.

The `population_migration_immigration` profile composes the existing household
lifecycle, migration, and chain-immigration gates for cross-gate parity checks.
Use `--population-migration-immigration-cross-bank` in the comparison script to
seed a cross-bank household arrival alongside chain immigration.

The isolated `migration` profile resolves scheduled household arrivals at the
turn boundary and plans new departures after FX settlement. Arrival and
subsistence-failure fixtures are available with
`scripts/compare_native_core.py --migration` and
`scripts/compare_native_core.py --migration-planning`. Fixed-seed parity is
still under review; funded local job offers and migration event parity remain
open.

Native mortality also transfers a deceased resident's company to the richest
living descendant, then to its earliest-hired living employee, or dissolves it
when neither exists. Full debt, wage-claim, cargo, and estate parity remains
under development.
Estate settlement pays local bank debt from cash and deposits, transfers
remaining principal to living descendants, or removes it from bank liabilities
when no heirs exist. Foreign-currency wallet repayments and the remaining
estate flows are still outstanding.

The `native_preview` profile combines every gameplay gate currently wired into
the integrated C++ turn loop: local markets, regional trade, forex, production,
and household lifecycle. Run it with `scripts/compare_native_core.py
--native-preview`; it uses `meal-market-preview` so markets, production, and
lifecycle execute together. Other gameplay switches remain disabled because
they do not yet have native turn-loop implementations.

The cold graph uses contiguous node, edge and text arenas. Mutable simulation
columns start with region-ordered actor IDs, cash, alive state, employer rows,
region rows and flattened inventories with offsets. Region ranges are offsets
into the actor rows. Shared bank references map to one bank row. Import-only
hash maps are released after indexing. Unconverted fields remain in the cold
graph for later phase migrations. Numeric scalar types remain intact there.
Immutable regional recipe rows and their enum-key handles are indexed once into
a dense region-by-commodity table, so production, consumption, financing and
market code share direct row lookups instead of rescanning recipe dictionaries.
Active non-rent/non-advance cash obligations are imported into typed claim rows,
accrued once per due turn, included in household credit outlooks, and settled
after production before the after-payroll food auction. Rent and crop-advance
origins remain disabled until their gameplay gates and causal traces are ported.
The runtime also supports idempotent assessment and cancellation, including
write-off journal entries; those APIs are not yet connected to native rent,
crop-credit or default-case decision systems.

`roundtrip` reconstructs the interchange from decoded native nodes and writes
materialized columns for verification.
Import latency measures parsing, validation and indexing, and is independent
of the future per-turn performance measurements.

## Verification

`tests/test_native_world_import.py` builds an independent executable and covers
shared banks, cycles, RNG data, Unicode, large integers, hot-column precision,
unsupported flags/schema versions, duplicated actors, malformed lengths,
truncation and trailing bytes. Real-world proofs for seeds 4243 and 4246 are in
`planning/reports/minimal_cpp_core/import-*.json`. Generated snapshots and
executables remain in `tmp`.

## Native mechanism checks

The executable also accepts `rng INPUT OUTPUT ITERATIONS` and
`meals INPUT OUTPUT ITERATIONS`. These commands exercise the migrated RNG and
daily nutrition mechanisms independently. `scripts/check_native_phases.py`
compares 10,000 mixed random operations and 32 nutrition steps against the
existing Python implementations, including fractional inventories, prepared
meals, trader wallets, calorie adaptation and hunger memory. Output includes
all native meal records in `.records.jsonl` and a final state projection.
These phase measurements exclude unported whole-turn work and the final
snapshot export.

Additional migrated phases are `opening`, `nonfood`, `civilian-consumption`
and `bank-interest`. The civilian phase follows the original province/tile
schedule and interleaves nonfood consumption and meals in CPython's shuffled
actor order. Its 40-iteration reference check covers hunger-memory wrapping
and exact cached/global RNG continuation. Bank settlement preserves depositor
insertion order, shared bank ownership and capital/loan-interest payout caps.
The existing Python extension and native bank code share
`core/native_kernels/ordered_arithmetic.hpp`.

Each phase writes a compatible version-three `.ctr` file alongside diagnostic
JSONL. The existing game reader verifies its compressed frames, SHA-256 chain
and turn checkpoints. `scripts/check_native_trace.py` compares every decoded
payload with its diagnostic counterpart. This establishes storage compatibility.
Porting all game event schemas and completing turn-level event parity remain
part of the full-core integration. Phase timings include both evidence files
and their final flush, and exclude loading and final snapshot export.

Build prerequisites include a C++17 compiler and zlib. SHA-256 uses system
CommonCrypto on macOS and OpenSSL on other native platforms. Browser builds
will need their platform binding. The default server/backend selection still
uses the Python authority during migration.

## Integrated core preview

`meal-market-preview INPUT OUTPUT TURNS [SAVE_INTERVAL]` is an explicit
local-market diagnostic inside the existing core turn. The first food auction
funds production inputs. The second clears household meal orders after income
and dispatch, before residents eat. It writes
sales, paid-price observations, and a provisional consecutive loss clock.
Recent profitability and wage-earner outlooks can be assessed after the loss
window; independent producer and corporate outlooks still require their full
production forecasts. Domestic nonfood trader orders, trader food purchases,
the local transport service auction, charity/government food purchases, and
already-delivered same- and cross-currency cargo sales are included. Imported
sales credit foreign wallets and split tariff proceeds; trader route quotes use
bilateral FX desk rates and destination fees. The route lifecycle advances
shipments, settles delivered active or parked cargo, and dispatches exports.
It also reroutes parked cargo when the trader's current destination offers a
better FX-adjusted sale above the carried cost margin, while keeping lot and
acquisition quantities attached to the new shipment.
The FX cycle replenishes trader working capital, matches retained desk orders,
uses bank reserves and FX pools for residual conversions, repatriates trader
balances, and converts resident foreign wallets. FX reserve-pressure quote
updates now use the Python reserve-pressure and PPP rules. Shipment acquisition
lots retain weighted costs and source links through export and parked rerouting.
Traders now select a profitable neighboring route using desk FX, destination
fees, tariffs, freight quotes, elevation and river friction, and funded
corporate input demand. Terrain infrastructure changes, the full Python causal
accounting stream, and several charter and logistics lifecycle details remain
unported, so this does not yet establish Python market parity. Active
exclusive-route charters cap
unauthorized shipments and accumulate opposition using the Python leakage
rule. Away traders can buy food
from destination households, and import auction sales update per-pair
quantity/value histories and home-currency trade balance logs.
The regional economic ledger records freight, shipment departures and arrivals,
and away trader food purchases. Wallet purchases link the source wallet debit
to the destination seller's cash receipt under one transfer ID.
Local auctions and public food purchases also write to the ledger. Imported
sales link the buyer's payment to the seller's cash or foreign wallet receipt,
and export purchases carry the acquisition ID and unit cost into their cargo.
The funded demand forecast now reads recent purchases from this ledger.
FX settlement records desk matches as one linked cash and wallet transfer and
records bank conversions separately. Traders repatriate residual balances
before buying foreign working capital for the next turn.

```sh
tmp/native-game/coc-native core-preview tmp/native-game/world.coc tmp/native-game/turn32.coc 32
PYTHONPATH=. venv/bin/python scripts/compare_native_core.py --seed 4243 --institutions --output tmp/native-game/integration.json
PYTHONPATH=. venv/bin/python scripts/check_native_core_resume.py tmp/native-game/world.coc --output tmp/native-game/resume.json
```

Use `scripts/compare_native_core.py --local-market` or `--market-trade` to
compare those profiles against Python. Market reports include demand, supply,
sales, paid prices and journal totals. The command writes the report and returns
a failure status when the comparison finds a mismatch.
Use `scripts/compare_native_core.py --wilderness` to isolate wilderness
foraging, household food sharing, meals, and mortality. The comparison fixture
seeds an adult and dependent on a stocked commons tile so household sharing,
meals, foraging, and the lifecycle path are exercised. Wilderness tiles remain
in the inactive dynamics path when they are province members unless this
profile enables wilderness behavior.

`CoreLoop::step` owns the clock, persistent columns, shared cash registry, RNG
streams, provincial schedule and mechanism state. It runs the always-on opening
harvest/pantry declaration, seasonal water allocation, charity donations,
granary release, public and charitable food aid, nonfood consumption, meals,
occupation entry, welfare, household grouping and provincial deposit interest.
It also owns the production-off work budgets, social-class updates, opening
cash/deposit snapshots, regional numeric histories, provincial income sealing
and frozen-FX desk samples. History destinations are bound once; work and
social-state loops operate on actor columns and row indexes.
The original all-off behavior remains the reference, including side effects
that run with gameplay gates disabled. Independent wilderness retains its
separate inactive dynamics path unless the wilderness profile is selected; that
profile rebuilds households, shares household food, consumes meals, and runs
the gated lifecycle with bankless estates preserved as unclaimed.

The comparison checks inventories, cash, hunger/calories, consumption
multipliers, occupations, complete farm/opening-food dictionaries, water
histories, households, located institutional stocks, charity logs and bank
balances against 32 complete Python turns. It now also checks regional histories,
work allocations, social classes, government income and FX logs. The enriched fixture uses
resident loans, deposits and pre-stocked charities. It also writes a full
reachable-graph difference report: **whole-state parity is not yet achieved**.
This exposes remaining fields instead of treating the checked subset as the
whole simulation. Python's lazy-imported global symbols also appear in that
unfiltered diagnostic.

Additional fixture switches are `--empty-settlement` (an empty province seat
with its treasury outside the resident rows) and `--observations` (nonzero
diseases, health, engineering/travel work, confinement, factions and carried
history values). Exact per-capita averages use an integer-limb accumulator;
508 numerical fixtures check the represented result bit for bit against
Python's `statistics.mean`, including cancellation, extremes and subnormals.

The continuation proof compares uninterrupted 32 turns with 16 + reload + 16,
and with saves after every turn, including a repeated final save. It compares
all reachable native fields/references and decision caches. The optional final
CLI argument is a state-materialization interval for that check; for example
`core-preview INPUT OUTPUT 32 1` materializes after every turn. The arenas still
retain superseded cold objects until process exit; checkpoint compaction is
pending.

Each completed turn emits a compact `actor_turn_summary` for every resident
actor with 18 decision-facing measures: opening/closing cash and deposits,
local food and intake, hunger and energy, company debt, and
available/engineering/main-work hours, plus actor identity, type and output.
The same bounded 600-row-per-tile
history is stored in `actor_turn_summaries` in the world snapshot. These are
outcome summaries, not the Python 140-field audit account. Food aid and meal
flows retain their own phase evidence.

Remaining work includes detailed economic journals and account sealing,
government fiscal debt/legacy policy branches, wiring obligation assessment
and cancellation into rent, crop-credit and default-case systems, rent and
crop-advance settlement gates, petition maintenance, remaining histories,
physical food ledgers/audits, world and nation closeout, farm changes after
initialization and complete causal event schemas. Emergency food levy policy
is rejected explicitly until its settlement is implemented. Existing
installations and scenario-specific opening yield modifiers need additional
coverage. `core-preview` is kept explicitly incomplete and does not replace
the server backend.

Preview timings include phase evidence and state materialization, but exclude
load and final binary export. Its phase records do **not** represent full game
recording. Do not compare these times to the full-recording Python acceptance
baseline or claim the complete-game performance target from them.
