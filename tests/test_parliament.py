#!/usr/bin/env python3
"""Unit & integration tests for National Parliament & Shadow Eminence (Phase 1)."""

from __future__ import annotations

import json
import os
import sys
from types import SimpleNamespace

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
for d in ("", "core", "agents", "economy", "macro", "micro", "meso"):
    p = os.path.join(ROOT, d) if d else ROOT
    if p not in sys.path:
        sys.path.insert(0, p)

from parliament import (
    NationalParliament,
    PolicyClause,
    ShadowEminence,
    preset_bill_catalog,
)


class _DummyOutput:
    def __init__(self, name: str):
        self.name = name


class _DummyAgent:
    def __init__(self, aid: int, *, cash: float = 10.0, birth_round: int = -25,
                 output: str = "wood", is_trader: bool = False,
                 company_owned=None, employer=None, is_lord: bool = False,
                 alive: bool = True):
        self.id = aid
        self.cash = float(cash)
        self.birth_round = birth_round
        self.output = _DummyOutput(output)
        self.is_trader = is_trader
        self.is_corporation = False
        self.is_government = False
        self.is_lord = is_lord
        self.company_owned = company_owned
        self.employer = employer
        self.alive = alive
        self.descendants = []
        self.parent = None

    def age(self, turn: int) -> float:
        return float(turn - self.birth_round)


class _DummyBank:
    def __init__(self):
        self.deposits = {}
        self.auto_anti_inflation_policy = False


class _DummyRegion:
    def __init__(self, name: str, agents: list, *, food_price: float = 1.0):
        self.name = name
        self.city_name = name
        self.wilderness = False
        self.is_ocean = False
        self.agents = list(agents)
        self.food_price = food_price
        self.bank = _DummyBank()
        self.local_gov_agent = _DummyAgent(9000 + abs(hash(name)) % 500, cash=500.0)
        self.local_gov_agent.is_government = True
        self._institutions = SimpleNamespace(gov=SimpleNamespace(agent=self.local_gov_agent))


class _DummyNation:
    def __init__(self, name: str, tiles: list, treasury_cash: float = 5000.0):
        self.name = name
        self.tiles = list(tiles)
        self.regime_type = "democracy"
        self.ruling_faction = None
        self.ten_hour_act = False
        self.max_workday_hours = 16.0
        self.factory_safety_act = False
        self.truck_act_enacted = False
        self.antitrust_hhi_threshold = 3500.0
        gov_agent = _DummyAgent(99999, cash=treasury_cash)
        gov_agent.is_government = True
        self.government = SimpleNamespace(
            agent=gov_agent,
            tax_rate=0.25,
            import_tariff_enabled=True,
            import_tariff_rate=0.03,
            child_tax_deduction_enabled=False,
        )


def _make_sample_nation(name: str = "United States") -> _DummyNation:
    """Create a 3-city nation with capitalists, merchants, landlords, workers, and families."""
    aid = 1
    tiles = []
    for city in ("Washington", "Boston", "Chicago"):
        agents = []
        # 2 capitalists with living adult children (for kin_board_seat tests)
        for _ in range(2):
            cap = _DummyAgent(aid, cash=400.0, output="furniture", company_owned=object())
            aid += 1
            kid = _DummyAgent(aid, cash=20.0, output="furniture", employer=object())
            kid.parent = cap
            cap.descendants.append(kid)
            aid += 1
            agents.extend([cap, kid])
        # 2 merchants
        for _ in range(2):
            agents.append(_DummyAgent(aid, cash=250.0, output="wood", is_trader=True))
            aid += 1
        # 3 landed farmers
        for _ in range(3):
            agents.append(_DummyAgent(aid, cash=180.0, output="food"))
            aid += 1
        # 8 factory workers
        for _ in range(8):
            agents.append(_DummyAgent(aid, cash=15.0, output="furniture", employer=object()))
            aid += 1
        tiles.append(_DummyRegion(city, agents))
    return _DummyNation(name, tiles)


def _total_cash(nation: _DummyNation) -> float:
    tot = nation.government.agent.cash
    for t in nation.tiles:
        tot += t.local_gov_agent.cash
        for a in t.agents:
            tot += a.cash
    return round(tot, 2)


def test_preset_and_proportional_seat_counts():
    us = _make_sample_nation("United States")
    p_us = NationalParliament(us, seed=42, use_preset_seat_ratios=True)
    assert p_us.compute_seat_count(turn=1) == 11

    cn = _make_sample_nation("China")
    p_cn = NationalParliament(cn, seed=42, use_preset_seat_ratios=True)
    assert p_cn.compute_seat_count(turn=1) == 15

    custom = _make_sample_nation("Freedonia")
    p_custom = NationalParliament(custom, seed=42, use_preset_seat_ratios=False)
    assert p_custom.compute_seat_count(turn=1) == 5  # 51 adults -> clamped to min odd 5


def test_election_real_agents_and_vacancy_fill():
    nation = _make_sample_nation("United States")
    p = NationalParliament(nation, seed=7)
    seats = p.run_election(turn=1)
    assert len(seats) == 11
    # All 3 cities represented and all MPs are living distinct agents
    assert {s.home_city for s in seats} == {"Washington", "Boston", "Chicago"}
    assert len({s.agent_id for s in seats}) == 11

    # Kill seat 0 MP and verify fill_vacancies replaces them with a living citizen
    old_id = seats[0].agent_id
    seats[0].agent.alive = False
    assert p.fill_vacancies(turn=2) == 1
    assert seats[0].agent_id != old_id
    assert seats[0].agent.alive is True


