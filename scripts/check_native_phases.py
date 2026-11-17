"""Check native core mechanisms against the actual Python rules over 32 steps."""
import argparse
import json
import random
from pathlib import Path
import subprocess
import time
from native_snapshot import read_snapshot, write_snapshot


def run_native(executable, mode, source, target, count):
    result = subprocess.run([str(executable), mode, str(source), str(target), str(count)],
                            check=True, capture_output=True, text=True)
    return json.loads(result.stdout)


def check_rng(args, snapshot):
    graph = snapshot['state']['graph']
    root = dict(graph['objects'][graph['root']['ref']]['items'])
    state = root['python_rng']['tuple']
    generator = random.Random()
    generator.setstate((state[0], tuple(state[1]['tuple']), state[2]))
    target = args.output.with_suffix('.rng.coc')
    result = run_native(args.executable, 'rng', args.snapshot, target, 10000)
    lines = Path(str(target) + '.records.jsonl').read_text().splitlines()
    for i, line in enumerate(lines):
        expected = dict(word=generator.getrandbits(32), uniform=generator.random(),
                        below=generator.randrange(i % 997 + 1))
        if json.loads(line) != expected:
            raise AssertionError(f'RNG output differs at iteration {i}')
    restored = read_snapshot(target)['state']['graph']
    restored_root = dict(restored['objects'][restored['root']['ref']]['items'])
    saved = restored_root['python_rng']['tuple']
    if (saved[0], tuple(saved[1]['tuple']), saved[2]) != generator.getstate():
        raise AssertionError('Native RNG continuation differs')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    from native_world_fixture import create
    from demographics_consumption import consume_daily_food
    server, people, snapshot = create(args.seed)
    args.snapshot = args.output.with_suffix('.input.coc')
    write_snapshot(args.snapshot, snapshot)
    rng = check_rng(args, snapshot)
    from check_native_nonfood import check as check_nonfood
    nonfood = check_nonfood(args, server)
    target = args.output.with_suffix('.meals.coc')
    native = run_native(args.executable, 'meals', args.snapshot, target, 32)
    expected_eaten = []
    started = time.perf_counter()
    for turn in range(1, 33):
        for tile in server.tiles:
            tile._last_turn = turn
            for person in tile.agents:
                if person.alive and not person.is_corporation and not person.is_government and not getattr(person, 'military_unit_id', None):
                    eaten = consume_daily_food(person, region=tile, turn=turn)
                    expected_eaten.append((turn, person.id, eaten))
    python_seconds = time.perf_counter() - started
    lines = Path(str(target) + '.records.jsonl').read_text().splitlines()
    actual_eaten = [(r['turn'], r['actor_id'], r['eaten']) for line in lines if (r := json.loads(line))]
    if actual_eaten != expected_eaten:
        for i, (left, right) in enumerate(zip(expected_eaten, actual_eaten, strict=True)):
            if left != right:
                raise AssertionError(f'Meal {i} differs: {left} != {right}')
    graph = read_snapshot(target)['state']['graph']
    objects = graph['objects']
    natives = {obj['fields']['id']: obj['fields'] for obj in objects
               if obj['type'] == 'agent.Agent'}
    for person in people:
        fields = natives[person.id]
        extras = dict(objects[fields['_extra_attrs']['ref']]['items'])
        for name in ('calorie_need_kcal', 'energy_reserve_kcal', 'last_calories_eaten',
                     'calorie_deficit_kcal', 'calorie_surplus_kcal', 'hungry_steps', 'food_consumed_turn'):
            actual = fields.get(name, extras.get(name))
            if getattr(person, name) != actual:
                raise AssertionError(f'Actor {person.id} {name}: {getattr(person, name)} != {actual}')
        for wallet in ('inventory', 'inventory_foreign', 'inventory_export'):
            if list(getattr(person, wallet)) != objects[fields[wallet]['ref']]['items']:
                raise AssertionError(f'Actor {person.id} {wallet} differs')
        memory = dict(objects[fields['memory']['ref']]['items'])
        if person.memory['mem_hunger'] != objects[memory['mem_hunger']['ref']]['items']:
            raise AssertionError(f'Actor {person.id} hunger memory differs')
    report = dict(seed=args.seed, people=len(people), steps=32, rng=rng, nutrition=native, nonfood=nonfood,
                  python_nutrition_seconds=python_seconds, nutrition_and_rng_equal=True,
                  coverage='Isolated nutrition and RNG mechanisms. Whole-turn parity remains pending.')
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
