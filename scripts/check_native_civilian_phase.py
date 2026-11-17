"""Verify interleaved native civilian consumption in CPython's shuffled order."""
import argparse
import json
from pathlib import Path
import random
import subprocess
from native_snapshot import read_snapshot, write_snapshot
from native_world_fixture import create


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    from demographics_consumption import consume_daily_food, consume_goods
    from goods import profession
    from random_cache import rand
    from types import SimpleNamespace
    server, people, snapshot = create(args.seed)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    source = args.output.with_suffix('.input.coc')
    target = args.output.with_suffix('.native.coc')
    write_snapshot(source, snapshot)
    native = subprocess.run([str(args.executable), 'civilian-consumption', str(source), str(target), '40'],
                            check=True, text=True, capture_output=True)
    provinces = [province for nation in server.nations for province in nation.provinces]
    covered = {id(tile) for province in provinces for tile in province.tiles}
    region_order = [tile for province in provinces for tile in province.tiles]
    region_order.extend(tile for tile in server.tiles if id(tile) not in covered)
    expected_meals = []
    for turn in range(1, 41):
        for tile in region_order:
            tile._last_turn = turn
            context = SimpleNamespace(source_region=tile, goods=tile.goods,
                                      recipes=tile.recipes, profession=profession)
            random.shuffle(tile.agents)
            rand.reset()
            for person in tile.agents:
                if person.alive and not person.is_corporation and not person.is_government and not getattr(person, 'military_unit_id', None):
                    consume_goods(context, person, 0, 0, 0)
                    eaten = consume_daily_food(person, region=tile, turn=turn)
                    expected_meals.append((turn, person.id, eaten, person.calorie_deficit_kcal))
    records = [json.loads(line) for line in Path(str(target) + '.records.jsonl').read_text().splitlines()]
    actual_meals = [(r['turn'], r['actor_id'], r['eaten'], r['deficit_after']) for r in records if 'eaten' in r]
    if expected_meals != actual_meals:
        for i, (left, right) in enumerate(zip(expected_meals, actual_meals, strict=True)):
            if left != right:
                raise AssertionError(f'Civilian meal/order {i}: {left} != {right}')
    graph = read_snapshot(target)['state']['graph']
    objects = graph['objects']
    root = dict(objects[graph['root']['ref']]['items'])
    fields = {o['fields']['id']: o['fields'] for o in objects if o['type'] == 'agent.Agent'}
    for person in people:
        native_fields = fields[person.id]
        for wallet in ('inventory', 'inventory_foreign', 'inventory_export'):
            if list(getattr(person, wallet)) != objects[native_fields[wallet]['ref']]['items']:
                raise AssertionError(f'{person.id} {wallet} mismatch')
        for key in ('calorie_deficit_kcal', 'calorie_surplus_kcal', 'last_calories_eaten', 'energy_reserve_kcal', 'hungry_steps'):
            if getattr(person, key) != native_fields[key]:
                raise AssertionError(f'{person.id} {key} mismatch')
        memory = dict(objects[native_fields['memory']['ref']]['items'])
        if person.memory['mem_hunger'] != objects[memory['mem_hunger']['ref']]['items']:
            raise AssertionError(f'{person.id} hunger ring mismatch')
    for tile, reference in zip(server.tiles, objects[root['tiles']['ref']]['items'], strict=True):
        members = objects[objects[reference['ref']]['fields']['agents']['ref']]['items']
        ids = [objects[member['ref']]['fields']['id'] for member in members]
        if [a.id for a in tile.agents] != ids:
            raise AssertionError('Final actor order differs')
    saved_rng = root['python_rng']['tuple']
    if (saved_rng[0], tuple(saved_rng[1]['tuple']), saved_rng[2]) != random.getstate():
        raise AssertionError('Interleaved RNG state differs')
    cache = next(o['fields'] for o in objects if o['type'] == 'random_cache.RandomCache')
    if cache['_idx'] != rand._idx or objects[cache['_buf']['ref']]['items'] != rand._buf:
        raise AssertionError('Interleaved random cache differs')
    from check_native_trace import check as check_trace
    trace = check_trace(str(target) + '.records.jsonl')
    report = dict(seed=args.seed, people=len(people), iterations=40, meals=len(actual_meals),
                  native=json.loads(native.stdout), trace=trace, actor_state_and_rng_equal=True,
                  coverage='Civilian meal/nonfood phase including shuffle and cache. Whole-turn parity pending.')
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
