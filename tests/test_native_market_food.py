"""Compare production food order quantities to Python arithmetic."""
from pathlib import Path
import math
import random
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NativeMarketFoodTests(unittest.TestCase):
    def test_production_food_bid(self):
        rng = random.Random(4243)
        samples = [(rng.uniform(0, 12), rng.uniform(0, 25), rng.uniform(0, 40),
                    rng.uniform(0, 30), rng.uniform(.01, 20), rng.uniform(0, 200))
                   for _ in range(500)]
        samples += [(0, 0, 0, 100, .1 / 1.75, 1), (0, 0, 0, 100, 1 / 1.75, 1)]
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'food'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-ffp-contract=off',
                            '-I', str(ROOT / 'native/src'), str(ROOT / 'tests/native_market_food_fixture.cpp'),
                            str(ROOT / 'native/src/market_food.cpp'), '-o', str(executable)], check=True)
            result = subprocess.run([str(executable)], check=True, text=True, capture_output=True,
                input=''.join(' '.join(map(repr, sample)) + '\n' for sample in samples))
        rows = result.stdout.splitlines()
        self.assertEqual(len(rows), len(samples))
        for (gap, target, stock, inputs, price, cash), row in zip(samples, rows):
            missing = max(0, inputs - max(0, stock - target))
            spendable = max(0, cash - gap * price * 1.75)
            expected = min(math.ceil(missing), int(spendable // max(.001, price * 1.75)))
            self.assertEqual(float(row), expected)


if __name__ == '__main__':
    unittest.main()
