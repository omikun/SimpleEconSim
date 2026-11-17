"""Reference checks for the C++ local discriminatory auction kernel."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NativeMarketClearingTests(unittest.TestCase):
    def test_price_priority_cash_caps_and_partial_fills(self):
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'auction-fixture'
            subprocess.run([
                'clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                '-I', str(ROOT / 'native/src'),
                str(ROOT / 'tests/native_market_clearing_fixture.cpp'),
                str(ROOT / 'native/src/market_clearing.cpp'), '-o', str(executable)],
                check=True)
            result = subprocess.run([str(executable)], check=True, capture_output=True, text=True)
        self.assertEqual(result.stdout.splitlines(), [
            '5 20', '2 9 3 4', '4 5 2 4'])


if __name__ == '__main__':
    unittest.main()
