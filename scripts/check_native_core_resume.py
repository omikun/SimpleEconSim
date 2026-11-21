"""Compare uninterrupted and fresh-process native core continuation graphs."""
import argparse
import json
from pathlib import Path
import subprocess
from collections import deque
from native_snapshot import read_snapshot


def reachable_graph(state):
    graph = state['graph']
    objects = graph['objects']
    identities, queue = {}, deque()
    def encode(value):
        if isinstance(value, dict):
            if set(value) == {'ref'}:
                original = value['ref']
                if original not in identities:
                    identities[original] = len(identities)
                    queue.append(original)
                return {'ref': identities[original]}
            return {key: encode(value[key]) for key in sorted(value)}
        if isinstance(value, list):
            return [encode(item) for item in value]
        return value
    root = encode(graph['root'])
    rows = []
    while queue:
        original = queue.popleft()
        obj = {key: value for key, value in objects[original].items() if key != 'id'}
        rows.append(encode(obj))
    return dict(root=root, objects=rows)


def ordered_records(snapshot_path):
    records = Path(str(snapshot_path) + '.records.jsonl')
    return [json.loads(line) for line in records.read_text().splitlines()]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    parser.add_argument('--mode', choices=('core-preview', 'meal-market-preview'), default='core-preview')
    parser.add_argument('--turns', type=int, default=32)
    args = parser.parse_args()
    if args.turns < 2:
        parser.error('--turns must be at least 2')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    paths = [args.output.with_suffix('.full.coc'), args.output.with_suffix('.half.coc'), args.output.with_suffix('.resumed.coc'), args.output.with_suffix('.frequent.coc')]
    results = []
    half = args.turns // 2
    for source, target, turns in [(args.input, paths[0], args.turns), (args.input, paths[1], half), (paths[1], paths[2], args.turns - half)]:
        result = subprocess.run([str(args.executable), args.mode, str(source), str(target), str(turns)],
                                check=True, text=True, capture_output=True)
        results.append(json.loads(result.stdout))
    result = subprocess.run([str(args.executable), args.mode, str(args.input), str(paths[3]), str(args.turns), '1'],
                            check=True, text=True, capture_output=True)
    results.append(json.loads(result.stdout))
    full, resumed = read_snapshot(paths[0]), read_snapshot(paths[2])
    if full['turn'] != args.turns or resumed['turn'] != args.turns:
        raise AssertionError('Native continuation clock differs')
    left, right = reachable_graph(full['state']), reachable_graph(resumed['state'])
    if left != right:
        for i, (a, b) in enumerate(zip(left['objects'], right['objects'])):
            if a != b:
                print('FIRST NATIVE RESUME DIFFERENCE', i, str(a)[:1200], str(b)[:1200])
                break
        raise AssertionError('Reachable native continuation state differs')
    if full['native_core_preview'] != resumed['native_core_preview']:
        raise AssertionError('Native execution-cache continuation differs')
    if full['native_execution'] != resumed['native_execution']:
        raise AssertionError('Native execution-cache continuation differs')
    uninterrupted_events = ordered_records(paths[0])
    split_events = ordered_records(paths[1]) + ordered_records(paths[2])
    if uninterrupted_events != split_events:
        mismatch = next((i for i, pair in enumerate(zip(uninterrupted_events, split_events))
                         if pair[0] != pair[1]), min(len(uninterrupted_events), len(split_events)))
        left = uninterrupted_events[mismatch] if mismatch < len(uninterrupted_events) else '<end>'
        right = split_events[mismatch] if mismatch < len(split_events) else '<end>'
        raise AssertionError(f'Ordered resumed events differ at row {mismatch}: {left!r} != {right!r}')
    frequent = read_snapshot(paths[3])
    if (reachable_graph(frequent['state']) != left or frequent['native_core_preview'] != full['native_core_preview']
            or frequent['native_execution'] != full['native_execution']):
        raise AssertionError('Saving after each turn changed reachable state or continuation caches')
    frequent_events = ordered_records(paths[3])
    if uninterrupted_events != frequent_events:
        raise AssertionError('Frequent checkpoints changed ordered events')
    report = dict(native_state_equal=True, repeated_save_state_equal=True, reachable_objects=len(left['objects']),
                  ordered_events_equal=True, event_count=len(uninterrupted_events), snapshots=results,
                  comparison='Every reachable state field and reference, renumbering only graph object identities. Cached execution state and ordered gameplay events are compared separately.')
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
