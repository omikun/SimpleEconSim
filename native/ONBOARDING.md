# Native C++ implementation: contributor onboarding

## Current state

The C++ code is an **in-progress native simulation engine and parity harness**.
Python still creates the starting world and remains the default game authority.
The native executable imports a Python-produced snapshot, runs either focused
mechanisms or an integrated preview, and writes a continuation snapshot plus
evidence. The integrated preview is intentionally marked incomplete; passing a
focused fixture or a selected set of compared fields does not establish full
gameplay parity.

The source is C++17. Builds use optimization while preserving strict floating
point behavior (`-O3`, `-fno-fast-math`, `-ffp-contract=off`, warnings as
errors). The native loop is designed around hot columns and row indexes; the
Python-style object graph is retained as a cold interchange and save layer.

The most useful current status documents are:

- [README.md](README.md): build and interchange details, with historical notes.
- [POPULATION_PLAN.md](POPULATION_PLAN.md): completed population work and its
  fixture evidence.
- [core/gameplay_schema.inc](../core/gameplay_schema.inc): shared gameplay
  flags and bank-policy constants used by Python and C++.

## How a native turn is run

```mermaid
flowchart LR
    A[Python world setup] --> B[Canonical state and COCWORLD snapshot]
    B --> C[Snapshot loader and validation]
    C --> D[World graph plus indexed runtime columns]
    D --> E[CoreLoop phases]
    E --> F[Flush changed columns to graph]
    F --> G[Snapshot and evidence output]
    G --> H[Python comparison and continuation checks]
```

`scripts/export_native_world.py` builds a turn-zero snapshot for its supported
export profiles. `scripts/compare_native_core.py` also builds the world and
seeds fixtures, then runs Python and C++ from equivalent initial state and
compares their results. The latter is the better entry point for a profile or
fixture; its profile list is newer than the standalone export script's list.

The `.coc` file is a versioned binary envelope (`COCWORLD`, version 1) carrying
the canonical object graph, gameplay-flag version and values, seed/turn,
commodity IDs, and native continuation state. The graph preserves references,
cycles, and shared objects such as banks. It is not a second Python pickle.

## Runtime representation

`native/src/snapshot.*` reads and writes the cold graph as contiguous node,
edge, and text arenas. A `Row` is a 32-bit index into a native table; it is not
an actor's public ID.

`World` validates the envelope, indexes graph objects, and materializes the
hot state into typed tables:

- **Actors:** parallel vectors for cash, alive/role flags, employer and region
  rows, outputs, work state, hunger, and other frequently used fields. Public
  actor IDs map to stable runtime slots through import-time indexes.
- **Inventories:** flat actor-by-good arrays with per-actor offsets. Trade
  inventories and cost basis are separate columns.
- **Wallets:** row-major actor-by-currency balances. Currency names and graph
  handles are kept in side tables; the hot lookup uses actor and currency
  indexes.
- **Regions:** region columns plus one flattened actor roster. `actor_offsets`
  mark each region's range. Neighbor lists, province/nation turn groups, and
  dense region-by-good recipe rows are indexed before the turn loop.
- **Banks:** shared bank objects have one native bank row even when several
  regions refer to that bank. Bank member/depositor ordering is retained where
  Python behavior depends on it.
- **Farms, crops, routes, and institutions:** these have their own typed
  records and indexes. Their graph handles are used when fields must be
  synchronized or an object must be created.

Use public IDs for serialized identities and events. Use `Row` slots for hot
loops, and resolve an ID at the boundary with the owning index. Do not assume
that a slot equals an ID, or that a region's bank is unique to that region.

The graph remains the persistence/interchange layer. Runtime columns are
authoritative during a phase; `World::flush_*_to_graph`, component `save`
methods, and `CoreLoop::save` materialize the values that changed. Actor births
append runtime rows and refresh the roster through `sync_actor_changes`.
Checkpoints preserve decision-sensitive native caches (including cached actor
wealth by public ID) under `native_execution`; that state is not ordinary game
economy data.

## Turn orchestration

`native/src/core_loop.cpp` owns `CoreLoop::step`. It coordinates reusable
components rather than implementing each system inline. At a high level a
turn:

1. Advances the clock; begins institutional, opening, food, and RNG state.
2. Applies shared water, farm, succession, household preparation, and scheduled
   household arrivals.
3. Walks the precomputed nation/province/region schedule. Within a region it
   applies opening payroll and contracts, then the enabled food, production,
   consumption, market, lifecycle, and history phases.
