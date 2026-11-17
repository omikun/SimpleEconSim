"""Check native opening calculations across a full 80-turn climate cycle."""
import argparse
import json
from pathlib import Path
import subprocess
from native_snapshot import read_snapshot, write_snapshot
from native_world_fixture import create


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    from simulation_semantics import canonical_state
    from secular_climate import get_secular_climate
    from nutrition import update_dependent_need
    from goods import Goods
    server, people, snapshot = create(4243)
    for i, person in enumerate(people[:5]):
        person.is_native_child = True
        person.birth_round = -i * 3
    for i, tile in enumerate(server.tiles):
        tile.col_multiplier = [0.01, 1.0, 2.5][i % 3]
    snapshot['state'] = canonical_state(server.tiles, server.nations, extra={'turn': 0})
    args.output.parent.mkdir(parents=True, exist_ok=True)
    source = args.output.with_suffix('.input.coc')
    target = args.output.with_suffix('.native.coc')
    write_snapshot(source, snapshot)
    result = subprocess.run([str(args.executable), 'opening', str(source), str(target), '80'],
                            check=True, text=True, capture_output=True)
    records = [json.loads(line) for line in Path(str(target) + '.records.jsonl').read_text().splitlines()]
    for turn, row in enumerate(records, 1):
        climate = get_secular_climate(turn)
        costs = []
        for tile in server.tiles:
            recipes = tile.recipes
            costs.append(max(0.1, (4 * recipes[Goods.food]['price'] + recipes[Goods.wood]['price']
                          + 0.25 * recipes[Goods.furniture]['price']) * tile.col_multiplier * climate['col_modifier']))
        needs = []
        for tile in server.tiles:
            for person in tile.agents:
                update_dependent_need(person, turn)
                if person.is_native_child:
                    needs.append([person.id, person.calorie_need_kcal])
        expected = dict(turn=turn, costs=costs, dependent_needs=needs)
        if row != expected:
            raise AssertionError(f'Opening iteration {turn} differs')
    graph = read_snapshot(target)['state']['graph']
    objects = graph['objects']
    root = dict(objects[graph['root']['ref']]['items'])
    for reference in objects[root['tiles']['ref']]['items']:
        fields = objects[reference['ref']]['fields']
        climate = dict(objects[fields['secular_climate']['ref']]['items'])
        if climate != get_secular_climate(80):
            raise AssertionError('Final climate record differs')
        if fields['_last_turn'] != 80:
            raise AssertionError('Opening clock differs')
    from check_native_trace import check as check_trace
    trace = check_trace(str(target) + '.records.jsonl')
    report = dict(native=json.loads(result.stdout), trace=trace, opening_calculations_equal=True,
                  coverage='Opening cost/age calculations and counters. Food initialization and institutional opening remain separate work.')
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
