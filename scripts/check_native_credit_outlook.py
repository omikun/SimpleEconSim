"""Compare native wage-earner credit outlook against Python on a real world."""
import argparse
from pathlib import Path
import subprocess

from career_transitions import working_adult
from economy.credit_policy import expected_result
from goods import Goods
from households import rebuild
from native_snapshot import execution_state, write_snapshot
from sim_server.sim_server import SimServer
from simulation_semantics import canonical_state
from world_config import GAMEPLAY_FLAGS_VERSION


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-credit-outlook'))
    parser.add_argument('--snapshot', type=Path, default=Path('/private/tmp/native-credit-outlook.coc'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_market_outlook_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    tile = next(t for t in server.tiles if t.bank and sum(working_adult(a, 1) for a in t.agents) >= 2)
    actor, employer = [a for a in tile.agents if working_adult(a, 1)][:2]
    actor.employer = employer
    employer.wage = 20
    employer.pay_mode = 'cash'
    tile.bank.Borrow(0, actor, 30, trace_region=tile)
    write_snapshot(args.snapshot, dict(schema_version=1, gameplay_flags_version=GAMEPLAY_FLAGS_VERSION,
        seed=args.seed, turn=0, profile='isolate:local_market', flags=server.gameplay_flags.as_dict(),
        native_execution=execution_state(server.tiles), goods=[dict(name=g.name, value=g.value) for g in Goods],
        state=canonical_state(server.tiles, server.nations, extra={'turn': 0})))
    rebuild(tile, 1)
    result = expected_result(tile, actor, 1)
    raw = subprocess.run([str(args.executable), str(args.snapshot), str(actor.id)],
                         capture_output=True, text=True, check=True).stdout.split()
    if raw[:2] != ['1', '1'] or abs(float(raw[2]) - result) > 1e-9:
        raise AssertionError((actor.id, result, raw))
    print(f'Wage-earner outlook matches Python: {result}')


if __name__ == '__main__':
    main()