4. Settles province-level finance, route shipments and FX as their gates
   require; plans migration and applies frontier claims after local regions.
5. Closes histories, population events, and caches, then emits a
   `native_turn_completed` record. The graph is flushed at save/checkpoint
   boundaries and when a phase needs to synchronize new actors.

The exact order matters for parity. For example, arrivals, farm setup, payroll,
markets, meals, deaths, estate settlement, and claims can all affect which
actors or balances later phases see. When changing a mechanism, match the
Python owner phase and its ordering rather than adding a second cleanup or
special-case pass.

The core's component boundaries are discoverable from `CoreLoop` members in
[`core_loop.hpp`](src/core_loop.hpp): `Opening`, `Water`, `FarmOpening`,
`CropProduction`, `Households`, `OccupationEntry`, `WorkAllocation`,
`Nutrition`, `Consumption`, `BankSettlement`, `InstitutionFood`,
`Reproduction`, `Mortality`, `HouseholdMigration`, `FrontierClaims`,
`TradeRoutes`, `ForexCycle`, and `CoreHistories` are examples. Search for the
phase's Python implementation and native owner before editing.

### Source map

| Concern | Start here |
| --- | --- |
| Binary snapshot format and graph arenas | `native/src/snapshot.hpp`, `native/src/snapshot.cpp` |
| Import validation, indexes, hot runtime tables | `native/src/world.hpp`, `native/src/world.cpp` |
| Turn order and component wiring | `native/src/core_loop.hpp`, `native/src/core_loop.cpp` |
| Shared flag names, defaults, and dependencies | `core/gameplay_schema.inc`, `core/world_config.py` |
| Native profile validation and gate composition | `native/src/world.cpp` |
| Profile construction, seeded comparisons, and reports | `scripts/compare_native_core.py` |
| Turn-zero snapshot export | `scripts/export_native_world.py` |
| Focused runtime phase checks | `scripts/check_native_phases.py` |
| Import/round-trip checks | `scripts/check_native_world.py`, `tests/test_native_world_import.py` |
| Population implementation status and evidence | `native/POPULATION_PLAN.md` |

Most gameplay components have a header and implementation pair in
`native/src/`, named for the mechanism (for example, `crop_production.*` or
`household_migration.*`). Keep orchestration in `CoreLoop`; put mechanism logic
in its component, and keep profile selection in the shared Python config and
native validation rather than scattering flag checks through unrelated code.

## Native execution modes and profile scope

`native/src/world.cpp` contains the native profile allow-list and the exact flag
combination expected for each profile. The C++ engine does **not** accept every
Python profile or implement every flag in the shared schema. Unsupported
combinations are rejected during import.

The main integrated profiles currently are:

| Profile | Enabled mechanisms |
| --- | --- |
| `core` | All gameplay gates off; the original all-off side effects still run. This is the core-preview comparison baseline. |
| `native_preview` | Production, household lifecycle, local market, regional trade, and FX. Run with `meal-market-preview`. |
| `market_trade` | Local market, regional trade, and FX. |
| `production_population` | Production and household lifecycle. |
| `population_health` | Household lifecycle and disease. |
| `population_health_trade` | Lifecycle, disease, regional trade, and trade epidemic spread. |
| `population_benefits` | Lifecycle and birth benefits. |
| `population_immigration` | Lifecycle and chain immigration. |
| `population_migration_immigration` | Lifecycle, migration, and chain immigration. |
| `population_wilderness_migration` | Wilderness plus its dependencies (foraging, household food, lifecycle), and migration. |
| `population_growth` | Lifecycle, chain immigration, birth benefits, and frontier claims. |

The native allow-list also has focused `isolate:*` profiles for implemented
mechanisms including local market, production, lifecycle, taxation, food
spoilage, foraging, disease, chain immigration, migration, frontier claims,
and wilderness. Wilderness dependency closure enables foraging, household food,
and lifecycle. Other schema flags may exist in Python without a corresponding
native phase yet.

`core-preview` and `meal-market-preview` are diagnostic integrations, not a
claim that the entire game is implemented. The `native_preview` profile is
likewise the current native subset, not the full game. Keep new profile logic
consistent in the Python central config (`core/world_config.py`) and native
validation (`native/src/world.cpp`). The schema itself is shared through
`core/gameplay_schema.inc` and `native/src/gameplay_schema.hpp` includes that
file; do not fork the flag definitions.

## Build and first checks