def test_shadow_eminence_survives_regime_turnover():
    nation = _make_sample_nation("Japan")
    shadow = ShadowEminence(name="Lord Kuroda", political_capital=120.0)
    p = NationalParliament(nation, shadow=shadow, seed=11)
    p.run_election(turn=1)
    target_seat = p.seats[0]
    p.apply_influence_lever("campaign_donation", target_seat, amount=30.0, turn=2)
    assert shadow.agent_loyalty[target_seat.agent_id] == 15.0

    # Overturn government / change regime
    shadow.on_regime_change("democracy", "autocracy", turn=5)
    assert shadow.regimes_survived == 1
    assert shadow.political_capital == 120.0
    assert shadow.agent_loyalty[target_seat.agent_id] == 15.0


def test_custom_bill_designer_and_enactment():
    nation = _make_sample_nation("United States")
    p = NationalParliament(nation, seed=19)
    p.run_election(turn=1)
    cash_before = _total_cash(nation)

    # Custom omnibus bill combining antitrust reform + workday cap + pork-barrel rider
    bill = p.design_custom_bill(
        "Grand Industrial & Civic Compromise",
        [
            PolicyClause("antitrust_hhi_threshold", 2500.0),
            PolicyClause("max_workday_hours", 10.0),
            PolicyClause("ten_hour_act", True),
            PolicyClause("pork_barrel_grant", 200.0, target_city="Boston"),
        ],
        turn=2,
        lobbying_turns=1,
    )
    # Use influence levers on any No-leaning MPs so the bill passes
    for seat in p.seats:
        sc = p.score_mp_vote(seat, bill)
        if sc["total"] <= 0:
            p.apply_influence_lever("campaign_donation", seat, bill=bill, amount=25.0, turn=2)
            p.apply_influence_lever("sweetheart_loan", seat, bill=bill, turn=2)

    res = p.step_turn(turn=3)
    assert len(res["votes"]) == 1
    assert res["votes"][0]["stage"] == "enacted"
    assert nation.antitrust_hhi_threshold == 2500.0
    assert nation.max_workday_hours == 10.0
    assert nation.ten_hour_act is True
    # 100% cash conservation across campaign donations + pork-barrel treasury grant!
    assert _total_cash(nation) == cash_before


def test_plausible_deniability_kin_board_seat_and_scandal_audit():
    nation = _make_sample_nation("United States")
    p = NationalParliament(nation, seed=3)
    p.press_freedom = 0.95  # High free-press accountability
    p.run_election(turn=1)
    cash_before = _total_cash(nation)

    # Pick a capitalist MP who has a living child
    cap_seat = next(s for s in p.seats if s.agent.descendants)
    bill = p.propose_preset_bill("sherman_antitrust", turn=2, lobbying_turns=3)

    mp_cash_before = cap_seat.agent.cash
    kin = cap_seat.agent.descendants[0]
    kin_cash_before = kin.cash

    res = p.apply_influence_lever("kin_board_seat", cap_seat, bill=bill, amount=40.0, turn=2)
    assert res["ok"] is True
    assert res["kin_agent_id"] == kin.id
    # Plausible deniability: ZERO direct cash went to the MP, cash went to their living relative!
    assert cap_seat.agent.cash == mp_cash_before
    assert kin.cash == kin_cash_before + 40.0
    assert _total_cash(nation) == cash_before

    # Now hit another MP with heavy direct bribes -> opposition research finds dirt & free-press audit catches them
    other_seat = next(s for s in p.seats if s is not cap_seat)
    p.apply_influence_lever("direct_bribe", other_seat, bill=bill, amount=50.0, turn=2)
    p.apply_influence_lever("direct_bribe", other_seat, bill=bill, amount=50.0, turn=2)
    assert other_seat.scandal_exposure >= 70.0
    assert _total_cash(nation) == cash_before

    opp = p.apply_influence_lever("opposition_research", other_seat, bill=bill, turn=2)
    assert opp["dirt_found"] is True

    # Run audits until uncovered (high exposure * high press_freedom)
    caught = []
    for t in range(3, 15):
        caught.extend(p.run_scandal_audits(turn=t))
        if caught:
            break
    assert len(caught) >= 1
    assert bill.bill_id in other_seat.scandal_flipped_bill_ids


def test_ui_snapshot_and_preset_catalog():
    nation = _make_sample_nation("United States")
    p = NationalParliament(nation, seed=5)
    p.run_election(turn=1)
    p.propose_preset_bill("universal_suffrage", turn=2)
    ui = p.snapshot_ui_state()
    assert ui["seat_count"] == 11
    assert len(ui["active_bills"]) == 1
    assert len(ui["active_bills"][0]["mp_scores"]) == 11
    # Must be cleanly JSON-serializable for dashboard/UI
    dumped = json.dumps(ui)
    assert "Universal Suffrage" in dumped
    assert len(preset_bill_catalog()) >= 10


if __name__ == "__main__":
    tests = [
        test_preset_and_proportional_seat_counts,
        test_election_real_agents_and_vacancy_fill,
        test_shadow_eminence_survives_regime_turnover,
        test_custom_bill_designer_and_enactment,
        test_plausible_deniability_kin_board_seat_and_scandal_audit,
        test_ui_snapshot_and_preset_catalog,
    ]
    for fn in tests:
        fn()
        print(f"  [PASS] {fn.__name__}")
    print(f"All {len(tests)}/{len(tests)} parliament tests passed.")
