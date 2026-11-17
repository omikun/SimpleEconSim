"""Compare recent funded native market demand with Python and checkpoint reload."""
import argparse
from pathlib import Path
import subprocess

from economy.actor_accounts import record
from economy.market_math import funded_sales
from goods import Goods
from sim_server.sim_server import SimServer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-market-sales'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_market_sales_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    raw = subprocess.run([str(args.executable), str(args.snapshot), '/private/tmp/native-market-sales-checkpoint.coc'],
                         capture_output=True, text=True, check=True).stdout.split()
    region = int(raw[0]); actual = tuple(map(float, raw[1:]))
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    tile = server.tiles[region]
    seller, first, second = tile.agents[:3]
    for turn, actor, quantity in ((1, first, 6), (2, first, 3), (2, second, 4)):
        record(tile, 'spot_sale', turn=turn, payer_id=actor.id, recipient_id=seller.id, good=Goods.food, quantity=quantity)
    deposit = min(5, second.cash)
    if deposit > 0:
        tile.bank.Deposit(second, deposit, trace_region=tile, t=0)
    expected = (*funded_sales(tile, seller, Goods.food, 3, 2), *funded_sales(tile, seller, Goods.food, 7, 2))
    if any(abs(a - b) > 1e-9 for a, b in zip(actual, expected)):
        raise AssertionError((actual, expected))
    print(f'Funded sales and expired observations match Python: {actual}')


if __name__ == '__main__':
    main()
