"""Measure copying real labor-census shapes; full turns remain the acceptance test."""
import argparse
import json
from pathlib import Path
from statistics import median
from types import SimpleNamespace
import time

from agent import Agent
from labor_census_trace import tile_labor_census
from native_acceleration import kernels
from trace_packing import freeze, python_freeze


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if kernels() is None:
        parser.error('Build current C++ kernels before measuring')
    rows = []
    for size in (16, 128, 512):
        census = tile_labor_census(SimpleNamespace(agents=[Agent(0) for _ in range(size)], _last_turn=32))
        budgets = [[0], [0]]
        assert python_freeze(census, budgets[0]) == freeze(census, budgets[1])
        assert budgets[0] == budgets[1]
        pairs = []
        for repeat in range(10):
            order = [('python', python_freeze), ('cpp', freeze)]
            if repeat % 2: order.reverse()
            pair = {}
            for name, function in order:
                started = time.thread_time()
                for _ in range(100): function(census, [0])
                pair[name] = (time.thread_time() - started) / 100
            pairs.append(pair)
        rows.append(dict(people=size, pairs=pairs,
            paired_median_ratio=median(p['cpp'] / p['python'] for p in pairs)))
    result = dict(kernel_source=kernels().SOURCE_SHA256, rows=rows,
                  note='Actual tile_labor_census output; copying only, including budget updates.')
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
