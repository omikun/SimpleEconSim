"""Captured evidence, budgets, compatibility objects and failures stay exact."""
import gc
import math
import random
import unittest
import weakref
from unittest.mock import patch

from native_acceleration import kernels
from trace_packing import SharedEvidence, SharedInputs, freeze, python_freeze, _freezer


@unittest.skipUnless(kernels(), 'Optional C++ kernels are not built')
class NativeJSONFreezeTests(unittest.TestCase):
    def assert_same(self, value):
        budgets = [[123], [123]]
        expected = python_freeze(value, budgets[0])
        actual = freeze(value, budgets[1])
        self.assertEqual(actual, expected)
        self.assertEqual(budgets[0], budgets[1])
        return actual

    def test_nested_random_evidence_and_unicode_budgets(self):
        rng = random.Random(2411)
        def tree(depth=0):
            if depth >= 4 or rng.random() < .5:
                return rng.choice([None, False, True, -0.0, 2.75, 10**60, 'ascii', '雪', '😀'])
            if rng.random() < .5:
                return [tree(depth + 1) for _ in range(rng.randrange(7))]
            return {str(i) + rng.choice(['', '雪', '😀']): tree(depth + 1)
                    for i in range(rng.randrange(7))}
        for _ in range(500): self.assert_same(tree())
        value = {'list': [1, {'v': (2, '雪')}], 'negative': -0.0}
        actual = self.assert_same(value)
        value['list'][1]['v'] = 99
        self.assertEqual(actual['list'][1]['v'], [2, '雪'])
        self.assertEqual(math.copysign(1, actual['negative']), -1)

    def test_compatibility_subclasses_keys_and_shared_evidence(self):
        class Integer(int): pass
        class Float(float): pass
        class Text(str): pass
        class Mapping(dict): pass
        class Sequence(list): pass
        for value in (Integer(3), Float(3.5), Text('雪'), Mapping(a=1), Sequence([1, 2]),
                      {3: 'integer key'}, {Text('custom'): 'value'},
                      SharedInputs(SharedEvidence({'shared': [1]}), {'specific': 2})):
            self.assert_same(value)

    def test_errors_and_partial_budgets_match_reference(self):
        class Unsupported: pass
        for value in ({'a': [1, Unsupported()]}, [float('nan')], {'v': float('inf')},
                      {'x': 1, 3: Unsupported()}):
            results = []
            for function in (python_freeze, freeze):
                budget = [13]
                try: function(value, budget)
                except (TypeError, ValueError) as error:
                    results.append((type(error), str(error), budget))
            self.assertEqual(len(results), 2)
            self.assertEqual(*results)

    def test_aliasing_budget_deep_trees_and_cycles_use_reference(self):
        outcomes = []
        for function in (python_freeze, freeze):
            budget = [0]
            outcomes.append((function({'alias': budget}, budget), budget))
        self.assertEqual(*outcomes)
        deep = [1]
        for _ in range(100): deep = [deep]
        self.assert_same(deep)
        cycle = []
        cycle.append(cycle)
        for function in (python_freeze, freeze):
            with self.assertRaises(RecursionError): function(cycle, [0])

    def test_unsupported_budget_keyword_calls_and_missing_backend(self):
        self.assertEqual(freeze(value={'x': 1}, budget=[0]), {'x': 1})
        for initial in (False, 10**100, -123):
            a, b = [initial], [initial]
            self.assertEqual(python_freeze([1], a), freeze([1], b))
            self.assertEqual(a, b)
        with patch('trace_packing.kernels', return_value=None):
            self.assertIs(_freezer(), python_freeze)
        for function in (python_freeze, freeze):
            with self.assertRaises(TypeError): function(1)
            with self.assertRaises(TypeError): function(1, (0,))

    def test_bound_reference_cycles_are_visible_to_gc(self):
        def reference(*args): return None
        marker = weakref.ref(reference)
        reader = kernels().make_json_freezer(reference)
        reference.reader = reader
        del reader, reference
        gc.collect()
        self.assertIsNone(marker())

    def test_gc_callbacks_cannot_invalidate_borrowed_container_items(self):
        thresholds = gc.get_threshold()
        for trigger in range(1, 8):
            value = {'nested': [[i, {'text': str(i)}] for i in range(20)], 'tail': [1, 2]}
            budget = [0]
            count = 0
            def mutate(phase, info):
                nonlocal count
                if phase == 'start':
                    count += 1
                    if count == trigger:
                        value.get('nested', []).clear()
                        value.clear()
            gc.collect()
            gc.callbacks.append(mutate)
            try:
                gc.set_threshold(1, *thresholds[1:])
                try:
                    freeze(value, budget)
                except RuntimeError as error:
                    self.assertEqual(str(error), 'dictionary changed size during iteration')
            finally:
                gc.set_threshold(*thresholds)
                gc.callbacks.remove(mutate)
            self.assertGreater(count, 0)
