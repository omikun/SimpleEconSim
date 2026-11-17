"""Compare native price discovery with Python's real market writer."""
from pathlib import Path
from types import SimpleNamespace
import random
import subprocess
import tempfile
import unittest

from goods import Goods
from region_market import price_decay, update_price_ref
from world_config import resolve_gameplay_flags

ROOT = Path(__file__).resolve().parents[1]


class NativeMarketPriceTests(unittest.TestCase):
    def test_same_turn_paid_observations_merge(self):
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'paid'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-I', str(ROOT / 'native/src'),
                            '-I', str(ROOT / 'core/native_kernels'),
                            str(ROOT / 'tests/native_market_paid_price_fixture.cpp'),
                            str(ROOT / 'native/src/market_price.cpp'), '-o', str(executable)], check=True)
            subprocess.run([str(executable)], check=True)

    def test_reference_and_decay_match_python(self):
        rng = random.Random(4243)
        samples = []
        for _ in range(300):
            reference, ratio = rng.uniform(.1, 45), rng.uniform(0, 5)
            maximum, inventory = rng.uniform(1, 50), rng.uniform(0, 100)
            units, price, production = rng.choice([0, 1, 2]), rng.uniform(.1, 12), rng.uniform(1, 10)
            turn, window, half, abundance = 20, 12, 3.0, rng.choice([False, True])
            observations = [(turn - age, rng.randint(1, 10), rng.uniform(.1, 100))
                            for age in (0, 2, 11, 12, 21)]
            samples.append((reference, ratio, maximum, inventory, units, price, production,
                            half, turn, window, abundance, observations))
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / 'price'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-ffp-contract=off',
                            '-I', str(ROOT / 'native/src'), '-I', str(ROOT / 'core/native_kernels'),
                            str(ROOT / 'tests/native_market_price_fixture.cpp'),
                            str(ROOT / 'native/src/market_price.cpp'), '-o', str(executable)], check=True)
            lines = []
            for ref, ratio, maximum, inventory, units, price, prod, half, turn, window, abundance, obs in samples:
                fields = [ref, ratio, maximum, inventory, units, price, prod, half, turn, window, int(abundance), len(obs)]
                lines.append(' '.join(map(repr, fields + [x for item in obs for x in item])))
            output = subprocess.run([str(executable)], input='\n'.join(lines) + '\n', text=True,
                                    capture_output=True, check=True).stdout.splitlines()
        self.assertEqual(len(output), len(samples))
        for sample, line in zip(samples, output):
            ref, ratio, maximum, inventory, units, price, prod, half, turn, window, abundance, obs = sample
            producer = SimpleNamespace(output=Goods.food, is_trader=False, inv_get=lambda *_: inventory)
            region = SimpleNamespace(name='fixture', agents=[producer], _price_ref={Goods.food: ref},
                recipes={Goods.food: {'price': ref, 'maxinv': maximum, 'numInput': units,
                                      'input': Goods.wood, 'production': prod},
                         Goods.wood: {'price': price}},
                _last_turn=turn, price_observation_half_life=half, price_observation_window=window,
                _paid_price_observations={Goods.food: [dict(turn=t, quantity=q, paid=p) for t, q, p in obs]},
                _gameplay_flags=resolve_gameplay_flags(profile='full' if abundance else 'core'),
                abundance_enabled=abundance, wilderness=False)
            update_price_ref(region, Goods.food, ratio)
            expected_ref = region.recipes[Goods.food]['price']
            region.recipes[Goods.food]['price'] = ref
            price_decay(region, Goods.food)
            expected_decay = region.recipes[Goods.food]['price']
            actual_ref, actual_decay = map(float, line.split())
            self.assertAlmostEqual(actual_ref, expected_ref, places=11)
            self.assertAlmostEqual(actual_decay, expected_decay, places=11)


if __name__ == '__main__':
    unittest.main()
