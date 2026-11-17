"""Validate exact native means against Python's rational reference."""
from pathlib import Path
import random
import statistics
import struct
import subprocess
import sys
import tempfile
import unittest


class NativeMeanTests(unittest.TestCase):
    def test_cancellation_extremes_subnormal_and_rounding(self):
        root = Path(__file__).resolve().parents[1]
        rng = random.Random(77)
        fixtures = [[], [1e16, 1, -1e16], [sys.float_info.max] * 5,
                    [5e-324, 0], [5e-324, 5e-324, 0],
                    [-1e16, -1, 1e16], [1, 1 + 2**-52], [-0.0, 0.0]]
        for _ in range(500):
            values = [rng.uniform(-1, 1) * 2.0**rng.randint(-1022, 1023)
                      for _ in range(rng.randint(1, 50))]
            if rng.random() < .5:
                values += [-v for v in values[:len(values)//2]]
            rng.shuffle(values)
            fixtures.append(values)
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            source, executable = directory/'mean.cpp', directory/'mean'
            source.write_text('''#include "exact_mean.hpp"
#include <iostream>
#include <iomanip>
#include <cstdlib>
int main() {
    unsigned n;
    std::cout << std::setprecision(17);
    while (std::cin >> n) {
        ExactMean mean;
        for (unsigned i = 0; i < n; ++i) { std::string value; std::cin >> value; mean.add(std::strtod(value.c_str(), nullptr)); }
        std::cout << mean.value() << '\\n';
    }
}
''')
            subprocess.run(['clang++', '-std=c++17', '-O3', '-Wall', '-Wextra', '-Werror',
                            '-I', str(root/'native/src'), str(source), '-o', str(executable)], check=True)
            text = '\n'.join(str(len(row)) + ' ' + ' '.join(map(repr, row)) for row in fixtures) + '\n'
            result = subprocess.run([str(executable)], input=text, capture_output=True, text=True, check=True)
            actual = list(map(float, result.stdout.splitlines()))
            expected = [statistics.mean(row) if row else 0 for row in fixtures]
            self.assertEqual(len(actual), len(expected))
            for index, (a, b) in enumerate(zip(actual, expected)):
                self.assertEqual(struct.pack('>d', a), struct.pack('>d', b), f'Fixture {index}: {fixtures[index]}')


if __name__ == '__main__':
    unittest.main()
