"""Check conservation, weighted cost basis and rejection of unfunded sales."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NativeMarketSettlementTests(unittest.TestCase):
    def test_settlement_conserves_cash_and_goods(self):
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'settlement'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                            '-I', str(ROOT / 'native/src'),
                            str(ROOT / 'tests/native_market_settlement_fixture.cpp'),
                            str(ROOT / 'native/src/market_settlement.cpp'),
                            str(ROOT / 'native/src/market_clearing.cpp'), '-o', str(executable)], check=True)
            subprocess.run([str(executable)], check=True)

    def test_funding_withdrawal_credit_and_freeze(self):
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'funding'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                            '-I', str(ROOT / 'native/src'),
                            str(ROOT / 'tests/native_market_funding_fixture.cpp'),
                            str(ROOT / 'native/src/market_funding.cpp'), '-o', str(executable)], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == '__main__':
    unittest.main()
