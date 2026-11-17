"""Compare initial market financing with Python on a real exported world."""
import argparse
from pathlib import Path
import subprocess

from food_economy import prepare_region
from goods import Goods
from micro.region_market import decide_borrow_deposit
from nutrition import update_dependent_need
from secular_climate import get_secular_climate
from sim_server.sim_server import SimServer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--stressed', action='store_true')
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-market-finance'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_market_finance_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    snapshot = args.snapshot
    if args.stressed:
        from native_snapshot import execution_state, write_snapshot
        from simulation_semantics import canonical_state
        from world_config import GAMEPLAY_FLAGS_VERSION
        tile = next(t for t in server.tiles if t.bank is not None and t.agents)
        tile.food_opening_mode = 'authored'
        actors = [a for a in tile.agents if a.alive and not (a.is_government or a.is_corporation or a.is_trader)][:5]
        for actor in actors:
            actor.inv_set(Goods.food, 0)
            actor.inv_set(Goods.prepared_food, 0)
            actor.cash = 0
        actors[0].cash = 12
        tile.bank.Deposit(actors[0], 10, trace_region=tile, t=0)
        actors[0].cash = 0
        tile.bank.Borrow(0, actors[1], 40, trace_region=tile)
        actors[1].cash = 0
        snapshot = Path('/private/tmp/native-market-finance-stressed.coc')
        write_snapshot(snapshot, dict(schema_version=1, gameplay_flags_version=GAMEPLAY_FLAGS_VERSION,
            seed=args.seed, turn=0, profile='isolate:local_market', flags=server.gameplay_flags.as_dict(),
            native_execution=execution_state(server.tiles),
            goods=[dict(name=g.name, value=g.value) for g in Goods],
            state=canonical_state(server.tiles, server.nations, extra={'turn': 0})))
    for tile in server.tiles:
        prepare_region(tile, 1)
    for index, tile in enumerate(server.tiles):
        if tile.bank is None or not tile.agents:
            continue
        for actor in tile.agents:
            update_dependent_need(actor, 1)
        f, w, u = (tile.recipes[g]['price'] for g in (Goods.food, Goods.wood, Goods.furniture))
        tile.food_price = f
        tile.all_goods_price = f + w + u
        tile.cost_of_living = max(.1, (4 * f + w + .25 * u) * tile.col_multiplier * get_secular_climate(1)['col_modifier'])
        decide_borrow_deposit(tile, tile.agents, tile.all_goods_price, f, 1)
        raw = subprocess.run([str(args.executable), str(snapshot), str(index)],
                             capture_output=True, text=True, check=True).stdout.splitlines()
        bank = tuple(map(float, raw[0].split()[1:]))
        wanted = (tile.bank.total_liabilities, tile.bank.capital, tile.bank.total_deposits)
        if any(abs(a - b) > 1e-8 for a, b in zip(bank, wanted)):
            raise AssertionError((tile.name, 'bank', bank, wanted))
        rows = {int(r[1]): tuple(map(float, r[2:])) for r in map(str.split, raw[1:])}
        for actor in tile.agents:
            wanted = (actor.cash, tile.bank.deposits.get(actor, 0), len(actor.loans), actor.owed_this_turn(),
                      getattr(actor, 'remainingCash', 0))
            if any(abs(a - b) > 1e-8 for a, b in zip(rows[actor.id], wanted)):
                raise AssertionError((tile.name, actor.id, rows[actor.id], wanted))
        print(f'{tile.name}: {len(tile.agents)} actors match')
        # Compare one region per fresh bank state; shared bank regions must be
        # stepped together in a whole-turn comparison.
        break


if __name__ == '__main__':
    main()
