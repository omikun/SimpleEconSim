"""Compare saved native price continuation with Python on a real world."""
import argparse
from pathlib import Path
import subprocess

from goods import Goods
from region_market import record_paid_price, update_price_ref
from sim_server.sim_server import SimServer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--checkpoint', type=Path, default=Path('/private/tmp/native-market-price-checkpoint.coc'))
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-world-market-price'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_world_market_price_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    native = subprocess.run([str(args.executable), str(args.snapshot), str(args.checkpoint)],
                            check=True, text=True, capture_output=True).stdout.split()
    region, first, second = int(native[0]), float(native[1]), float(native[2])
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    tile = server.tiles[region]
    tile._last_turn = 1
    record_paid_price(tile, Goods.food, 1, 2, 4)
    record_paid_price(tile, Goods.food, 1, 3, 9)
    update_price_ref(tile, Goods.food, 2)
    expected_first = tile.recipes[Goods.food]['price']
    tile._last_turn = 2
    record_paid_price(tile, Goods.food, 2, 1, 4)
    update_price_ref(tile, Goods.food, 1.2)
    expected_second = tile.recipes[Goods.food]['price']
    if abs(first - expected_first) > 1e-12 or abs(second - expected_second) > 1e-12:
        raise AssertionError((first, expected_first, second, expected_second))
    print(f'Python and native price continuation match: {first:.12g}, {second:.12g}')


if __name__ == '__main__':
    main()
