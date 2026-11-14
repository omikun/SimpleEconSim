"""Record one nation's changing territory and measure turns in a single process.

Use --control for an unobserved timing/parity run, separately and sequentially.
The optional profile is one extra turn after the recorded comparison boundary.
"""
import argparse
import cProfile
import hashlib
import json
import os
from pathlib import Path
import random
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import sitecustomize


def signature():
    digest = hashlib.sha256()
    for folder in ('agents','core','economy','macro','meso','micro','scenarios','terrain','sim_server','scripts/economic_inspector'):
        for path in sorted((ROOT/folder).rglob('*.py')):
            digest.update(str(path.relative_to(ROOT)).encode())
            digest.update(path.read_bytes())
    return digest.hexdigest()


def state_signature(server):
    from simulation_semantics import canonical_state, state_digest
    return state_digest(canonical_state(server.tiles, server.nations, extra={'turn':server.turn}))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--seed',type=int,default=4243)
    p.add_argument('--turns',type=int,default=100)
    p.add_argument('--nation',default='United States')
    p.add_argument('--mode',choices=['active','off','shadow'],default='active')
    p.add_argument('--output',type=Path,default=ROOT/'tmp/nation-inspector')
    p.add_argument('--control',action='store_true')
    p.add_argument('--profile',action='store_true')
    p.add_argument('--state-output',type=Path,help='Optional canonical graph for observation-parity diagnostics')
    args=p.parse_args()
    if not 1 <= args.turns <= 1000:p.error('turns must be between 1 and 1000')
    from sim_server.sim_server import SimServer
    from world_config import ElitePlanningConfig
    from scripts.economic_inspector.recorder import NationRecorder
    from scripts.economic_inspector.export import export_recording, publish_manifest
    sig=signature()
    import numpy as np
    random.seed(args.seed)
    np.random.seed(args.seed)
    server=SimServer(seed=args.seed,terrain_seed=args.seed,nation_seed=args.seed,topology='hex',
                     trace_enabled=False,elite_planning_config=ElitePlanningConfig(mode=args.mode))
    nation=next((n for n in server.nations if n.name==args.nation),None)
    if nation is None:p.error('Unknown nation; available: '+', '.join(n.name for n in server.nations))
    slug=f'{args.seed}-{args.mode}'
    directory=args.output/(slug+'-control' if args.control else slug)
    directory.mkdir(parents=True,exist_ok=True)
    if (directory/'overview.json').exists() or (directory/'control.json').exists():
        p.error('Recording already exists; choose a new output directory')
    from scripts.economic_campaign_metrics import initial_fingerprint
    metadata=dict(seed=args.seed,nation=nation.name,currency=nation.currency,mode=args.mode,
        source_signature=sig,git_head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
        initial_fingerprint=initial_fingerprint(server),hash_seed=os.environ.get('PYTHONHASHSEED'),
        flags=server.gameplay_flags.as_dict(),settings=server.elite_planning_config.as_dict(),
        scope='Current nation territory at each boundary; outside counterparties remain rest of world',
        trace='Native causal disk recording off; economic and food journals observed without changing return values',
        limits=['Recorded operating surplus is incomplete accounting, not audited net profit.',
                'Food is aggregate physical transfer accounting, not lot-level harvest provenance.',
                'Cash flow gaps and changing membership are explicit; missing transfers are not inferred.',
                'Phase times may overlap their parent world-engine time.'])
    recorder=None if args.control else NationRecorder(server,nation)
    timings=[]
    try:
        if recorder:recorder.install()
        for turn in range(1,args.turns+1):
            if recorder:recorder.begin()
            started=time.perf_counter();server.step();seconds=time.perf_counter()-started
            if server.turn!=turn:raise RuntimeError('Simulation did not advance')
            timings.append(seconds)
            if recorder:recorder.finish(seconds)
            if turn==1 or turn%10==0:
                status=dict(turn=turn,seconds=seconds,elapsed_step_seconds=sum(timings),
                            tiles=len(nation.tiles),population=recorder.turns[-1]['snapshot']['population'] if recorder else None)
                (directory/'progress.json').write_text(json.dumps(status))
                print(json.dumps(status),flush=True)
    finally:
        if recorder:recorder.close()
    metadata.update(source_unchanged=signature()==sig,final_state_signature=state_signature(server),
                    gameplay_rng=hashlib.sha256(repr(random.getstate()).encode()).hexdigest())
    if args.state_output:
        from simulation_semantics import canonical_state
        with args.state_output.open('w') as stream:
            json.dump(canonical_state(server.tiles,server.nations,extra={'turn':server.turn}),stream)
    if not metadata['source_unchanged']:raise RuntimeError('Recorded source changed while running')
    if recorder:
        overview=export_recording(recorder,directory,metadata)
        publish_manifest(args.output,slug,overview)
    else:
        (directory/'control.json').write_text(json.dumps(dict(metadata=metadata,step_seconds=timings),indent=2)+'\n')
    if args.profile:
        profiler=cProfile.Profile();profiler.enable();server.step();profiler.disable()
        profiler.dump_stats(str(directory/'late-turn.prof'))
        from benchmarks.profile_default_turns import summarize_profile
        profile=summarize_profile(directory/'late-turn.prof',ROOT)
        (directory/'profile.json').write_text(json.dumps(dict(turn=server.turn,profile=profile,
            note='One extra late turn after the 100-turn measurement boundary; cProfile time is distorted'),indent=2)+'\n')
    print('Completed',directory,flush=True)


if __name__=='__main__':main()
