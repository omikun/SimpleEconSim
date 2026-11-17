"""Compare native goods order bindings against a real Python world."""
import argparse
from pathlib import Path
import subprocess

from goods import Goods
from region_market import calculate_ask, calculate_bid
from sim_server.sim_server import SimServer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-world-goods'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_world_goods_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    checked = 0
    for index, tile in enumerate(server.tiles):
        if tile.bank is None or not tile.agents:
            continue
        tile.food_price = 1
        actual = subprocess.run([str(args.executable), str(args.snapshot), str(index)],
                                check=True, capture_output=True, text=True).stdout.splitlines()
        rows = {(int(actor), good): (float(bid), float(offer))
                for actor, good, bid, offer in map(str.split, actual)}
        for actor in tile.agents:
            if actor.is_trader:
                continue
            actor.remainingCash = actor.cash
            recipe = tile.recipes.get(actor.output, {})
            for good in (Goods.wood, Goods.furniture):
                expected = (calculate_bid(tile, actor, good, 2, 10, recipe, actor.employer is not None,
                                          actor.consumption_multiplier),
                            calculate_ask(tile, actor, good, 2, actor.employer is not None))
                if rows[(actor.id, good.name)] != expected:
                    raise AssertionError((tile.name, actor.id, good.name, rows[(actor.id, good.name)], expected))
                checked += 1
    print(f'{checked} native goods order bindings match Python')


if __name__ == '__main__':
    main()
