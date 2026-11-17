"""Compare native household food demand on a real exported Python world."""
import argparse
from pathlib import Path
import subprocess

from households import rebuild, demand
from sim_server.sim_server import SimServer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-household-demand'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_household_demand_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    raw = subprocess.run([str(args.executable), str(args.snapshot)], check=True, text=True, capture_output=True).stdout
    native = {int(row[0]): tuple(map(float, row[1:])) for row in map(str.split, raw.splitlines())}
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    checked = 0
    for tile in server.tiles:
        tile._last_turn = 1
        rebuild(tile, 1)
        for actor in tile.agents:
            if not actor.alive or actor.is_government or actor.is_corporation:
                continue
            result = demand(actor, tile, reserve_turns=1)
            expected = tuple(float(result[key]) for key in
                             ('meal_gap', 'target', 'desired', 'ordinary', 'available', 'dependent_order'))
            if native.pop(actor.id) != expected:
                raise AssertionError((actor.id, expected))
            checked += 1
    if native:
        raise AssertionError(f'Unexpected native actors: {list(native)[:5]}')
    print(f'{checked} household demand records match Python')


if __name__ == '__main__':
    main()
