"""Compare local nonfood orders against the Python market's live formulas."""
from pathlib import Path
from types import SimpleNamespace
import random
import subprocess
import tempfile
import unittest

from goods import Goods
from region_market import calculate_bid, calculate_ask
from world_config import resolve_gameplay_flags

ROOT = Path(__file__).resolve().parents[1]


class Actor(SimpleNamespace):
    def inv_get(self, good, default=0):
        return self.stock if good == self.test_good else 0

    def cost_get(self, good, default=0):
        return self.input_cost


class NativeGoodsOrderTests(unittest.TestCase):
    def test_nonfood_orders_match_python(self):
        rng = random.Random(4243)
        cases = []
        for ident in range(700):
            good = rng.choice([Goods.wood, Goods.furniture, Goods.cloth])
            output = rng.choice([good, Goods.food, Goods.gov])
            input_good = rng.choice([good, Goods.food])
            setup_good = rng.choice([good, Goods.food])
            corporate = rng.choice([False, True])
            government = rng.choice([False, True])
            employee = rng.choice([False, True])
            lord, closed = rng.choice([False, True]), rng.choice([False, True])
            p, food_price = rng.uniform(.1, 30), rng.uniform(.1, 5)
            stock, remaining, multiplier, desired = rng.randint(0, 20), rng.uniform(-3, 100), rng.uniform(.5, 4), rng.randint(1, 20)
            units, prod, cost, setup, wage, employees = rng.randint(0, 4), rng.randint(0, 8), rng.uniform(0, 20), rng.randint(1, 5), rng.uniform(0, 5), rng.randint(0, 3)
            recipe = {'input': input_good, 'numInput': units, 'production': prod, 'setup_good': setup_good,
                      'setup_units': setup, 'maxinv': 10}
            region = SimpleNamespace(recipes={output: recipe}, food_price=food_price,
                _gameplay_flags=resolve_gameplay_flags(profile='core'), abundance_enabled=False)
            actor = Actor(id=ident, output=output, employer=object() if employee else None, is_corporation=corporate,
                is_government=government, is_trader=False, is_lord=lord, business_closed=closed, employees=[None]*employees,
                remainingCash=remaining, wage=wage, stock=stock, test_good=good, input_cost=cost)
            expected = (calculate_bid(region, actor, good, p, desired, recipe, employee, multiplier),
                        calculate_ask(region, actor, good, p, employee))
            kind = 0 if good == Goods.wood else 1 if good == Goods.furniture else 2
            values = (kind, p, food_price, stock, remaining, multiplier, desired, units, prod, cost, setup,
                      wage, employees, int(corporate), int(government), int(employee), int(lord),
                      int(output == good), int(output == Goods.gov), int(input_good == good),
                      int(setup_good == good), int(closed))
            cases.append((values, expected))
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'orders'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-ffp-contract=off', '-I', str(ROOT / 'native/src'),
                str(ROOT / 'tests/native_goods_orders_fixture.cpp'), str(ROOT / 'native/src/market_goods_orders.cpp'),
                '-o', str(executable)], check=True)
            output = subprocess.run([str(executable)], check=True, text=True, capture_output=True,
                input=''.join(' '.join(map(repr, values)) + '\n' for values, _ in cases)).stdout.splitlines()
        self.assertEqual(len(output), len(cases))
        for (values, expected), row in zip(cases, output):
            self.assertEqual(tuple(map(float, row.split())), expected, values)


if __name__ == '__main__':
    unittest.main()
