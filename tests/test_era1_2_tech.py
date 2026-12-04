"""Unit tests for Phase 2 Era 1-2 real technologies, soil replenishment, and transport upgrades."""
import unittest
from types import SimpleNamespace

from goods import Goods
from macro.era1_2_tech import step_region_era1_2_tech
from macro.nation import Nation


class Era12TechTests(unittest.TestCase):
    def _make_region(self, river=True, iron=True, soil=0.75):
        nation = Nation("China", currency="CNY", register=False)
        region = SimpleNamespace(
            name="test_river_city",
            era1_2_tech_enabled=True,
            wilderness=False,
            is_river_corridor=river,
            neighbors={"nbr": object()},
            terrain={
                Goods.iron_ore: 2.0 if iron else 0.0,
                Goods.wool: 2.0,
                Goods.porcelain: 2.8,
            },
            agents=[],
            production_log={g: [] for g in Goods if g != Goods.none},
            sold_log={g: [] for g in Goods if g != Goods.none},
            recipes={Goods.transport: {"price": 1.0, "capacity": 10.0}},
            soil_fertility=soil,
            max_trade_hops=2,
            owner_nation=nation,
        )
        return region, nation

    def test_crop_rotation_and_legumes_replenish_soil(self):
        region, nation = self._make_region(river=False, soil=0.75)
        # Feed 4,000 food production XP -> unlocks crop_rotation
        region.production_log[Goods.food].append(4000.0)
        unlocked = step_region_era1_2_tech(region, t=1)
        self.assertIn("crop_rotation", unlocked)
        self.assertNotIn("legume_nitrogen_fixation", unlocked)
        self.assertAlmostEqual(region.soil_fertility, 0.765, places=4)
        self.assertAlmostEqual(region.tech_multipliers["food"], 1.10, places=4)

        # Feed another 9,000 food XP -> total 13,000 -> unlocks legume_nitrogen_fixation
        region.production_log[Goods.food].append(9000.0)
        unlocked2 = step_region_era1_2_tech(region, t=2)
        self.assertIn("legume_nitrogen_fixation", unlocked2)
        self.assertAlmostEqual(region.soil_fertility, 0.795, places=4)
        self.assertAlmostEqual(region.tech_multipliers["food"], round(1.10 * 1.15, 4), places=4)

    def test_transport_techs_upgrade_capacity_hops_and_reduce_parental_stickiness(self):
        region, nation = self._make_region(river=True)
        base_weight = nation.effective_family_occupation_weight(region)
        self.assertAlmostEqual(base_weight, 0.68, places=4)

        # Unlock fluvial_watermills + turnpikes + canals
        region.production_log[Goods.food].append(4500.0)
        region.sold_log[Goods.food].append(16000.0)
        unlocked = step_region_era1_2_tech(region, t=1)
        self.assertIn("fluvial_watermills", unlocked)
        self.assertIn("turnpikes", unlocked)
        self.assertIn("canals", unlocked)
        self.assertAlmostEqual(region.recipes[Goods.transport]["capacity"], 30.0, places=4)
        self.assertEqual(region.max_trade_hops, 4)
        # Turnpikes (-0.04) + Canals (-0.05) reduce parental stickiness from 0.68 -> 0.59
        self.assertAlmostEqual(nation.effective_family_occupation_weight(region), 0.59, places=4)

    def test_bloomery_gates_seed_drills(self):
        region, _ = self._make_region(iron=False)
        region.production_log[Goods.food].append(20000.0)
        unlocked = step_region_era1_2_tech(region, t=1)
        self.assertNotIn("bloomery_iron", unlocked)
        self.assertNotIn("seed_drills", unlocked)


if __name__ == "__main__":
    unittest.main()
