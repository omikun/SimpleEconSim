"""Measure sparse work indexing plus the actual farm proficiency reductions.

Includes native packing and Python eligibility checks. Reference loops match
the original production scans; neither path commits production or learning.
Full-turn and multi-farm learning tests cover those separate responsibilities.
"""
import argparse
import hashlib
import json
from pathlib import Path
import random
import statistics
import time
from types import SimpleNamespace

from agent import Agent
from abundance import proficiency
from farm_work import index_work
from goods import Goods
from native_acceleration import kernels


def dense(region, people, work_rows):
    result = []
    for key in region.farms:
        supplied = sum(row.get('activities', {}).get(key, 0) for row in work_rows.values())
        workers = [(people[pid], row.get('activities', {}).get(key, 0))
                   for pid, row in work_rows.items() if pid in people]
        practice = sum(proficiency(person, Goods.food) * work for person, work in workers) / supplied if supplied > 0 else 1.0
        contributors = tuple(pid for pid, row in work_rows.items()
                             if row.get('activities', {}).get(key, 0) > 0 and pid in people)
        result.append((supplied, practice, contributors))
    return result


def sparse(region, people, work_rows):
    rows = index_work(region, people, work_rows, needs_practice=True)
    if rows is None:
        raise RuntimeError('Native farm work frame was not accepted')
    return [(supplied, sum(proficiency(person, Goods.food) * work for person, work in workers) / supplied
             if supplied > 0 else 1.0, tuple(person.id for person, work in workers if work > 0))
            for supplied, workers in rows]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if kernels() is None:
        parser.error('Build the current C++ kernels before measuring')
    rng, batches = random.Random(8433), []
    for farms, workers in ((20, 128), (100, 512), (400, 2048)):
        names = [f'farm:{i}' for i in range(farms)]
        people, work_rows = {}, {}
        for _ in range(workers):
            person = Agent(0)
            person.productive_practice = {'food': rng.random() * 50}
            people[person.id] = person
            work_rows[person.id] = {'activities': {key: rng.random() for key in rng.sample(names, 2)}}
        region = SimpleNamespace(farms=dict.fromkeys(names))
        reference, actual = dense(region, people, work_rows), sparse(region, people, work_rows)
        if reference != actual:
            raise AssertionError('Work or practice results differ')
        pairs = []
        for repeat in range(6):
            order = [('python', dense), ('cpp_sparse', sparse)]
            if repeat % 2:
                order.reverse()
            pair = {}
            for name, function in order:
                started = time.thread_time()
                function(region, people, work_rows)
                pair[name] = time.thread_time() - started
            pairs.append(pair)
        batches.append(dict(farms=farms, people=workers, pairs=pairs,
            median_ratio=statistics.median(p['cpp_sparse'] / p['python'] for p in pairs),
            result_sha256=hashlib.sha256(json.dumps(actual).encode()).hexdigest()))
    result = dict(kernel_source=kernels().SOURCE_SHA256, batches=batches,
                  note=__doc__)
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
