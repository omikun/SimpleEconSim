"""Compare the native core integration loop with complete Python core turns."""
import argparse
import json
from pathlib import Path
import random
import subprocess
import time
from native_snapshot import execution_state, read_snapshot, write_snapshot


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--turns', type=int, default=32)
    parser.add_argument('--institutions', action='store_true', help='Exercise resident loans, interest and stocked charities.')
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    from sim_server.sim_server import SimServer
    from simulation_semantics import canonical_state
    from world_config import GAMEPLAY_FLAGS_VERSION
    from goods import Goods
    from check_native_trace import check
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile='core', trace_enabled=False)
    if args.institutions:
        from econsim_trade_money import Loan
        banks = set()
        for tile in server.tiles:
            if tile.charity is not None:
                tile.charity.add_food(tile, 12.5)
            if tile.bank is None or tile.bank in banks:
                continue
            banks.add(tile.bank)
            people = [a for a in tile.agents if not a.is_government and not a.is_corporation]
            if not people:
                continue
            borrower = people[0]
            loan = Loan(tile.bank, borrower, 1000.0, .01)
            borrower.loans.append(loan)
            tile.bank.loans.append(loan)
            tile.bank.capital = 500.0
            tile.bank.base_deposit_interest_rate = .03
            for person in reversed(people[:4]):
                tile.bank.Deposit(person, min(person.cash, 20.0))
    snapshot = dict(schema_version=1, gameplay_flags_version=GAMEPLAY_FLAGS_VERSION,
                    seed=args.seed, turn=0, profile='core', flags=server.gameplay_flags.as_dict(),
                    native_execution=execution_state(server.tiles),
                    goods=[dict(name=g.name, value=g.value) for g in Goods],
                    state=canonical_state(server.tiles, server.nations, extra={'turn': 0}))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    source = args.output.with_suffix('.input.coc')
    target = args.output.with_suffix('.native.coc')
    write_snapshot(source, snapshot)
    native = subprocess.run([str(args.executable), 'core-preview', str(source), str(target), str(args.turns)],
                            check=True, text=True, capture_output=True)
    started = time.perf_counter()
    for _ in range(args.turns):
        server.step()
    python_seconds = time.perf_counter() - started
    expected_state = canonical_state(server.tiles, server.nations, extra={'turn': args.turns})
    write_snapshot(args.output.with_suffix('.python.coc'), dict(snapshot, turn=args.turns, state=expected_state))
    actual_state = read_snapshot(target)['state']
    graph = actual_state['graph']
    objects = graph['objects']
    root = dict(objects[graph['root']['ref']]['items'])
    fields = {o['fields']['id']: o['fields'] for o in objects if o['type'] == 'agent.Agent'}
    mismatches = []
    counts = {}
    def compare(key, expected, actual):
        if expected != actual:
            counts[key.split(':')[-1]] = counts.get(key.split(':')[-1], 0) + 1
            if len(mismatches) < 30:
                mismatches.append(dict(field=key, python=expected, native=actual))
    for tile in server.tiles:
        for actor in tile.agents:
            row = fields[actor.id]
            for name in ('cash', 'hungry_steps', 'energy_reserve_kcal', 'calorie_deficit_kcal',
                         'last_calories_eaten', 'consumption_multiplier', 'last_career_switch', 'livelihood_started_turn'):
                compare(f'{actor.id}:{name}', getattr(actor, name), row[name])
            for wallet in ('inventory', 'inventory_foreign', 'inventory_export'):
                compare(f'{actor.id}:{wallet}', list(getattr(actor, wallet)), objects[row[wallet]['ref']]['items'])
    def decode(value):
        if isinstance(value, list):
            return [decode(item) for item in value]
        if not isinstance(value, dict):
            return value
        if 'enum' in value:
            return value['name']
        if set(value) == {'ref'}:
            obj = objects[value['ref']]
            if obj['type'] == 'agent.Agent':
                return obj['fields']['id']
            if 'items' in obj:
                if obj['type'] in ('builtins.dict', 'collections.defaultdict'):
                    return {decode(k): decode(v) for k, v in obj['items']}
                return [decode(item) for item in obj['items']]
            if obj['type'] == 'supply_rights.WaterRight':
                return {k: decode(v) for k, v in obj['fields'].items()}
            raise AssertionError('Unsupported domain projection ' + obj['type'])
        return {k: decode(v) for k, v in value.items()}
    native_regions = {obj['fields']['name']: obj['fields'] for obj in objects if obj['type'] == 'micro.region.core.Region'}
    for tile in server.tiles:
        native_tile = native_regions[tile.name]
        for name in ('farms', 'food_initialization', 'water_allocations', 'water_allocation_events', 'career_events', 'households', 'household_people'):
            expected = getattr(tile, name, [] if name == 'career_events' else {})
            if name == 'household_people':
                expected = {ident: actor.id for ident, actor in expected.items()}
            compare(f'{tile.name}:{name}', expected, decode(native_tile[name]) if name in native_tile else ([] if name == 'career_events' else {}))
        compare(f'{tile.name}:water_rights', [vars(right) for right in tile.water_rights], decode(native_tile['water_rights']))
        compare(f'{tile.name}:granary_stock', tile.granary_stock, native_tile.get('granary_stock'))
        institution = objects[native_tile['_institutions']['ref']]['fields']
        if tile.bank is not None:
            bank = objects[institution['bank']['ref']]['fields']
            for name in ('capital', 'total_deposits', 'total_liabilities', 'total_deposit_interest_paid'):
                compare(f'{tile.name}:bank.{name}', getattr(tile.bank, name), bank[name])
            compare(f'{tile.name}:bank.deposits', {a.id: value for a, value in tile.bank.deposits.items()}, decode(bank['deposits']))
        if tile.charity is not None:
            charity = objects[institution['charity']['ref']]['fields']
            compare(f'{tile.name}:charity_log', tile.charity.log, decode(charity['log']))
            compare(f'{tile.name}:charity_stocks', tile.charity.food_by_site_milli, decode(charity['food_by_site_milli']))
        if tile.gov is not None:
            government = objects[institution['gov']['ref']]['fields']
            compare(f'{tile.name}:government_stocks', tile.gov.food_by_site_milli, decode(government['food_by_site_milli']))
    for tile in server.tiles:
        for actor in tile.agents:
            compare(f'{actor.id}:primary_livelihood', getattr(actor.primary_livelihood, 'name', None), decode(fields[actor.id]['primary_livelihood']))
    saved = root['python_rng']['tuple']
    rng_equal = (saved[0], tuple(saved[1]['tuple']), saved[2]) == random.getstate()
    trace = check(str(target) + '.records.jsonl')
    from native_state_diff import graph_differences
    complete_state = graph_differences(expected_state, actual_state)
    report = dict(seed=args.seed, turns=args.turns, institutions_fixture=args.institutions, native=json.loads(native.stdout),
                  python_seconds=python_seconds, compared_actor_fields_equal=not counts,
                  python_rng_equal=rng_equal, mismatch_counts=counts, first_mismatches=mismatches,
                  trace=trace, coverage='Integration preview. Complete state and game-event parity pending.')
    report['complete_state'] = complete_state
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({**report, 'complete_state': {key: value for key, value in complete_state.items()
                                                  if key != 'fields'}}, indent=2))
    if counts or not rng_equal:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
