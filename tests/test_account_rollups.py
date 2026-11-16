"""Bulk C++ accounts preserve Python's ordered arithmetic and policy schema."""
import math
import random
import struct
import unittest
from types import SimpleNamespace
from decimal import Decimal

from economy.account_rollups import batch_totals, python_totals, rules
from economy.actor_accounts import _index_events
from native_acceleration import kernels


@unittest.skipUnless(kernels(), 'Optional C++ kernels are not built')
class AccountRollupTests(unittest.TestCase):
    def assert_identical(self, actual, expected):
        self.assertEqual(len(actual), len(expected))
        for a, b in zip(actual, expected):
            self.assertIs(type(a), type(b))
            if isinstance(a, float):
                self.assertEqual(struct.pack('>d', a), struct.pack('>d', b))
            else:
                self.assertEqual(a, b)

    def test_random_cross_actor_streams_match_every_field_bit_for_bit(self):
        rng = random.Random(83471)
        actors = [SimpleNamespace(id=i) for i in range(9)]
        kinds = list(dict.fromkeys(kind for _, _, names, _ in rules() for kind in names))
        events = []
        values = [0, 1, -3, 0.0, -0.0, 0.1, 1e16, -1e16, 1e-20]
        for _ in range(2500):
            detail = {'interest_paid': rng.choice(values)}
            if rng.random() < .3:
                detail[rng.choice(['seller_receipt', 'cash_receipt'])] = rng.choice(values)
            events.append(dict(kind=rng.choice(kinds), payer_id=rng.choice([None, *range(10)]),
                recipient_id=rng.choice([None, *range(10)]), amount=rng.choice(values),
                debt_credit=rng.choice(values), quantity=rng.choice(values), detail=detail))
        cash = events[::3] + events[1::7]
        local_index, cash_index = _index_events(events), _index_events(cash)
        actual = batch_totals(actors, events, cash)
        self.assertIsNotNone(actual)
        for actor, row in zip(actors, actual):
            self.assert_identical(row, python_totals(actor.id, local_index.get(actor.id, ()), cash_index.get(actor.id, ())))

    def test_compensation_empty_results_and_integer_float_transitions(self):
        actor = SimpleNamespace(id=1)
        for amounts in ([], [1, 2, 3], [1, .1, 2, -.1], [1e16, 1.0, -1e16],
                        [-0.0], [0.0, -0.0], [1e308, 1e308, -1e308]):
            events = [dict(kind='wage', payer_id=None, recipient_id=1, amount=v, detail={}) for v in amounts]
            # Crop/quantity columns are not read for wage events.
            row = batch_totals([actor], events, events)[0]
            self.assert_identical(row, python_totals(1, events, events))

    def test_snapshots_refresh_and_unusual_inputs_keep_reference(self):
        actor = SimpleNamespace(id=1)
        event = dict(kind='wage', payer_id=None, recipient_id=1, amount=.1, detail={})
        before = batch_totals([actor], [event], [event])
        event['amount'] = 2.5
        after = batch_totals([actor], [event], [event])
        self.assertNotEqual(before, after)
        for value in (Decimal('1.2'), 10**40, float('inf'), float('nan')):
            event['amount'] = value
            self.assertIsNone(batch_totals([actor], [event], [event]))
        self.assertIsNone(batch_totals([SimpleNamespace(id=10**40)], [], []))
        self.assertIsNone(batch_totals([actor, actor], [], []))

    def test_rule_validation(self):
        with self.assertRaises(ValueError):
            kernels().compile_account_rules(((7, 0, ('wage',), 0),))
        with self.assertRaises(ValueError):
            kernels().compile_account_rules(((0, 0, tuple(str(i) for i in range(65)), 0),))


if __name__ == '__main__':
    unittest.main()
