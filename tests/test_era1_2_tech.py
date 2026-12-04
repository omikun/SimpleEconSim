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

    def test_trade_route_diffusion_grants_spillover_xp(self):
        region, _ = self._make_region(river=False, iron=False)
        nbr = SimpleNamespace(wilderness=False, unlocked_techs=["crop_rotation"])
        region.neighbors = {"nbr": nbr}
        # Zero local production, but connected neighbor has crop_rotation (+2.5%/t = 87.5 XP/t)
        step_region_era1_2_tech(region, t=1)
        self.assertAlmostEqual(region.tech_xp.get("food", 0.0), 87.5, places=4)

    def test_npv_capital_adoption_conserves_cash_and_upgrades_machinery(self):
        from macro.era1_2_tech import step_region_npv_capital_adoption
        region, _ = self._make_region(river=True, iron=True)
        gov_agent = SimpleNamespace(id=999, cash=0.0)
        region.gov = SimpleNamespace(agent=gov_agent)
        region.bank = SimpleNamespace(interest_rate=0.05)
        region.recipes = {
            Goods.food: {"price": 1.0, "production": 5},
            Goods.wood: {"price": 1.0, "production": 3},
            Goods.tools: {"price": 14.0, "production": 2},
            Goods.furniture: {"price": 25.0, "production": 1},
        }
        artisan = SimpleNamespace(
            id=42, alive=True, is_government=False, is_trader=False,
            employer=None, output=Goods.furniture, cash=120.0,
            machinery_level=1.0, employees=[], wage=0.0,
        )
        region.agents = [artisan]
        cash_before = artisan.cash + gov_agent.cash
        adopted = step_region_npv_capital_adoption(region, t=5, unlocked_set={"fluvial_watermills"})
        self.assertEqual(len(adopted), 1)
        self.assertAlmostEqual(artisan.machinery_level, 1.5, places=4)
        self.assertAlmostEqual(artisan.cash + gov_agent.cash, cash_before, places=9)

    def test_era3_industrial_chain_coal_steam_railroads(self):
        region, nation = self._make_region(river=True, iron=True)
        # Step 1: unlock bloomery_iron -> coal_coking -> steam_engines -> railroads
        region.production_log[Goods.iron].append(1500.0)
        region.production_log[Goods.tools].append(1000.0)
        region.sold_log[Goods.food].append(30000.0)
        unlocked = step_region_era1_2_tech(region, t=1)
        self.assertIn("bloomery_iron", unlocked)
        self.assertIn("coal_coking", unlocked)
        self.assertIn("steam_engines", unlocked)
        self.assertIn("railroads", unlocked)
        self.assertAlmostEqual(region.recipes[Goods.transport]["capacity"], 80.0, places=4)
        self.assertEqual(region.max_trade_hops, 5)
        # Turnpikes (-0.04) + railroads (-0.08) reduce China's 0.68 parental stickiness
        self.assertLessEqual(nation.effective_family_occupation_weight(region), 0.56)


if __name__ == "__main__":
    unittest.main()
