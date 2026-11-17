"""Compare native post-payroll meal orders with Python on an opening world."""
import argparse
from pathlib import Path
import subprocess

from food_economy import prepare_region
from goods import Goods
from household_finance import HouseholdMealFunds
from household_market import meal_orders
from sim_server.sim_server import SimServer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-meal-orders'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_meal_orders_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    for tile in server.tiles:
        prepare_region(tile, 1)
    checked = 0
    for index, tile in enumerate(server.tiles):
        if tile.bank is None or not tile.agents:
            continue
        reference = tile.recipes[Goods.food]['price']
        with HouseholdMealFunds(tile, 1) as funds:
            expected = meal_orders(tile, 1, reference, funds)
        native = subprocess.run([str(args.executable), str(args.snapshot), str(index), str(reference)],
                                text=True, capture_output=True, check=True).stdout
        decoded = [row.split() for row in native.splitlines()]
        rows = [(side, int(ident), int(qty), float(limit)) for side, ident, qty, limit in decoded if side != 'C']
        balances = {int(ident): (float(cash), float(deposit)) for side, ident, cash, deposit in decoded if side == 'C'}
        wanted = [(side, order['agent'].id, order['quantity'], order['limit_price'])
                  for side, key in (('B', 'buyers'), ('S', 'sellers')) for order in expected[key]]
        if rows != wanted:
            raise AssertionError((tile.name, rows, wanted))
        for actor in tile.agents:
            expected_balance = (float(actor.cash), float(tile.bank.deposits.get(actor, 0)))
            if balances[actor.id] != expected_balance:
                raise AssertionError((tile.name, actor.id, expected_balance, balances[actor.id]))
        checked += len(rows)
    print(f'{checked} submitted meal orders match Python')


if __name__ == '__main__':
    main()
