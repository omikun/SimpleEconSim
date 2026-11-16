"""Native record construction keeps all values, insertion order and failures."""
import itertools
import gc
import random
import unittest
import weakref
from decimal import Decimal
from unittest.mock import patch

from native_acceleration import kernels
from trace_rows import build_row, python_row, _keys, _builder


class TraceRowTests(unittest.TestCase):
    def arguments(self, **overrides):
        values = dict(schema=1, run_id='run:雪', branch_id='main', sequence=1,
            clock={'turn': 3, 'epoch': 1, 'phase': 'trade'}, phase=None, kind='test',
            record_class='transfer', subject={'type': 'agent', 'id': 17},
            metric_id='money', before=3, after=4.5, unit='units', inputs={'x': [1]},
            formula_id='test.v1', constraints={'floor': 0}, cause_event_ids=[], extra={})
        values.update(overrides)
        return tuple(values.values())

    def assert_same(self, arguments):
        expected, actual = python_row(*arguments), build_row(*arguments)
        self.assertEqual(actual, expected)
        self.assertEqual(list(actual), list(expected))
        self.assertEqual(actual.__sizeof__(), expected.__sizeof__())
        for key in expected:
            self.assertIs(type(actual[key]), type(expected[key]))
            if key not in ('event_id', 'delta'):
                self.assertIs(actual[key], expected[key])

    @unittest.skipUnless(kernels(), 'Optional C++ kernels are not built')
    def test_native_random_records_and_override_order_match_reference(self):
        rng = random.Random(1053)
        for _ in range(1000):
            values = [None, 0, -0.0, True, 1e16, Decimal('1.2'), 'absent']
            args = self.arguments(before=rng.choice(values), after=rng.choice(values),
                branch_id=rng.choice(['main', 'fork:雪']), sequence=rng.choice([1, 10**30]),
                phase=rng.choice([None, '', 'labor']),
                record_class=rng.choice(['calculation', 'transfer', 'outcome', 'decision', 'audit']),
                extra=rng.choice([{}, {'confidence': 'override', 'kind': 'revised', 'custom': 7}]))
            self.assertIsNot(kernels().build_trace_row(_keys(), *args), NotImplemented)
            self.assert_same(args)
        for clock in ({}, {'phase': None}, {'turn': None, 'epoch': -1}):
            for before, after in itertools.product((None, 0, False), repeat=2):
                self.assert_same(self.arguments(clock=clock, before=before, after=after))

    def test_optional_fields_and_unavailable_backend(self):
        args = self.arguments(subject=None, metric_id=None, before=None, after=None,
            unit=None, inputs=None, formula_id=None, constraints=None, cause_event_ids=None)
        with patch('trace_rows.kernels', return_value=None):
            self.assertIs(_builder(), python_row)
            self.assert_same(args)
        names = ('schema', 'run_id', 'branch_id', 'sequence', 'clock', 'phase', 'kind',
                 'record_class', 'subject', 'metric_id', 'before', 'after', 'unit',
                 'inputs', 'formula_id', 'constraints', 'cause_event_ids', 'extra')
        fields = dict(zip(names, self.arguments()))
        self.assertEqual(build_row(**fields), python_row(**fields))

    def test_numeric_subclasses_retain_subtraction_and_errors(self):
        class Number(int):
            def __sub__(self, other):
                return ('subtracted', int(self), other)
        self.assert_same(self.arguments(after=Number(7)))
        class Broken(int):
            def __sub__(self, other):
                raise ValueError('bad arithmetic')
        for builder in (build_row, python_row):
            with self.assertRaisesRegex(ValueError, 'bad arithmetic'):
                builder(*self.arguments(after=Broken(7)))

    def test_custom_clock_and_phase_keep_reference_getter_order(self):
        class Clock(dict):
            def get(self, key, default=None):
                return 'custom' if key == 'phase' else super().get(key, default)
        self.assert_same(self.arguments(clock=Clock()))
        for builder in (build_row, python_row):
            clock = {'turn': 1}
            class Phase:
                def __bool__(self):
                    clock['turn'] = 99
                    return False
            row = builder(*self.arguments(clock=clock, phase=Phase()))
            self.assertEqual(row['turn'], 1)

    @unittest.skipUnless(kernels(), 'Optional C++ kernels are not built')
    def test_bound_reference_cycle_is_visible_to_gc(self):
        def fallback(*args):
            return args
        reference = weakref.ref(fallback)
        fallback.builder = kernels().make_trace_row_builder(_keys(), fallback)
        del fallback
        gc.collect()
        self.assertIsNone(reference())


if __name__ == '__main__':
    unittest.main()
