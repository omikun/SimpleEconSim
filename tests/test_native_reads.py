"""Optional read kernels preserve the Python contracts, including failure paths."""
import importlib.util
import pickle
import random
import sys
import unittest
from unittest.mock import patch
from types import SimpleNamespace

from food_inventory import FoodInventory, EDIBLE, milli
from read_observations import observed, financial_observed, physical_scope, read_scope


class Actor:
    pass


class NativeLoaderTests(unittest.TestCase):
    def test_missing_or_stale_cpp_binary_uses_python(self):
        from native_acceleration import kernels, kernel_source_signature
        try:
            for module in (None, SimpleNamespace(SOURCE_SHA256='outdated')):
                kernels.cache_clear()
                with patch.dict(sys.modules, {'_native_kernels': module}):
                    self.assertIsNone(kernels())
            kernels.cache_clear()
            current = SimpleNamespace(SOURCE_SHA256=kernel_source_signature())
            with patch.dict(sys.modules, {'_native_kernels': current}):
                self.assertIs(kernels(), current)
        finally:
            kernels.cache_clear()

    def test_missing_or_stale_binary_uses_python(self):
        from native_acceleration import backend, source_signature
        try:
            for module in (None, SimpleNamespace(SOURCE_SHA256='outdated')):
                backend.cache_clear()
                with patch.dict(sys.modules, {'_native_reads': module}):
                    self.assertIsNone(backend())
            backend.cache_clear()
            current = SimpleNamespace(SOURCE_SHA256=source_signature())
            with patch.dict(sys.modules, {'_native_reads': current}):
                self.assertIs(backend(), current)
        finally:
            backend.cache_clear()


@unittest.skipUnless(importlib.util.find_spec('_native_reads'), 'Optional native helper is not built')
class NativeReadTests(unittest.TestCase):
    def test_cache_counters_distinguish_hits_from_evaluations(self):
        cached = observed(lambda x: x)
        with read_scope():
            self.assertEqual(cached(7), 7)
            self.assertEqual(cached(7), 7)
        self.assertEqual(cached(7), 7)
        self.assertEqual(cached.cache_stats(), dict(calls=3, hits=1, evaluations=2))

    def test_trace_dispatch_matches_positional_keyword_and_missing_recorders(self):
        import _native_reads
        class Recorder:
            def emit(self, clock, **fields):
                return clock, fields
        region = SimpleNamespace(_collective_trace_clock={'next': 1}, _run_trace=Recorder())
        def fallback(region, **fields):
            clock = getattr(region, '_collective_trace_clock', None)
            recorder = getattr(region, '_run_trace', None)
            return recorder.emit(clock, **fields) if clock is not None and recorder is not None else None
        fields = {'kind': 'test', 'inputs': {'amount': 1.25}}
        self.assertEqual(_native_reads.dispatch(fallback, region, **fields), fallback(region, **fields))
        self.assertEqual(_native_reads.dispatch(fallback, region=region, **fields), fallback(region, **fields))
        self.assertIsNone(_native_reads.dispatch(fallback, SimpleNamespace(), **fields))
        with self.assertRaises(TypeError):
            _native_reads.dispatch()
        with self.assertRaises(TypeError):
            _native_reads.dispatch(fallback, region, region, **fields)

    def test_layout_cache_respects_class_mutation_and_custom_attribute_readers(self):
        from agent import Agent
        from goods import Goods
        class Flexible(Agent):
            pass
        actor = Flexible(0)
        actor.inv_set(Goods.food, 1.25)
        self.assertEqual(actor.inv_get(Goods.food), 1.25)
        alternate = FoodInventory([2.5] * 22)
        Flexible.inventory = property(lambda self: alternate)
        self.assertEqual(actor.inv_get(Goods.food), 2.5)
        del Flexible.inventory
        self.assertEqual(actor.inv_get(Goods.food), 1.25)
        class Dynamic(Agent):
            def __getattribute__(self, name):
                if name == 'inventory':
                    return alternate
                return super().__getattribute__(name)
        other = Dynamic(0)
        self.assertEqual(other.inv_get(Goods.food), 2.5)
        self.assertEqual(other.inv_get(Goods.wood), 2.5)

    def test_agent_slots_quotes_extension_attributes_and_inventory_defaults_match(self):
        from agent import Agent
        from goods import Goods
        import _native_reads
        actors = [Agent(0), Agent(0)]
        for name, value in (('cash', 7.5), ('bid_test', 4), ('ask_test', 3),
                            ('extension_name', 'value'), ('inventory', [0] * 22)):
            actors[0].__python_setattr__(name, value)
            setattr(actors[1], name, value)
            self.assertEqual(getattr(actors[0], name), getattr(actors[1], name))
        for actor in actors:
            actor.inv_set(Goods.food, 1.25)
            actor.custom_inventory = {'custom': 3}
        for good in (Goods.food, Goods.wood, 'food', 'custom', None):
            for default in (0, None, 9):
                self.assertEqual(actors[0].__python_inv_get__(good, default), actors[1].inv_get(good, default))
                self.assertEqual(actors[0].__python_inv_get__(good=good, default=default),
                                 actors[1].inv_get(good=good, default=default))
        for name in ('bid_absent', 'ask_absent'):
            self.assertEqual(actors[0].__python_getattr__(name), getattr(actors[1], name))
        with self.assertRaises(AttributeError) as expected:
            actors[0].__python_getattr__('absent')
        with self.assertRaises(AttributeError) as actual:
            getattr(actors[1], 'absent')
        self.assertEqual(str(expected.exception), str(actual.exception))
        # Reinstallation must retain the original fallbacks, rather than recurse.
        _native_reads.install_agent(Agent, Goods)
        self.assertEqual(actors[1].inv_get('food'), 1.25)

    def test_inventory_units_slices_negative_indexes_and_pickle_match(self):
        rng = random.Random(42)
        for _ in range(100):
            values = [rng.random() * 100 for _ in range(22)]
            wallet = FoodInventory(values)
            expected = [milli(value) / 1000 if index in EDIBLE else value
                        for index, value in enumerate(values)]
            self.assertEqual(list(wallet), expected)
            self.assertEqual([wallet[i] for i in range(-22, 0)], expected)
            self.assertEqual(wallet[::-1], expected[::-1])
            self.assertEqual(wallet[1:20:3], expected[1:20:3])
            self.assertEqual(list(pickle.loads(pickle.dumps(wallet))), expected)
            with self.assertRaises(IndexError): wallet[-23]
            with self.assertRaises(TypeError): wallet[1.5]

    def test_native_and_python_observations_share_lifetimes_and_uncached_errors(self):
        outcomes = []
        for native in (False, True):
            calls = []
            actor = Actor()
            actor.cash = 5
            def query(person, *, detail=None):
                calls.append(person.cash)
                if detail == 'fail':
                    raise TypeError('query failed')
                return person.cash
            if native:
                cached = financial_observed(query)
            else:
                with patch('read_observations.backend', return_value=None):
                    cached = financial_observed(query)
            values = []
            with physical_scope():
                values.append(cached(actor))
                actor.cash = 6
                values.append(cached(actor))
                with read_scope():
                    values.extend([cached(actor), cached(actor)])
                    values.extend([cached(actor, detail=[]), cached(actor, detail=[])])
                    with self.assertRaisesRegex(TypeError, 'query failed'):
                        cached(actor, detail='fail')
            actor.cash = 7
            values.append(cached(actor))
            outcomes.append((values, calls))
        self.assertEqual(*outcomes)


if __name__ == '__main__':
    unittest.main()
