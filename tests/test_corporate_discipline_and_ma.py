"""Unit tests for MR=MC corporate output throttling and anti-involution horizontal M&A buyouts."""
import unittest
from types import SimpleNamespace

from goods import Goods
from micro.corporate_ma import run_horizontal_buyouts


class _StubAgent:
    def __init__(self, aid, output, cash=0.0, is_corp=False, employees=None,
                 wage=2.0, machinery=2.0, max_employees=6, owner=None, loss_turns=0):
        self.id = aid
        self.output = output
        self.cash = float(cash)
        self.alive = True
        self.is_corporation = is_corp
        self.business_closed = False
        self.employees = list(employees or [])
        self.wage = float(wage)
        self.machinery_level = float(machinery)
        self.broken_machinery = 0.0
        self.max_employees = int(max_employees)
        self.owner = owner
        self.employer = None
        self.labor_agreement = None
        self.consecutive_loss_turns = loss_turns
        self._inv = {}

    def inv_get(self, g, default=0):
        return self._inv.get(g, default)

    def inv_add(self, g, delta):
        self._inv[g] = self._inv.get(g, 0) + delta


class CorporateDisciplineAndMATests(unittest.TestCase):
    def _make_region(self, last_ds):
        owner_a = _StubAgent(1, Goods.furniture, cash=100.0)
        owner_b = _StubAgent(2, Goods.furniture, cash=50.0)
        w1 = _StubAgent(10, Goods.furniture, cash=5.0)
        w2 = _StubAgent(11, Goods.furniture, cash=5.0)
        w3 = _StubAgent(12, Goods.furniture, cash=5.0)
        w4 = _StubAgent(13, Goods.furniture, cash=5.0)
        w5 = _StubAgent(14, Goods.furniture, cash=5.0)
        w6 = _StubAgent(15, Goods.furniture, cash=5.0)

        acq = _StubAgent(100, Goods.furniture, cash=500.0, is_corp=True,
                         employees=[w1, w2, w3, w4], wage=2.0, machinery=3.0,
                         max_employees=5, owner=owner_a, loss_turns=0)
        tgt = _StubAgent(101, Goods.furniture, cash=20.0, is_corp=True,
                         employees=[w5, w6], wage=2.0, machinery=2.0,
                         max_employees=5, owner=owner_b, loss_turns=3)
        for w in (w1, w2, w3, w4):
            w.employer = acq
        for w in (w5, w6):
            w.employer = tgt
        tgt.inv_add(Goods.furniture, 10)
        acq.inv_add(Goods.furniture, 4)

        region = SimpleNamespace(
            name="test_city",
            agents=[owner_a, owner_b, w1, w2, w3, w4, w5, w6, acq, tgt],
            demand_ratio_log={Goods.furniture: [last_ds]},
            recipes={Goods.furniture: {"price": 20.0, "maxinv": 5, "production": 1}},
            bank=None,
            gov=SimpleNamespace(agent=_StubAgent(999, Goods.gov, cash=0.0)),
        )
        return region, acq, tgt, owner_a, owner_b

    def test_no_buyout_when_market_not_oversupplied(self):
        region, acq, tgt, _, _ = self._make_region(last_ds=1.10)
        events = run_horizontal_buyouts(region, t=10)
        self.assertEqual(events, [])
        self.assertFalse(tgt.business_closed)
        self.assertTrue(tgt.alive)

    def test_buyout_conserves_cash_and_mothballs_excess_capacity(self):
        region, acq, tgt, owner_a, owner_b = self._make_region(last_ds=0.60)
        total_cash_before = sum(a.cash for a in region.agents)
        total_inv_before = acq.inv_get(Goods.furniture) + tgt.inv_get(Goods.furniture)

        events = run_horizontal_buyouts(region, t=10)
        self.assertEqual(len(events), 1)
        ev = events[0]
        self.assertEqual(ev["acquirer_id"], acq.id)
        self.assertEqual(ev["target_id"], tgt.id)
        self.assertEqual(ev["workers_absorbed"], 1)   # acq had 4/5 max_employees
        self.assertEqual(ev["workers_released"], 1)   # 2nd target worker released
        self.assertAlmostEqual(ev["machinery_mothballed"], 1.0, places=6)

        # Target is closed, machinery partially absorbed (3.0 + 1.0 = 4.0)
        self.assertTrue(tgt.business_closed)
        self.assertFalse(tgt.alive)
        self.assertAlmostEqual(acq.machinery_level, 4.0, places=6)

        # Strict cash and inventory conservation
        total_cash_after = sum(a.cash for a in region.agents)
        total_inv_after = acq.inv_get(Goods.furniture) + tgt.inv_get(Goods.furniture)
        self.assertAlmostEqual(total_cash_before, total_cash_after, places=9)
        self.assertEqual(total_inv_before, total_inv_after)
        self.assertGreater(owner_b.cash, 50.0)


if __name__ == "__main__":
    unittest.main()