Build into a temporary location so generated binaries, snapshots, and trace
files do not become repository changes:

```sh
native/build.sh --output /private/tmp/coc-native-build

PYTHONPATH=core:agents:economy:macro:micro:meso:commonweal:planning:. \
MPLCONFIGDIR=/private/tmp/coc-mpl ../venv/bin/python \
  scripts/export_native_world.py --seed 4243 --profile core \
  --output /private/tmp/coc-core.coc

/private/tmp/coc-native-build/coc-native roundtrip \
  /private/tmp/coc-core.coc /private/tmp/coc-roundtrip.coc

/private/tmp/coc-native-build/coc-native core-preview \
  /private/tmp/coc-core.coc /private/tmp/coc-turn32.coc 32
```

Use the interpreter available to the checkout; in this workspace it is
`../venv/bin/python`. Set `PYTHONPATH` and a writable `MPLCONFIGDIR` when
initializing Python worlds. The round-trip proof is stricter than just checking
that the executable starts: `scripts/check_native_world.py` compares the
decoded graph, materialized columns, and wire bytes.

For an integrated Python/native profile comparison, for example:

```sh
PYTHONPATH=core:agents:economy:macro:micro:meso:commonweal:planning:. \
MPLCONFIGDIR=/private/tmp/coc-mpl ../venv/bin/python \
  scripts/compare_native_core.py --population-growth --seed 2 --turns 100 \
  --output /private/tmp/coc-population-growth.json \
  --executable /private/tmp/coc-native-build/coc-native
```

For an arrival fixture and its gate-off control, use `--wilderness-arrival` and
`--wilderness-arrival-off`. For fresh-process continuation and save-every-turn
checks, use `scripts/check_native_core_resume.py INPUT --output REPORT
--turns N`; choose the same preview mode as the input profile. These comparison
tools may write large `.coc`, `.records.jsonl`, and `.ctr` files. Keep them in
`/private/tmp` and remove them after review.

Other useful checks include:

- `tests/test_native_world_import.py` for malformed snapshots, graph identity,
  numeric precision, and import validation.
- `scripts/check_native_phases.py` for focused RNG, nutrition, and consumption
  comparisons.
- `scripts/compare_native_core.py` for seeded integrated parity; its report
  distinguishes selected domain fields, RNG, and broader graph differences.
- `scripts/check_native_core_resume.py` for uninterrupted versus split/resumed
  state, native caches, ordered evidence, and frequent-save behavior.

## Reading performance and parity reports

The executable reports `load_seconds`, `engine_rebuild_seconds`,
`phase_seconds`, iterations, phase records, random words, and compacted graph
objects. `phase_seconds` measures the native phase execution and its evidence
work; loading and final binary export are reported separately. A comparison
with Python is meaningful only when the profile, seed, turn count, recording
setup, and timed region match. Do not compare native preview timing with a
Python full-recording baseline and call it a complete-game speedup.

Parity has several levels. A targeted comparison may pass every selected
domain field and RNG while the broader canonical graph still differs in
unimplemented or observational state. The core preview also deliberately
emits compact `actor_turn_summary` telemetry rather than Python's full per-actor
audit trace. Read the report's coverage and complete-state sections before
describing a run as exact. Current work establishes strong focused and
selected-profile parity, but whole-game event/account parity is not complete.

## Known gaps and safe contribution habits

- The Python backend remains the default game authority; native previews do not
  replace it.
- Many of the shared gameplay switches are not wired into native execution.
  Check the native profile allow-list before assuming a flag works there.
- Detailed Python economic journals, complete causal schemas, and some public
  finance, obligation, rent/crop-credit, food-ledger, and world/nation closeout
  paths remain incomplete. Check `README.md` and the plan for subsystem-level
  evidence; don't treat a passing field subset as full-state parity.
- The graph arena retains superseded nodes during a process. Compaction is
  currently part of final integrated preview output, not a general per-turn
  reclamation strategy.
- Ordered bank members, loan repayment order, RNG call order, graph aliases,
  integer-versus-floating representations, and turn-phase order can all affect
  parity. Preserve each explicitly when changing a loop.
- New births and claims change rosters or topology. Use the existing
  synchronization/rebind paths, then add a seeded enabled fixture and a
  meaningful gate-off control at the owning phase.

When starting work, first name the Python owner phase, native component, profile
gate, fixture/command, compared data, and any whole-state/evidence gap. Keep a
small isolated fixture for the behavior, then run a composed profile or
continuation check only when the change crosses those boundaries.
