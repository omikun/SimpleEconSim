"""Compare native farm-dependent food market inputs on an exported world."""
import argparse
from pathlib import Path
import subprocess

from agriculture import seed_gap
from food_economy import prepare_region
from households import demand
from sim_server.sim_server import SimServer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--turn', type=int, default=1)
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-farm-market'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_farm_market_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    raw = subprocess.run([str(args.executable), str(args.snapshot), str(args.turn)],
                         check=True, text=True, capture_output=True).stdout
    native = {int(row[0]): tuple(map(float, row[1:])) for row in map(str.split, raw.splitlines())}
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    checked = 0
    for tile in server.tiles:
        prepare_region(tile, args.turn)
        for actor in tile.agents:
            if not actor.alive or actor.is_government or actor.is_corporation:
                continue
            expected = (seed_gap(tile, actor), demand(actor, tile)['reserve_turns'])
            actual = native.pop(actor.id)
            if any(abs(a - b) > 1e-9 for a, b in zip(expected, actual)):
                raise AssertionError((tile.name, actor.id, expected, actual))
            checked += 1
    if native:
        raise AssertionError(f'Unexpected native actors: {list(native)[:5]}')
    print(f'{checked} farm market inputs match Python at turn {args.turn}')


if __name__ == '__main__':
    main()
