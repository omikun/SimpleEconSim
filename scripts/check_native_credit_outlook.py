"""Compare native household or company credit outlook against Python."""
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
    parser.add_argument('--corporate', action='store_true',
                        help='Seed and compare a furniture company outlook.')
    parser.add_argument('--unprofitable', action='store_true',
                        help='Remove reachable furniture demand for a loss case.')
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_market_outlook_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='isolate:local_market', trace_enabled=False)
    if args.corporate:
        from agent import Agent
        from economy.credit_policy import expected_result as corporate_expected
        tile = next(t for t in server.tiles if t.bank and Goods.furniture in t.recipes
                    and sum(working_adult(a, 1) and a.employer is None for a in t.agents) >= 3)
        workers = [a for a in tile.agents if working_adult(a, 1) and a.employer is None
                   and a.output not in (Goods.food, Goods.gov, Goods.none)][:3]
        firm = Agent(max(a.id for a in tile.agents) + 1)
        firm.region = firm.home_region = tile.name
        firm.home_currency = tile.home_currency
        firm._bank_ref = tile.bank
        firm.is_corporation = True
        firm.company_name = 'Credit Outlook Fixture'
        firm.output = Goods.furniture
        firm.employees = workers
        firm.max_employees = 4
        firm.wage = 1.0 if not args.unprofitable else 10000.0
        firm.shift_hours = 8.0
        firm.machinery_level = 1.0
        firm.broken_machinery = 0.0
        firm.cash = 0.0
        firm.business_closed = False
        firm.pay_mode = 'cash'
        firm.inv_set(Goods.wood, 1000)
        firm.inv_set(Goods.furniture, 0)
        for worker in workers:
            worker.employer = firm
            worker.work_fatigue = 0.0
            worker.is_striking = worker.in_revolt = False
        tile.agents.append(firm)
        buyer = next((a for a in tile.agents if a.is_government), None)
        if buyer is None:
            raise AssertionError('Corporate outlook fixture needs a funded buyer')
        sale = {'turn': 0, 'buyer': buyer.id, 'good': Goods.furniture.name, 'quantity': 100}
        tile.native_market_sales = [] if args.unprofitable else [sale]
        tile.economic_events = ([] if args.unprofitable else [{
            'kind': 'spot_sale', 'turn': 0, 'payer_id': buyer.id,
            'good': Goods.furniture.name, 'quantity': 100,
        }])
        actor = firm
    else:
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
    detail = None
    if args.corporate:
        from economy.firm_economics import operating_outlook
        detail = operating_outlook(actor, tile, 1)
        result = corporate_expected(tile, actor, 1)
    else:
        result = expected_result(tile, actor, 1)
    command = [str(args.executable), str(args.snapshot), str(actor.id)]
    if args.corporate:
        command.extend(('corporate', '1'))
    native = subprocess.run(command, capture_output=True, text=True, check=True)
    raw = native.stdout.split()
    if raw[:2] != ['1', '1'] or abs(float(raw[2]) - result) > 1e-9:
        raise AssertionError((actor.id, result, raw, detail, native.stderr))
    label = 'Company' if args.corporate else 'Wage-earner'
    print(f'{label} outlook matches Python: {result}')


if __name__ == '__main__':
    main()
