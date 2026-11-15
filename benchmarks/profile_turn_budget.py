"""Measure the full SimServer turn budget and isolated read-scope prototypes.

Profiling, construction, census, state hashing and serialization are separated
from native step times. Run each arm in a fresh process, sequentially.
"""
import argparse
import cProfile
import gc
import hashlib
import json
from pathlib import Path
import random
from statistics import mean, median
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import sitecustomize


def latency(rows):
    values = sorted(r['seconds'] for r in rows if not r['profiled'])
    if not values:
        return None
    return dict(turns=len(values), mean=mean(values), median=median(values),
        p95=values[max(0, int(len(values)*.95+.999)-1)], maximum=max(values),
        below_one_second=sum(v < 1 for v in values))


def run(args):
    import numpy as np
    from sim_server.sim_server import SimServer
    from world_config import ElitePlanningConfig
    from benchmarks.read_scope_prototype import prototype
    from benchmarks.profile_default_turns import summarize_profile
    from simulation_semantics import normalized_metrics
    from scripts.record_nation_economy import signature
    random.seed(args.seed); np.random.seed(args.seed)
    source = signature()
    started = time.perf_counter()
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', trace_enabled=args.trace,
                       elite_planning_config=ElitePlanningConfig(mode='active'))
    construction = time.perf_counter()-started
    rows, profiles = [], []
    gc_times, gc_started = [0.0, 0.0, 0.0], {}
    def gc_timing(phase, info):
        generation = info['generation']
        if phase == 'start':
            gc_started[generation] = time.perf_counter()
        elif generation in gc_started:
            gc_times[generation] += time.perf_counter() - gc_started.pop(generation)
    if args.gc_stats:
        gc.callbacks.append(gc_timing)
    try:
        with prototype(args.prototype) as counts:
            for turn in range(1, args.turns+1):
                profiler = cProfile.Profile() if turn in args.profile_turns else None
                started = time.perf_counter()
                before_gc = list(gc_times)
                if profiler:
                    profiler.enable()
                try:
                    server.step()
                finally:
                    if profiler:
                        profiler.disable()
                seconds = time.perf_counter()-started
                actors = {a.id: a for tile in server.tiles for a in tile.agents}
                row = dict(turn=turn, seconds=seconds, profiled=bool(profiler),
                    people=sum(a.alive and not a.is_corporation and not a.is_government for a in actors.values()),
                    actors=len(actors), firms=sum(a.alive and a.is_corporation for a in actors.values()))
                rows.append(row)
                if args.gc_stats:
                    row['gc_seconds'] = [a-b for a,b in zip(gc_times,before_gc)]
                if profiler:
                    path = args.output/f'turn-{turn}.prof'; profiler.dump_stats(str(path))
                    profiles.append(dict(turn=turn, report=summarize_profile(path, ROOT)))
                if turn == 1 or turn % 5 == 0 or profiler:
                    print(json.dumps(dict(mode=args.prototype, trace=args.trace, **row)), flush=True)
                (args.output/'progress.json').write_text(json.dumps(row))
            counts = dict(counts)
        # Restore benchmark patches before observing or serializing model state.
        metrics = normalized_metrics(server)
        report = dict(seed=args.seed, prototype=args.prototype, trace=args.trace,
            revision=subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip(),
            source_signature=source, source_unchanged=source==signature(),
            tiles=len(server.tiles), construction_seconds=construction, turns=rows,
            latency=latency(rows), last_ten_latency=latency(rows[-10:]),
            profiles=profiles, prototype_counts=counts, flags=server.gameplay_flags.as_dict(),
            settings=server.elite_planning_config.as_dict(),
            metrics_digest=hashlib.sha256(json.dumps(sorted(metrics.items()), sort_keys=True).encode()).hexdigest(),
            python_rng=hashlib.sha256(repr(random.getstate()).encode()).hexdigest(),
            numpy_rng=hashlib.sha256(repr(np.random.get_state()).encode()).hexdigest(),
            violations=server.violations,
            notes=['Full 81-tile world; all gameplay flags retained, active planning.',
                   'No UI, HTTP server or economic-inspector recorder.',
                   'Construction, output collection and state diagnostics are outside measured steps.',
                   'cProfile distorts timing; profiled turns are excluded from latency summaries.'])
        if args.state:
            from simulation_semantics import canonical_state, state_digest
            state = canonical_state(server.tiles, server.nations, extra={'turn':server.turn})
            report['state_signature'] = state_digest(state)
            with (args.output/'state.json').open('w') as stream:
                json.dump(state, stream)
        (args.output/'report.json').write_text(json.dumps(report,indent=2)+'\n')
        if not report['source_unchanged']:
            raise RuntimeError('Gameplay source changed during measurement')
        print('Completed',args.output/'report.json',flush=True)
        if args.profile_after:
            # Preserve all 32 native timings and the exact comparison boundary.
            profiler = cProfile.Profile()
            profiler.runcall(server.step)
            path = args.output / 'after-turn.prof'
            profiler.dump_stats(str(path))
            (args.output / 'after-profile.json').write_text(json.dumps(dict(
                turn=server.turn, report=summarize_profile(path, ROOT)), indent=2)+'\n')
            print('Completed extra profile at turn', server.turn, flush=True)
    finally:
        if args.gc_stats:
            gc.callbacks.remove(gc_timing)
        if server.run_trace is not None:
            server.run_trace._compact_writer.close()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--seed',type=int,default=4243)
    p.add_argument('--turns',type=int,default=32)
    p.add_argument('--profile-turns',type=int,nargs='*',default=[])
    p.add_argument('--trace',action='store_true')
    p.add_argument('--gc-stats',action='store_true', help='Measure collector pauses within each step')
    p.add_argument('--prototype',choices=['baseline','migration','read-scans'],default='baseline')
    p.add_argument('--state',action='store_true')
    p.add_argument('--profile-after',action='store_true',
                   help='Profile one extra turn after capturing the native run and comparison state')
    p.add_argument('--output',type=Path,required=True)
    args = p.parse_args()
    if args.turns < 1 or any(t<1 or t>args.turns for t in args.profile_turns):
        p.error('Invalid turn coverage')
    args.output.mkdir(parents=True,exist_ok=True)
    if (args.output/'report.json').exists():
        p.error('Report exists; choose another output directory')
    run(args)


if __name__ == '__main__':
    main()
