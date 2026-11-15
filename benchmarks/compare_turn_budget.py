"""Compare paired turn-budget runs, including the complete canonical economy."""
import argparse
import gc
import json
from pathlib import Path
import tempfile

from client.web.inspector_verification import compare_object_streams
from client.web.verify_economic_recording import object_stream


def compare(left, right, *, changed_source=False):
    reports = [json.loads((p / 'report.json').read_text()) for p in (left, right)]
    keys = ('seed', 'tiles', 'flags', 'settings', 'trace', 'metrics_digest',
            'python_rng', 'numpy_rng', 'violations')
    if not changed_source:
        keys += ('revision', 'source_signature')
    for key in keys:
        if reports[0][key] != reports[1][key]:
            raise ValueError('Paired runs differ: ' + key)
    if not all(r['source_unchanged'] for r in reports):
        raise ValueError('Gameplay source changed during a run')
    rows = [r['turns'] for r in reports]
    if len(rows[0]) != len(rows[1]):
        raise ValueError('Turn coverage differs')
    for a, b in zip(*rows):
        if {k: v for k, v in a.items() if k not in ('seconds', 'profiled')} != {
                k: v for k, v in b.items() if k not in ('seconds', 'profiled')}:
            raise ValueError('Turn census or profiling schedule differs')
    with tempfile.TemporaryDirectory(prefix='turn-budget-objects-') as temporary:
        streams = [Path(temporary) / name for name in ('left.jsonl', 'right.jsonl')]
        roots = []
        for source, destination, report in zip((left, right), streams, reports):
            signature, root = object_stream(source / 'state.json', destination)
            if signature != report['state_signature']:
                raise ValueError('Saved state does not match its recorded hash')
            roots.append(root)
            gc.collect()
        if roots[0] != roots[1]:
            raise ValueError('Canonical graph roots differ')
        state = compare_object_streams(*streams)
    return dict(left=str(left), right=str(right), gameplay_equal=True,
                changed_source=changed_source,
                source_signatures=[r['source_signature'] for r in reports],
                revisions=[r['revision'] for r in reports],
                census_metrics_rng_equal=True, state=state,
                latency=[r['latency'] for r in reports],
                last_ten_latency=[r['last_ten_latency'] for r in reports],
                note='Only declared opaque treaty identities are normalized. '
                     'All other canonical state is compared exactly. '
                     'Profiled turns are excluded from latency summaries.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('left', type=Path)
    parser.add_argument('right', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--changed-source', action='store_true',
                        help='Compare an optimization against another revision; state remains exact')
    args = parser.parse_args()
    result = compare(args.left, args.right, changed_source=args.changed_source)
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
