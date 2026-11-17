"""Check native borrowing limits against Python credit policy."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import random
import subprocess
import tempfile
import unittest

from economy.credit_policy import credit_limit

ROOT = Path(__file__).resolve().parents[1]


class NativeMarketCreditTests(unittest.TestCase):
    def test_credit_limit_matches_policy(self):
        rng = random.Random(4243)
        samples = []
        for _ in range(400):
            samples.append((rng.uniform(0, 500), rng.uniform(-10, 10), rng.uniform(-10, 10),
                            rng.choice([0, .001, .05]), rng.randint(0, 25), 20,
                            rng.randrange(2), rng.randrange(2), rng.randrange(2),
                            rng.randrange(2), 1, rng.randrange(2)))
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'credit'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-I', str(ROOT / 'native/src'),
                            str(ROOT / 'tests/native_market_credit_fixture.cpp'),
                            str(ROOT / 'native/src/market_credit.cpp'), '-o', str(executable)], check=True)
            rows = subprocess.run([str(executable)], check=True, capture_output=True, text=True,
                input=''.join(' '.join(map(repr, v)) + '\n' for v in samples)).stdout.splitlines()
        self.assertEqual(len(rows), len(samples))
        for v, row in zip(samples, rows):
            capacity, recent, outlook, rate, loss, _, alive, closed, government, has_recent, _, has_expected = v
            actor = SimpleNamespace(id=1, alive=bool(alive), business_closed=bool(closed),
                                    is_government=bool(government), credit_loss_turns=loss)
            bank = SimpleNamespace(capital=capacity, total_deposits=0, total_liabilities=0,
                                   reserve_fraction=0, interest_rate=rate, is_frozen=False)
            with patch('economy.credit_policy.actor_result', return_value=(recent if has_recent else None, 1 if has_recent else 0)), \
                 patch('economy.credit_policy.expected_result', return_value=outlook if has_expected else None):
                expected = credit_limit(SimpleNamespace(), bank, actor, 30)
            available, amount = map(float, row.split())
            self.assertEqual(available, 1)
            self.assertAlmostEqual(amount, expected, places=10, msg=str(v))


if __name__ == '__main__':
    unittest.main()
