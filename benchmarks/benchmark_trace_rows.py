"""Compare unchanged inline record construction with its native replacement.

Extract both blocks from their real emit methods so Python call/keyword costs
are matched and the reference isn't made slower by an artificial generic loop.
This measures construction only; full-turn runs remain the acceptance test.
"""
import argparse
import ast
import json
from pathlib import Path
import subprocess
import statistics
import time
from types import SimpleNamespace

from trace_rows import build_row
from native_acceleration import kernels


def builder(source):
    module = ast.parse(source)
    cls = next(node for node in module.body if isinstance(node, ast.ClassDef) and node.name == 'RunTrace')
    emit = next(node for node in cls.body if isinstance(node, ast.FunctionDef) and node.name == 'emit')
    start = next(i for i, node in enumerate(emit.body) if isinstance(node, ast.Assign)
                 and any(isinstance(t, ast.Name) and t.id == 'row' for t in node.targets))
    stop = next(i for i, node in enumerate(emit.body[start:], start)
                if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id == 'shipment_id' for t in node.targets))
    emit.name = 'construct'
    emit.decorator_list = []
    emit.body = [ast.parse("sequence = clock['next']").body[0], *emit.body[start:stop], ast.Return(ast.Name('row', ast.Load()))]
    scope = {'SCHEMA_VERSION': 1, 'build_row': build_row}
    exec(compile(ast.fix_missing_locations(ast.Module([emit], [])), '<actual-row-block>', 'exec'), scope)
    return scope['construct']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline-ref', default='2741222')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if kernels() is None:
        parser.error('Build the current C++ kernels before measuring')
    old = subprocess.check_output(['git', 'show', args.baseline_ref + ':trace/run_trace.py'], text=True)
    current = Path('trace/run_trace.py').read_text()
    python, native = builder(old), builder(current)
    trace = SimpleNamespace(run_id='run', branch_id='main')
    clock = {'next': 100, 'turn': 3, 'epoch': 0, 'phase': 'production'}
    fields = dict(kind='test', record_class='calculation', subject={'type': 'agent', 'id': 7},
        metric_id='test.quantity', before=3, after=4.5, unit='units', inputs={'quantity': 1.5},
        formula_id='test.v1', cause_event_ids=['run:99'])
    a, b = python(trace, clock, **fields), native(trace, clock, **fields)
    assert a == b and list(a) == list(b)
    result = {'baseline_ref': args.baseline_ref, 'records_per_repeat': 20000,
              'kernel_source': kernels().SOURCE_SHA256,
              'note': 'Matched actual emit blocks; excludes replay, provenance, encoding and I/O.'}
    samples = {'python': [], 'cpp': []}
    pairs = []
    for repeat in range(10):
        order = [('python', python), ('cpp', native)]
        if repeat % 2:
            order.reverse()
        pair = {}
        for name, function in order:
            started = time.thread_time()
            for _ in range(result['records_per_repeat']):
                function(trace, clock, **fields)
            seconds = (time.thread_time() - started) / result['records_per_repeat']
            samples[name].append(seconds)
            pair[name] = seconds
        pairs.append(pair)
    result.update(samples=samples, pairs=pairs,
                  paired_median_ratio=statistics.median(p['cpp'] / p['python'] for p in pairs))
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
