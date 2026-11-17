"""Compare native consecutive-loss updates with Python's credit policy."""
import argparse
from pathlib import Path
from types import SimpleNamespace
import subprocess

from economy.credit_policy import record_turn_result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('--executable', type=Path, default=Path('/private/tmp/native-credit-clock'))
    args = parser.parse_args()
    subprocess.run(['clang++', '-std=c++17', '-O2', '-I', 'native/src',
                    'tests/native_market_results_fixture.cpp', 'tmp/native-game/libcoc-world.a',
                    '-lz', '-o', str(args.executable)], check=True)
    output = subprocess.run([str(args.executable), str(args.snapshot)], check=True, capture_output=True, text=True).stdout
    actual = [tuple(map(int, line.split())) for line in output.splitlines()]
    actor = SimpleNamespace(credit_unprofitable_borrow_turns=19)
    expected = []
    for turn, result in ((1, -.004), (2, 10), (3, -.02), (5, 0)):
        record_turn_result(actor, round(result, 2), turn)
        record_turn_result(actor, round(result, 2), turn)
        expected.append((turn, actor.credit_loss_turns))
    if actual != expected:
        raise AssertionError((actual, expected))
    print('Native loss clock matches Python for legacy, profit, loss, repeat and gap cases')


if __name__ == '__main__':
    main()
