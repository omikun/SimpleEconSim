"""Compare complete proposal preparation, ranking and evidence construction."""
import argparse
from contextlib import nullcontext
import json
from pathlib import Path
from statistics import median
import time
from unittest.mock import patch

from career_transitions import _collect_proposals_python, populations
from career_proposal_batch import collect
from native_acceleration import kernels
from read_observations import read_scope
from tests.test_career_transitions import fixture, firm
from benchmarks.career_reference import originals, scalar_policies, REVISION


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if kernels() is None: parser.error('Build current C++ kernels before measuring')
    originals()  # Source extraction is outside all measured intervals.
    results = []
    for size, count in ((32, 4), (128, 16), (512, 64)):
        region, people = fixture(size)
        for p in people: p.calorie_deficit_kcal = 500
        firms = [firm(region, wage=10 + i % 3) for i in range(count)]
        counts = populations(region, 3)
        pairs = []
        with patch('run_trace.emit', new=lambda *a, **kw: None):
            for repeat in range(6):
                order = [('python', _collect_proposals_python), ('cpp', collect)]
                if repeat % 2: order.reverse()
                pair = {}
                for name, function in order:
                    region.career_choice_log = []; region.labor_decision_log = []
                    with scalar_policies() if name == 'python' else nullcontext():
                        started = time.thread_time()
                        with read_scope():
                            result = function(region, 3, counts, people, firms, True)
                        pair[name] = time.thread_time() - started
                    if result is NotImplemented: raise RuntimeError('Native frame declined benchmark input')
                pairs.append(pair)
        row = dict(people=size, firms=count, pairs=pairs,
                   median_ratio=median(p['cpp'] / p['python'] for p in pairs))
        results.append(row)
        print(json.dumps(row), flush=True)
    args.output.write_text(json.dumps(dict(kernel_source=kernels().SOURCE_SHA256, reference=REVISION,
        rows=results, note='Includes forecasts, funding quotes, array packing, native solve, result conversion '
        'and decision-log construction. Disk recording excluded; full-turn runs include it.'), indent=2) + '\n')


if __name__ == '__main__': main()
