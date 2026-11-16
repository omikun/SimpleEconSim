"""Sparse farm work retains reduction order and live cross-farm learning."""
import copy
import random
import struct
import unittest
from decimal import Decimal
from types import SimpleNamespace
from unittest.mock import patch

from agent import Agent
from farm_work import index_work
from native_acceleration import kernels
from world_config import FULL_GAMEPLAY_FLAGS


@unittest.skipUnless(kernels(), 'Optional C++ kernels are not built')
class FarmWorkTests(unittest.TestCase):
    def test_sparse_columns_match_dense_order_and_numeric_types(self):
        rng = random.Random(7451)
        names = tuple(f'farm:{i}' for i in range(35))
        people = {i: SimpleNamespace(id=i) for i in range(80)}
        values = [0, 1, 2, 0.0, -0.0, .1, 1e16, 1e-20]
        work_rows = {i: {'activities': {key: rng.choice(values)
                     for key in rng.sample(names, rng.randrange(6))}}
                     for i in range(100)}
        actual = kernels().index_farm_work(names, work_rows, people)
        self.assertIsNotNone(actual)
        for name, (supplied, workers) in zip(names, actual):
            expected = sum(row['activities'].get(name, 0) for row in work_rows.values())
            self.assertIs(type(supplied), type(expected))
            self.assertEqual(struct.pack('d', supplied), struct.pack('d', expected))
            pairs = [(people[pid], row['activities'][name]) for pid, row in work_rows.items()
                     if pid in people and name in row['activities']]
            self.assertEqual(len(workers), len(pairs))
            for (a, b), (p, w) in zip(workers, pairs):
                self.assertIs(a, p)
                self.assertIs(b, w)

    def test_empty_missing_and_unsupported_inputs_keep_reference(self):
        self.assertEqual(kernels().index_farm_work((), {}, {}), ())
        self.assertEqual(kernels().index_farm_work(('farm',), {1: {}}, {}), ((0, ()),))
        for value in (Decimal('1'), 10**40, float('nan'), -1):
            self.assertIsNone(kernels().index_farm_work(('farm',), {1: {'activities': {'farm': value}}}, {}))
        self.assertIsNone(kernels().index_farm_work(('farm', 'farm'), {}, {}))

    def test_multi_farm_learning_is_read_after_each_prior_operation(self):
        import agriculture
        worker, idle = Agent(0), Agent(0)
        worker.productive_practice = {'food': 0.0}
        crop = dict(closed=False, last_turn=None, tend_work=0.0, growth_sum=0.0, growth_count=0)
        r = SimpleNamespace(name='native-work', agents=[worker, idle], _last_turn=2,
            seasonal_phase_offset=0, _gameplay_flags=FULL_GAMEPLAY_FLAGS, abundance_enabled=True,
            farms={f'farm:{i}': dict(crop=dict(crop), area=1.0, operator_id=worker.id,
                                   work_history={}) for i in range(2)},
            work_allocations={'people': {worker.id: {'activities': {'farm:0': .25, 'farm:1': .75}},
                                         idle.id: {'activities': {}}}})
        people = {a.id: a for a in r.agents}
        self.assertIsNotNone(index_work(r, people, r.work_allocations['people'], needs_practice=True))
        outputs = []
        for native in (False, True):
            region = copy.deepcopy(r)
            with patch('agriculture.begin_crops'), patch('agriculture.work_productivity', return_value=1.0), \
                    patch('agriculture.yield_factor', return_value=1.0), patch('engineering.record_operation'):
                if native:
                    agriculture.produce(region, 2, {}, {})
                else:
                    with patch('farm_work.kernels', return_value=None):
                        agriculture.produce(region, 2, {}, {})
            outputs.append((region.farms, region.agents[0].productive_practice))
        self.assertEqual(*outputs)
        self.assertGreater(outputs[1][0]['farm:1']['crop']['growth_sum'], outputs[1][0]['farm:0']['crop']['growth_sum'])
        worker.productive_practice = {'food': 10**10000}
        self.assertIsNone(index_work(r, people, r.work_allocations['people'], needs_practice=True))


if __name__ == '__main__':
    unittest.main()
