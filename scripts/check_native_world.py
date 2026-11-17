"""Compare native import, shared identities and every materialized actor column."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from native_snapshot import read_snapshot


def expected_columns(envelope):
    graph = envelope['state']['graph']
    objects = graph['objects']

    def resolve(value):
        return objects[value['ref']]

    root = dict(resolve(graph['root'])['items'])
    tiles = resolve(root['tiles'])['items']
    regions, actors = [], []
    for region, reference in enumerate(tiles):
        tile = resolve(reference)
        fields = tile['fields']
        bank = resolve(fields['_institutions'])['fields']['bank']
        regions.append(dict(object=tile['id'], bank_object=None if bank is None else bank['ref']))
        for reference in resolve(fields['agents'])['items']:
            person = resolve(reference)['fields']
            employer = person['employer']
            actors.append(dict(id=person['id'], region=region, cash=person['cash'],
                               alive=person['alive'], employer=None if employer is None
                               else resolve(employer)['fields']['id'],
                               inventory=resolve(person['inventory'])['items']))
    return dict(regions=regions, actors=actors)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    restored = args.output.with_suffix('.roundtrip.coc')
    result = subprocess.run([str(args.executable), 'roundtrip', str(args.input), str(restored)],
                            check=True, text=True, capture_output=True)
    native = json.loads(result.stdout)
    before = read_snapshot(args.input)
    after = read_snapshot(restored)
    if before != after:
        raise AssertionError('Native round trip changed the semantic graph')
    expected = expected_columns(before)
    actual = json.loads(Path(str(restored) + '.index.json').read_text())
    if expected != actual:
        for group in ('regions', 'actors'):
            for row, (left, right) in enumerate(zip(expected[group], actual[group], strict=True)):
                if left != right:
                    raise AssertionError(f'{group} row {row}: {left} != {right}')
        raise AssertionError('Native columns differ')
    original = args.input.read_bytes()
    if original != restored.read_bytes():
        raise AssertionError('Native wire round trip changed bytes')
    report = dict(native=native, bytes=len(original), sha256=hashlib.sha256(original).hexdigest(),
                  binary_sha256=hashlib.sha256(args.executable.read_bytes()).hexdigest(),
                  objects=len(before['state']['graph']['objects']),
                  semantic_graph_equal=True, materialized_columns_equal=True,
                  wire_bytes_equal=True, normalization=before['state']['normalization'])
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
