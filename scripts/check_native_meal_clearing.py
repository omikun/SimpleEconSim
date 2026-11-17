"""Compare native household food auction settlement to the Python market."""
import argparse
from pathlib import Path
import subprocess

from food_economy import prepare_region
from goods import Goods
from household_finance import HouseholdMealFunds
from household_market import meal_orders
from region_market import clear_discriminatory
from sim_server.sim_server import SimServer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-meal-clearing'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_meal_orders_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    for tile in server.tiles:
        prepare_region(tile, 1)
    sales = 0
    for index, tile in enumerate(server.tiles):
        if tile.bank is None or not tile.agents:
            continue
        reference = tile.recipes[Goods.food]['price']
        with HouseholdMealFunds(tile, 1) as funds:
            orders = meal_orders(tile, 1, reference, funds)
            asks = sum(row['quantity'] for row in orders['sellers'])
            bids = sum(row['quantity'] for row in orders['buyers'])
            units, paid, _ = clear_discriminatory(tile, Goods.food, reference, asks, bids, [],
                                                  tile.agents, 1, local_orders=orders)
        native = subprocess.run([str(args.executable), str(args.snapshot), str(index), str(reference), 'clear'],
                                text=True, capture_output=True, check=True).stdout.splitlines()
        totals = native[0].split()
        if int(totals[1]) != units or abs(float(totals[2]) - paid) > 1e-9:
            raise AssertionError((tile.name, totals, units, paid))
        actors = {int(r[1]): tuple(map(float, r[2:])) for r in map(str.split, native[1:])}
        for actor in tile.agents:
            expected = (actor.cash, actor.inv_get(Goods.food, 0), actor.cost_get(Goods.food, 0),
                        getattr(actor, 'food_purchased', 0))
            actual = actors[actor.id]
            if any(abs(a - b) > 1e-9 for a, b in zip(expected, actual)):
                raise AssertionError((tile.name, actor.id, expected, actual))
        sales += units
    print(f'{sales} food units settled with matching Python balances and cost basis')


if __name__ == '__main__':
    main()
