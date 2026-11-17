"""Compare native seller quotes against the live Python quote formula."""
from pathlib import Path
import random
import subprocess
import tempfile
import unittest

from economy.market_math import ask_terms

ROOT = Path(__file__).resolve().parents[1]


class NativeMarketQuoteTests(unittest.TestCase):
    def test_seller_quote_matches_python(self):
        rng = random.Random(4243)
        samples = [(rng.uniform(.1, 50), rng.uniform(-5, 100), rng.uniform(0, 100),
                    rng.uniform(0, 30), .5, 1.5) for _ in range(500)]
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'quotes'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-fno-fast-math',
                            '-ffp-contract=off', '-I', str(ROOT / 'native/src'),
                            str(ROOT / 'tests/native_market_quotes_fixture.cpp'),
                            str(ROOT / 'native/src/market_quotes.cpp'), '-o', str(executable)], check=True)
            result = subprocess.run([str(executable)], input=''.join(
                ' '.join(map(repr, sample)) + '\n' for sample in samples),
                text=True, capture_output=True, check=True)
        rows = result.stdout.splitlines()
        self.assertEqual(len(rows), len(samples))
        for sample, row in zip(samples, rows):
            self.assertEqual(tuple(map(float, row.split())), ask_terms(*sample))


if __name__ == '__main__':
    unittest.main()
