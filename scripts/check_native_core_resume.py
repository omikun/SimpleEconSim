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


def without_actor_turn_summaries(value):
    if isinstance(value, dict):
        return {key: without_actor_turn_summaries(item)
                for key, item in value.items() if key != 'actor_turn_summaries'}
    if isinstance(value, list):
        return [without_actor_turn_summaries(item) for item in value]
    return value


def normalize_actor_extra_attribute_order(state):
    objects = state['graph']['objects']
    by_id = {obj['id']: obj for obj in objects}
    for obj in objects:
        if obj.get('type') != 'agent.Agent':
            continue
        extra = obj.get('fields', {}).get('_extra_attrs')
        if not isinstance(extra, dict) or set(extra) != {'ref'}:
            continue
        attributes = by_id[extra['ref']]
        if attributes.get('type') != 'builtins.dict':
            continue
        attributes['items'] = sorted(attributes.get('items', []), key=lambda pair: pair[0])
        attributes['insertion_keys'] = sorted(attributes.get('insertion_keys', []))
    return state


def gameplay_records(records, ignore_actor_summaries):
    if not ignore_actor_summaries:
        return records
    return [row for row in records if row.get('kind') != 'actor_turn_summary']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    parser.add_argument('--mode', choices=('core-preview', 'meal-market-preview'), default='core-preview')
    parser.add_argument('--turns', type=int, default=32)
    parser.add_argument('--ignore-actor-turn-summaries', action='store_true',
                        help='Compare gameplay state/events while reporting actor summary telemetry separately.')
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
    if args.ignore_actor_turn_summaries:
        full_state = normalize_actor_extra_attribute_order(without_actor_turn_summaries(full['state']))
        resumed_state = normalize_actor_extra_attribute_order(without_actor_turn_summaries(resumed['state']))
    else:
        full_state, resumed_state = full['state'], resumed['state']
    left, right = reachable_graph(full_state), reachable_graph(resumed_state)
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
    full_event_rows = ordered_records(paths[0])
    split_event_rows = ordered_records(paths[1]) + ordered_records(paths[2])
    summary_events = [row for row in full_event_rows if row.get('kind') == 'actor_turn_summary']
    resumed_summary_events = [row for row in split_event_rows if row.get('kind') == 'actor_turn_summary']
    summary_mismatch_count = sum(a != b for a, b in zip(summary_events, resumed_summary_events))
    summary_mismatch_count += abs(len(summary_events) - len(resumed_summary_events))
    uninterrupted_events = gameplay_records(full_event_rows, args.ignore_actor_turn_summaries)
    split_events = gameplay_records(split_event_rows, args.ignore_actor_turn_summaries)
    if uninterrupted_events != split_events:
        mismatch = next((i for i, pair in enumerate(zip(uninterrupted_events, split_events))
                         if pair[0] != pair[1]), min(len(uninterrupted_events), len(split_events)))
        left = uninterrupted_events[mismatch] if mismatch < len(uninterrupted_events) else '<end>'
        right = split_events[mismatch] if mismatch < len(split_events) else '<end>'
        raise AssertionError(f'Ordered resumed events differ at row {mismatch}: {left!r} != {right!r}')
    frequent = read_snapshot(paths[3])
    frequent_state = (normalize_actor_extra_attribute_order(
        without_actor_turn_summaries(frequent['state'])) if args.ignore_actor_turn_summaries
        else frequent['state'])
    if (reachable_graph(frequent_state) != left or frequent['native_core_preview'] != full['native_core_preview']
            or frequent['native_execution'] != full['native_execution']):
        raise AssertionError('Saving after each turn changed reachable state or continuation caches')
    frequent_events = gameplay_records(ordered_records(paths[3]), args.ignore_actor_turn_summaries)
    if uninterrupted_events != frequent_events:
        raise AssertionError('Frequent checkpoints changed ordered events')
    report = dict(native_state_equal=True, repeated_save_state_equal=True, reachable_objects=len(left['objects']),
                  ordered_events_equal=True, event_count=len(uninterrupted_events), snapshots=results,
                  actor_turn_summaries_ignored=args.ignore_actor_turn_summaries,
                  actor_turn_summary_event_count=len(summary_events),
                  actor_turn_summary_mismatches=summary_mismatch_count,
                  comparison='Reachable state and continuation caches are compared independently from ordered gameplay events. Actor turn summaries can be excluded from gameplay-state comparison and are reported separately.')
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
