import os
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
for d in ("core", "agents", "economy", "macro", "micro", "meso"):
    p = os.path.join(ROOT, d)
    if p not in sys.path:
        sys.path.insert(0, p)

from economy.simulation_sanity_checks import (
    evaluate_sanity_checks,
    longest_zero_run,
    summarize_initial_demographics,
)
from micro.region.core import Region


class TestSimulationSanityChecks(unittest.TestCase):
    def test_initial_region_has_age_distribution_and_zero_orphan_children(self):
        region = Region("TestShire", t=0, number_of_agents=100)
        summary = summarize_initial_demographics(region.agents, turn=0)
        self.assertGreater(summary["child_count"], 0)
        self.assertEqual(summary["orphan_children"], 0)
        self.assertLessEqual(summary["min_age"], 5)
        self.assertGreaterEqual(summary["max_age"], 50)
        self.assertGreaterEqual(summary["std_age"], 10.0)
        # Every child must be in its parent's descendants list and younger than parent by >= 18y
        for a in region.agents:
            if getattr(a, "is_native_child", False):
                self.assertIsNotNone(a.parent)
                self.assertTrue(a.parent.alive)
                self.assertIn(a, a.parent.descendants)
                self.assertGreaterEqual(a.parent.age(0) - a.age(0), 18)

    def test_longest_zero_run_detects_exact_window(self):
        zlen, start, end = longest_zero_run([1, 2, 0, 0, 0, 4, 0, 0])
        self.assertEqual((zlen, start, end), (3, 3, 5))

    def test_sanity_checks_flag_zero_birth_death_and_low_spatial_r(self):
        health = {
            "meta": {
                "bank_capital_end": 5000.0,
                "initial_demographics": {
                    "count": 100, "min_age": 1, "max_age": 60, "std_age": 16.0,
                    "child_count": 20, "orphan_children": 0, "parent_count": 18,
                },
            },
            "arbitrage": {
                "food": {"spatial_r": 0.12, "cv_pct": 40.0, "import_share_pct": 12.0, "unclosed_pairs": 2},
                "wood": {"spatial_r": -0.04, "cv_pct": 95.0, "import_share_pct": 2.0, "unclosed_pairs": 18},
            },
            "series": {
                "total_cash": [100000.0] * 20,
                "loans_issued": [5] * 20,
                "pop_trader": [20] * 20,
                "food_price": [1.0] * 20,
                "wood_price": [2.0] * 20,
                "furn_price": [15.0] * 20,
                "food_prod": [100.0] * 20,
                "wood_prod": [50.0] * 20,
                "furn_prod": [10.0] * 20,
                "births": [2] * 5 + [0] * 11 + [2] * 4,
                "deaths_total": [1] * 20,
            },
        }
        checks = {c["id"]: c for c in evaluate_sanity_checks(health)}
        self.assertEqual(checks["total_cash_conservation"]["status"], "pass")
        self.assertEqual(checks["spatial_r_food"]["status"], "pass")
        self.assertEqual(checks["spatial_r_wood"]["status"], "warn")
        self.assertIn("low cross-region import share", checks["spatial_r_wood"]["explanation"])
        self.assertEqual(checks["zero_birth_window"]["status"], "fail")
        self.assertIn("T6–T16", checks["zero_birth_window"]["metric"])
        self.assertEqual(checks["zero_death_window"]["status"], "pass")
        self.assertEqual(checks["initial_age_and_families"]["status"], "pass")

    def test_global_scarcity_check_flags_structural_wood_deficit(self):
        health = {
            "meta": {
                "global_scarcity": {
                    "food": {"total_supply": 50000, "total_demand": 20000, "surplus_tiles": 8, "total_tiles": 10},
                    "wood": {"total_supply": 10000, "total_demand": 20000, "surplus_tiles": 0, "total_tiles": 10},
                }
            },
            "series": {},
        }
        checks = {c["id"]: c for c in evaluate_sanity_checks(health)}
        self.assertEqual(checks["global_scarcity_food"]["status"], "pass")
        self.assertEqual(checks["global_scarcity_wood"]["status"], "fail")
        self.assertIn("structural global shortage", checks["global_scarcity_wood"]["explanation"])

        # Dual physical-vs-book mode: passes when physical supply >= physical use even if trader bids push book S/D < 1
        dual_health = {
            "meta": {
                "global_scarcity": {
                    "wood": {
                        "total_supply": 195000, "total_demand": 420000,
                        "physical_supply": 96000, "physical_use": 78000,
                        "surplus_tiles": 2, "total_tiles": 13,
                    },
                    "furniture": {
                        "total_supply": 10000, "total_demand": 20000,
                        "physical_supply": 8000, "physical_use": 12000,
                        "surplus_tiles": 0, "total_tiles": 13,
                    },
                }
            },
            "series": {},
        }
        dchecks = {c["id"]: c for c in evaluate_sanity_checks(dual_health)}
        self.assertEqual(dchecks["global_scarcity_wood"]["status"], "pass")
        self.assertIn("phys 1.23×", dchecks["global_scarcity_wood"]["metric"])
        self.assertIn("book 0.46×", dchecks["global_scarcity_wood"]["metric"])
        self.assertIn("trader export bidding", dchecks["global_scarcity_wood"]["explanation"])
        self.assertEqual(dchecks["global_scarcity_furniture"]["status"], "fail")


if __name__ == "__main__":
    unittest.main()
