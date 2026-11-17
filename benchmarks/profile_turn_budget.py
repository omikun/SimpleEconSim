"""Measure the full SimServer turn budget and isolated read-scope prototypes.

Profiling, construction, census, state hashing and serialization are separated
from native step times. Run each arm in a fresh process, sequentially.
"""
import argparse
import cProfile
from contextlib import nullcontext
import gc
import hashlib
import json
import os
from pathlib import Path
import random
import resource
import runpy
from statistics import mean, median
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
# A shared interpreter may have loaded a different checkout's sitecustomize
# through its .pth file at startup. Always configure this checkout explicitly.
runpy.run_path(str(ROOT / 'sitecustomize.py'))


def latency(rows):
    values = sorted(r['seconds'] for r in rows if not r['profiled'])
    if not values:
        return None
    return dict(turns=len(values), mean=mean(values), median=median(values),
        p95=values[max(0, int(len(values)*.95+.999)-1)], maximum=max(values),
        below_one_second=sum(v < 1 for v in values))


def run(args):
    if args.legacy_careers:
        import career_proposal_batch
        career_proposal_batch.collect = lambda *a, **kw: NotImplemented
    if args.python_reads:
        # Isolate the optional extension's benefit without moving build files.
        sys.modules['_native_reads'] = None
    if args.python_kernels:
        sys.modules['_native_kernels'] = None
    if args.python_trace_rows:
        import trace_rows
        trace_rows.build_row = trace_rows.python_row
    if args.python_farm_work:
        import farm_work
        farm_work.index_work = lambda *a, **kw: None
    if args.python_freeze:
        import trace_packing
        trace_packing.freeze = trace_packing.python_freeze
    import numpy as np
    from sim_server.sim_server import SimServer
    from world_config import ElitePlanningConfig
    from benchmarks.read_scope_prototype import prototype
    from benchmarks.profile_default_turns import summarize_profile
    from simulation_semantics import normalized_metrics
    from scripts.record_nation_economy import signature
    from benchmarks.turn_sampler import TurnSampler
    from native_acceleration import source_signature as native_signature
    from native_acceleration import kernel_source_signature
    random.seed(args.seed); np.random.seed(args.seed)
    source = signature()
    def recording_signature():
        digest = hashlib.sha256()
        for path in sorted((ROOT / 'trace').glob('*.py')):
            digest.update(path.name.encode()); digest.update(path.read_bytes())
        return digest.hexdigest()
    recording_source = recording_signature()
    native_source = native_signature()
    kernel_source = kernel_source_signature()
    try:
        import _native_kernels
    except ImportError:
        kernel_binary = None
    else:
        if _native_kernels.SOURCE_SHA256 != kernel_source:
            raise RuntimeError('C++ kernels are stale; rebuild before measurement')
        kernel_binary = hashlib.sha256(Path(_native_kernels.__file__).read_bytes()).hexdigest()
    try:
        import _native_reads
    except ImportError:
        native_binary = None
    else:
        if _native_reads.SOURCE_SHA256 != native_source:
            raise RuntimeError('Native helper is stale; rebuild it before measurement')
        native_binary = hashlib.sha256(Path(_native_reads.__file__).read_bytes()).hexdigest()
    started = time.perf_counter()
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', trace_enabled=args.trace,
                       gameplay_profile=args.gameplay_profile,
                       elite_planning_config=ElitePlanningConfig(mode='active'))
    construction = time.perf_counter()-started
    gc_thresholds = gc.get_threshold()
    if args.gc_threshold0 is not None:
        gc.set_threshold(args.gc_threshold0, *gc_thresholds[1:])
    rows, profiles = [], []
    sampler = TurnSampler()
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
        from benchmarks.career_reference import scalar_policies, REVISION as career_reference
        with prototype(args.prototype) as counts, (scalar_policies() if args.legacy_careers else nullcontext()):
            for turn in range(1, args.turns+1):
                profiler = cProfile.Profile() if turn in args.profile_turns else None
                started = time.perf_counter()
                process_started = time.process_time()
                thread_started = time.thread_time()
                before_gc = list(gc_times)
                if profiler:
                    profiler.enable()
                try:
                    if turn in args.sample_turns:
                        with sampler.record():
                            server.step()
                    else:
                        server.step()
                    if (args.gc_threshold0 is not None or args.final_gc) and turn == args.turns:
                        # Charge a complete final collection to the last step.
                        # A longer interval must not hide deferred cleanup.
                        gc.collect()
                finally:
                    if profiler:
                        profiler.disable()
                seconds = time.perf_counter()-started
                process_seconds = time.process_time() - process_started
                thread_seconds = time.thread_time() - thread_started
                actors = {a.id: a for tile in server.tiles for a in tile.agents}
                row = dict(turn=turn, seconds=seconds, process_seconds=process_seconds,
                    thread_seconds=thread_seconds, profiled=bool(profiler) or turn in args.sample_turns,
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
            sampling=sampler.report() if sampler.samples else None,
            gc_thresholds=list(gc.get_threshold()),
            thread_switch_interval=sys.getswitchinterval(),
            allocator=os.environ.get('PYTHONMALLOC', 'default'),
            python_hash_seed=os.environ.get('PYTHONHASHSEED'),
            python_trace_rows=args.python_trace_rows,
            python_farm_work=args.python_farm_work,
            python_freeze=args.python_freeze,
            legacy_careers=args.legacy_careers,
            career_reference=career_reference if args.legacy_careers else None,
            gameplay_profile=server.gameplay_profile,
            final_gc_charged=args.gc_threshold0 is not None or args.final_gc,
            peak_rss_bytes=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss *
                           (1 if sys.platform == 'darwin' else 1024),
            settings=server.elite_planning_config.as_dict(),
            metrics_digest=hashlib.sha256(json.dumps(sorted(metrics.items()), sort_keys=True).encode()).hexdigest(),
            python_rng=hashlib.sha256(repr(random.getstate()).encode()).hexdigest(),
            numpy_rng=hashlib.sha256(repr(np.random.get_state()).encode()).hexdigest(),
            violations=server.violations,
            recording_signature=recording_source,
            native_source_signature=native_source, native_binary_signature=native_binary,
            native_source_unchanged=native_source == native_signature(),
            kernel_source_signature=kernel_source, kernel_binary_signature=kernel_binary,
            kernel_source_unchanged=kernel_source == kernel_source_signature(),
            kernel_binary_unchanged=kernel_binary is None or kernel_binary == hashlib.sha256(
                Path(_native_kernels.__file__).read_bytes()).hexdigest(),
            native_binary_unchanged=native_binary is None or native_binary == hashlib.sha256(
                Path(_native_reads.__file__).read_bytes()).hexdigest(),
            recording_source_unchanged=recording_source == recording_signature(),
            notes=['Full 81-tile world; all gameplay flags retained, active planning.',
                   'No UI, HTTP server or economic-inspector recorder.',
                   'Construction, output collection and state diagnostics are outside measured steps.',
                   'cProfile distorts timing; profiled turns are excluded from latency summaries.'])
        readers = {}
        for module in tuple(sys.modules.values()):
            for value in tuple(getattr(module, '__dict__', {}).values()):
                cls = type(value)
                if cls.__name__ == 'ObservationReader' and cls.__module__ == '_native_reads':
                    readers[id(value)] = value
        report['observation_caches'] = [dict(name=getattr(reader, '__qualname__', ''),
            **type(reader).cache_stats(reader)) for reader in readers.values()]
        if kernel_binary is not None:
            report['career_kernel'] = _native_kernels.career_proposal_stats()
        if server.run_trace is not None:
            from trace_json_capture import JSON_ENCODER_NAME
            trace = server.run_trace
            trace.publish()
            report['recording'] = dict(encoder=JSON_ENCODER_NAME, path=str(trace.path), bytes=trace.path.stat().st_size,
                                      writer_stats=dict(trace._compact_writer.stats),
                                      events=trace.event_count, expanded_events=trace.count,
                                      digest=trace.digest)
        if args.state:
            from simulation_semantics import canonical_state, state_digest
            state = canonical_state(server.tiles, server.nations, extra={'turn':server.turn})
            report['state_signature'] = state_digest(state)
            with (args.output/'state.json').open('w') as stream:
                json.dump(state, stream)
        (args.output/'report.json').write_text(json.dumps(report,indent=2)+'\n')
        if not all(report[field] for field in ('source_unchanged', 'recording_source_unchanged',
                                               'native_source_unchanged', 'native_binary_unchanged',
                                               'kernel_source_unchanged', 'kernel_binary_unchanged')):
            raise RuntimeError('Simulation source or native binary changed during measurement')
        print('Completed',args.output/'report.json',flush=True)
        if args.profile_after:
            # Preserve all 32 native timings and the exact comparison boundary.
            profiler = cProfile.Profile()
            with scalar_policies() if args.legacy_careers else nullcontext():
                profiler.runcall(server.step)
            path = args.output / 'after-turn.prof'
            profiler.dump_stats(str(path))
            (args.output / 'after-profile.json').write_text(json.dumps(dict(
                turn=server.turn, report=summarize_profile(path, ROOT)), indent=2)+'\n')
            print('Completed extra profile at turn', server.turn, flush=True)
    finally:
        gc.set_threshold(*gc_thresholds)
        if args.gc_stats:
            gc.callbacks.remove(gc_timing)
        if server.run_trace is not None:
            server.run_trace._compact_writer.close()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--seed',type=int,default=4243)
    p.add_argument('--turns',type=int,default=32)
    p.add_argument('--gameplay-profile', choices=('full', 'core'), default='full')
    p.add_argument('--profile-turns',type=int,nargs='*',default=[])
    p.add_argument('--sample-turns',type=int,nargs='*',default=[], help='Wall-stack sampling instead of native timing on selected turns')
    p.add_argument('--trace',action='store_true')
    p.add_argument('--python-reads', action='store_true',
                   help='Measure the Python fallback without loading the optional read extension')
    p.add_argument('--python-kernels', action='store_true',
                   help='Keep native reads but disable optional C++ batch kernels')
    p.add_argument('--python-trace-rows', action='store_true',
                   help='Keep C++ accounts but use the reference causal-row builder')
    p.add_argument('--python-farm-work', action='store_true',
                   help='Keep other C++ kernels but use the original dense farm work scans')
    p.add_argument('--python-freeze', action='store_true',
                   help='Keep other C++ kernels but copy recording evidence in Python')
    p.add_argument('--legacy-careers', action='store_true',
                   help='Keep other C++ kernels but evaluate career proposals through the original scalar phase')
    p.add_argument('--gc-stats',action='store_true', help='Measure collector pauses within each step')
    p.add_argument('--gc-threshold0',type=int,
                   help='Experiment with collection frequency; a final full collection is included in timing')
    p.add_argument('--final-gc', action='store_true',
                   help='Charge a final complete collection to the last turn, with production thresholds')
    p.add_argument('--prototype',choices=['baseline','migration','read-scans'],default='baseline')
    p.add_argument('--state',action='store_true')
    p.add_argument('--profile-after',action='store_true',
                   help='Profile one extra turn after capturing the native run and comparison state')
    p.add_argument('--output',type=Path,required=True)
    args = p.parse_args()
    if args.turns < 1 or any(t<1 or t>args.turns for t in args.profile_turns+args.sample_turns):
        p.error('Invalid turn coverage')
    if args.gc_threshold0 is not None and args.gc_threshold0 < 1:
        p.error('GC threshold must be positive')
    args.output.mkdir(parents=True,exist_ok=True)
    if (args.output/'report.json').exists():
        p.error('Report exists; choose another output directory')
    run(args)


if __name__ == '__main__':
    if os.environ.get('PYTHONHASHSEED') != '0':
        # Hash-randomized set iteration changes audit event ordering even when
        # the economy is equal. Use a fresh interpreter, not an in-process seed.
        os.execve(sys.executable, [sys.executable, str(Path(__file__).resolve()), *sys.argv[1:]],
                  {**os.environ, 'PYTHONHASHSEED': '0'})
    main()
