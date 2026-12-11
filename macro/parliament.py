#!/usr/bin/env python3
"""
parliament.py — National Parliament, Real-Agent Legislators, Custom Bill Designer,
and Shadow Eminence Political Influence (Phase 1).

Design invariants:
- National Parliament only (Phase 1), seat count proportional to national adult
  population or matched to real-country legislative seat ratios for presets.
- Every Member of Parliament (MP) is an actual living adult Agent from one of
  the nation's settled tiles, retaining real economic interests (wealth,
  owned corporation, occupation/sector, home city, living family/descendants).
- Shadow Eminence persists continuously across elections, party turnovers,
  and regime overthrows/coups.
- All monetary transfers (campaign donations, direct bribes, pork-barrel grants,
  kin sinecures) are 100% cash-conserving between real agents / treasury.
"""

from __future__ import annotations

import math
import random
from dataclasses import dataclass, field
from typing import Any


# Preset national legislative seat baselines (scaled from real-world legislatures
# to keep parliaments playable at 7..17 odd seats while preserving relative ratios).
PRESET_PARLIAMENT_SEATS: dict[str, int] = {
    "United States": 11,
    "US": 11,
    "China": 15,
    "Japan": 11,
    "Britain": 13,
    "UK": 13,
    "France": 11,
    "Germany": 13,
    "India": 15,
    "Russia": 11,
    "Brazil": 11,
    "Korea": 9,
    "South Korea": 9,
    "Italy": 11,
    "Spain": 9,
    "Canada": 9,
    "Australia": 7,
    "Ottoman Empire": 11,
    "Mexico": 9,
}

ELECTION_INTERVAL_TURNS = 20
DEFAULT_LOBBYING_TURNS = 3


def _clamp(val: float, lo: float, hi: float) -> float:
    return max(lo, min(hi, val))


def _odd(n: int) -> int:
    return n if n % 2 == 1 else n + 1


def _agent_id(agent: Any) -> int:
    return int(getattr(agent, "id", id(agent)))


def _agent_cash(agent: Any) -> float:
    return float(getattr(agent, "cash", 0.0) or 0.0)


def _agent_output_name(agent: Any) -> str:
    out = getattr(agent, "output", None)
    if out is None:
        return "none"
    return str(getattr(out, "name", out)).lower()


def _region_name(region: Any) -> str:
    return str(
        getattr(region, "city_name", None)
        or getattr(region, "display_name", None)
        or getattr(region, "name", "Unknown")
    )


def _region_cpi(region: Any) -> float:
    pl = getattr(region, "price_log", None)
    if isinstance(pl, dict):
        for k, series in pl.items():
            name = str(getattr(k, "name", k)).lower()
            if name == "food" and series:
                return max(0.25, float(series[-1]))
    return max(0.25, float(getattr(region, "food_price", 1.0) or 1.0))


def _settled_tiles(nation: Any) -> list:
    tiles = list(getattr(nation, "tiles", ()) or ())
    return [t for t in tiles if not getattr(t, "wilderness", False) and not getattr(t, "is_ocean", False)]


def _living_adults_in_tile(tile: Any, turn: int) -> list:
    out = []
    for a in getattr(tile, "agents", ()) or ():
        if not getattr(a, "alive", True):
            continue
        if getattr(a, "is_corporation", False) or getattr(a, "is_government", False):
            continue
        age_fn = getattr(a, "age", None)
        age = float(age_fn(turn)) if callable(age_fn) else float(turn - getattr(a, "birth_round", 0))
        if age >= 18.0:
            out.append(a)
    return out


def _agent_bloc(agent: Any, tile: Any) -> str:
    if getattr(agent, "company_owned", None) is not None:
        return "capitalist"
    if getattr(agent, "is_trader", False):
        return "merchant"
    out_name = _agent_output_name(agent)
    if out_name == "food" or getattr(agent, "is_lord", False):
        return "landed"
    if getattr(agent, "employer", None) is not None:
        return "labor"
    return "artisan"


def _agent_wealth(agent: Any, tile: Any) -> float:
    w = _agent_cash(agent)
    bank = getattr(tile, "bank", None)
    if bank is not None:
        deps = getattr(bank, "deposits", None)
        if isinstance(deps, dict):
            w += float(deps.get(agent, 0.0) or 0.0)
    return max(0.0, w)


def _living_family_members(agent: Any, nation: Any) -> list:
    """Find living relatives (descendants, parent, or siblings) across the nation."""
    relatives = []
    seen = {_agent_id(agent)}

    def _add(cand):
        if cand is None or not getattr(cand, "alive", True):
            return
        if getattr(cand, "is_corporation", False) or getattr(cand, "is_government", False):
            return
        cid = _agent_id(cand)
        if cid not in seen:
            seen.add(cid)
            relatives.append(cand)

    for d in getattr(agent, "descendants", ()) or ():
        _add(d)
    parent = getattr(agent, "parent", None)
    _add(parent)
    if parent is not None:
        for sib in getattr(parent, "descendants", ()) or ():
            _add(sib)
    return relatives


def _transfer_cash_conserved(src: Any, dst: Any, amount: float) -> float:
    """Conserved cash transfer between two cash-holding entities (Agent / GovAgent)."""
    if src is None or dst is None or amount <= 0.0:
        return 0.0
    avail = max(0.0, float(getattr(src, "cash", 0.0) or 0.0))
    paid = round(min(avail, float(amount)), 2)
    if paid <= 0.0:
        return 0.0
    src.cash = round(avail - paid, 2)
    dst.cash = round(float(getattr(dst, "cash", 0.0) or 0.0) + paid, 2)
    return paid


# ---------------------------------------------------------------------------
# Data models: PolicyClause, Bill, Seat, ShadowEminence
# ---------------------------------------------------------------------------

@dataclass
class PolicyClause:
    """One atomic legislative clause that mutates a real economy/political parameter."""

    kind: str          # e.g. 'tax_rate', 'import_tariff_rate', 'antitrust_hhi_threshold',
                       #      'max_workday_hours', 'ten_hour_act', 'factory_safety_act',
                       #      'truck_act', 'child_tax_deduction', 'anti_inflation_mandate',
                       #      'universal_suffrage', 'free_press_act', 'pork_barrel_grant'
    value: Any         # target numeric value, bool, or grant amount
    target_city: str | None = None
    label: str = ""

    def describe(self) -> str:
        if self.label:
            return self.label
        city_s = f" ({self.target_city})" if self.target_city else ""
        return f"{self.kind}={self.value}{city_s}"


@dataclass
class Bill:
    """A legislative bill (preset or player-designed omnibus) moving through Parliament."""

    bill_id: int
    title: str
    clauses: list[PolicyClause]
    proposed_turn: int
    sponsor: str = "shadow_eminence"
    stage: str = "committee"          # 'proposed' -> 'committee' -> 'floor_vote' -> 'enacted' | 'defeated'
    turns_until_vote: int = DEFAULT_LOBBYING_TURNS
    vote_tally: dict[str, int] = field(default_factory=dict)
    vote_records: list[dict] = field(default_factory=list)
    mp_influence_bonus: dict[int, float] = field(default_factory=dict)  # mp_agent_id -> vote swing for this bill
    mp_influence_reasons: dict[int, list[str]] = field(default_factory=dict)


@dataclass
class ParliamentSeat:
    """One seat in the National Parliament held by a living Agent."""

    seat_index: int
    home_city: str
    region: Any
    agent: Any
    bloc: str
    party: str
    elected_turn: int
    wealth_at_election: float = 0.0
    campaign_fund: float = 0.0
    approval: float = 60.0            # 0..100
    loyalty_to_shadow: float = 0.0    # -100..+100
    scandal_exposure: float = 0.0     # 0..100
    scandal_flipped_bill_ids: set[int] = field(default_factory=set)

    @property
    def agent_id(self) -> int:
        return _agent_id(self.agent)

    @property
    def is_vacant(self) -> bool:
        return self.agent is None or not getattr(self.agent, "alive", True)


@dataclass
class ShadowEminence:
    """Persistent player-controlled power behind the throne.

    Survives elections, party changes, and coups/regime overthrows intact.
    """

    name: str = "The Grey Eminence"
    political_capital: float = 100.0
    max_political_capital: float = 150.0
    credibility: float = 75.0         # 0..100; drops if caught in scandals
    regimes_survived: int = 0
    bills_enacted: int = 0
    bills_defeated: int = 0
    scandals_triggered: int = 0
    # Persistent leverage / loyalty keyed by agent_id so relationships survive
    # re-election and party realignments.
    agent_loyalty: dict[int, float] = field(default_factory=dict)
    agent_kompromat: dict[int, float] = field(default_factory=dict)
    action_log: list[dict] = field(default_factory=list)

    def on_turn(self) -> None:
        regen = 4.0 + 4.0 * (self.credibility / 100.0)
        self.political_capital = min(self.max_political_capital, round(self.political_capital + regen, 2))
        self.credibility = min(100.0, round(self.credibility + 0.5, 2))

    def on_regime_change(self, old_regime: str | None, new_regime: str | None, turn: int) -> None:
        """Called when the ruling party or regime is overturned; Shadow Eminence endures."""
        self.regimes_survived += 1
        self.action_log.append({
            "turn": int(turn),
            "kind": "regime_survived",
            "old_regime": old_regime,
            "new_regime": new_regime,
            "regimes_survived": self.regimes_survived,
        })


# ---------------------------------------------------------------------------
# Preset Bill Catalog (aligned with existing Nation / Government levers)
# ---------------------------------------------------------------------------

def preset_bill_catalog() -> dict[str, dict[str, Any]]:
    """Return the initial preset bill templates matching live economy levers."""
    return {
        "progressive_tax_hike": {
            "title": "Progressive Revenue Act (+5% Top Tax)",
            "clauses": [PolicyClause("tax_rate", 0.30, label="Top Income Tax -> 30%")],
        },
        "tax_cut_stimulus": {
            "title": "Enterprise Tax Relief Act (-5% Top Tax)",
            "clauses": [PolicyClause("tax_rate", 0.20, label="Top Income Tax -> 20%")],
        },
        "protective_tariff": {
            "title": "Protective Industrial Tariff Act (15%)",
            "clauses": [PolicyClause("import_tariff_rate", 0.15, label="Import Tariff -> 15%")],
        },
        "free_trade_act": {
            "title": "Free Trade & Customs Reduction Act (2%)",
            "clauses": [PolicyClause("import_tariff_rate", 0.02, label="Import Tariff -> 2%")],
        },
        "sherman_antitrust": {
            "title": "Anti-Monopoly Enforcement Act (HHI 2500)",
            "clauses": [PolicyClause("antitrust_hhi_threshold", 2500.0, label="Antitrust HHI -> 2500")],
        },
        "deregulate_trusts": {
            "title": "Industrial Consolidation Act (Antitrust HHI 5000)",
            "clauses": [PolicyClause("antitrust_hhi_threshold", 5000.0, label="Antitrust HHI -> 5000")],
        },
        "ten_hour_workday": {
            "title": "Ten-Hour Factory & Safety Act",
            "clauses": [
                PolicyClause("ten_hour_act", True, label="Enact Ten-Hour Act"),
                PolicyClause("max_workday_hours", 10.0, label="Max Workday -> 10h"),
                PolicyClause("factory_safety_act", True, label="Enact Factory Safety Act"),
            ],
        },
        "sound_money_charter": {
            "title": "Central Bank Price-Stability Mandate",
            "clauses": [PolicyClause("anti_inflation_mandate", True, label="Enable Auto Anti-Inflation")],
        },
        "universal_suffrage": {
            "title": "Universal Suffrage & Franchise Reform Act",
            "clauses": [PolicyClause("universal_suffrage", True, label="1 Adult = 1 Vote")],
        },
        "free_press_act": {
            "title": "Free Press & Anti-Corruption Audit Act",
            "clauses": [PolicyClause("free_press_act", 0.85, label="Press Freedom -> 85%")],
        },
        "family_tax_credit": {
            "title": "Family & Child Tax Deduction Act",
            "clauses": [PolicyClause("child_tax_deduction", True, label="Enable Child Tax Deduction")],
        },
        "famine_relief_charter": {
            "title": "National Famine Relief Charter (2% Hunger Trigger)",
            "clauses": [PolicyClause("welfare_hunger_trigger_pct", 0.02, label="Welfare Trigger -> 2% Hungry")],
        },
    }


# ---------------------------------------------------------------------------
# National Parliament
# ---------------------------------------------------------------------------

class NationalParliament:
    """One National Parliament per Nation, populated by real living adult Agents."""

    def __init__(self, nation: Any, shadow: ShadowEminence | None = None,
                 seed: int | None = None, use_preset_seat_ratios: bool = True):
        self.nation = nation
        self.shadow = shadow if shadow is not None else ShadowEminence()
        self.rng = random.Random(seed if seed is not None else hash(getattr(nation, "name", "nation")))
        self.use_preset_seat_ratios = use_preset_seat_ratios
        self.franchise_mode: str = "property_weighted"   # 'property_weighted' | 'universal_suffrage'
        self.press_freedom: float = 0.35                 # 0..1; scales scandal audit probability
        self.seats: list[ParliamentSeat] = []
        self.active_bills: list[Bill] = []
        self.bill_history: list[Bill] = []
        self.election_history: list[dict] = []
        self.scandal_log: list[dict] = []
        self.last_election_turn: int = -ELECTION_INTERVAL_TURNS
        self._next_bill_id: int = 1
        # Optional pre-election campaign donations keyed by agent_id
        self.pending_campaign_funds: dict[int, float] = {}

    def compute_seat_count(self, turn: int = 0) -> int:
        """Compute odd seat count from preset national ratio or proportional to adult population."""
        nname = str(getattr(self.nation, "name", ""))
        tiles = _settled_tiles(self.nation)
        if not tiles:
            return 0
        if self.use_preset_seat_ratios and nname in PRESET_PARLIAMENT_SEATS:
            base = PRESET_PARLIAMENT_SEATS[nname]
            return max(3, _odd(base))
        total_adults = sum(len(_living_adults_in_tile(t, turn)) for t in tiles)
        # Scale proportionally (~1 seat per 60 adults), clamped to playable odd range [5, 17]
        raw = int(round(max(5.0, total_adults / 60.0)))
        return int(_clamp(_odd(raw), 5, 17))

    def _apportion_seats(self, total_seats: int, tiles: list, turn: int) -> list[tuple[Any, int]]:
        """Apportion seats across settled cities by adult population (largest remainder)."""
        if not tiles or total_seats <= 0:
            return []
        pops = [max(1, len(_living_adults_in_tile(t, turn))) for t in tiles]
        tot_pop = sum(pops)
        alloc = [1 if total_seats >= len(tiles) else 0 for _ in tiles]
        remaining = total_seats - sum(alloc)
        if remaining > 0:
            quotas = [remaining * p / tot_pop for p in pops]
            floors = [int(math.floor(q)) for q in quotas]
            for i, f in enumerate(floors):
                alloc[i] += f
            leftover = total_seats - sum(alloc)
            rem_order = sorted(range(len(tiles)), key=lambda i: -(quotas[i] - floors[i]))
            for i in rem_order[:leftover]:
                alloc[i] += 1
        elif remaining < 0:
            # More cities than seats: pick top-population cities
            order = sorted(range(len(tiles)), key=lambda i: -pops[i])
            alloc = [0] * len(tiles)
            for i in order[:total_seats]:
                alloc[i] = 1
        return [(tiles[i], alloc[i]) for i in range(len(tiles)) if alloc[i] > 0]

    def _select_city_candidates(self, tile: Any, turn: int, n_slots: int) -> list[tuple[Any, str]]:
        """Pick real living adult candidates across socioeconomic blocs in *tile*."""
        adults = _living_adults_in_tile(tile, turn)
        if not adults:
            return []
        by_bloc: dict[str, list] = {"capitalist": [], "merchant": [], "landed": [], "labor": [], "artisan": []}
        for a in adults:
            by_bloc[_agent_bloc(a, tile)].append(a)
        for bloc_list in by_bloc.values():
            bloc_list.sort(key=lambda a: (-_agent_wealth(a, tile), _agent_id(a)))

        candidates: list[tuple[Any, str]] = []
        picked_ids: set[int] = set()
        target_pool = max(n_slots + 2, 3)
        # Round-robin across distinct blocs so every election has real class competition
        bloc_order = ("capitalist", "landed", "labor", "merchant", "artisan")
        depth = 0
        while len(candidates) < target_pool and depth < 10:
            added = False
            for b in bloc_order:
                lst = by_bloc[b]
                if depth < len(lst):
                    cand = lst[depth]
                    cid = _agent_id(cand)
                    if cid not in picked_ids:
                        picked_ids.add(cid)
                        candidates.append((cand, b))
                        added = True
                        if len(candidates) >= target_pool:
                            break
            if not added:
                break
            depth += 1
        return candidates

    def run_election(self, turn: int) -> list[ParliamentSeat]:
        """Run a National Parliament election across all settled cities."""
        tiles = _settled_tiles(self.nation)
        total_seats = self.compute_seat_count(turn)
        apportionment = self._apportion_seats(total_seats, tiles, turn)
        new_seats: list[ParliamentSeat] = []
        seat_idx = 0
        bloc_counts: dict[str, int] = {}

        for tile, count in apportionment:
            cname = _region_name(tile)
            cpi = _region_cpi(tile)
            voters = _living_adults_in_tile(tile, turn)
            candidates = self._select_city_candidates(tile, turn, count)
            if not candidates:
                continue

            # Tally votes under active franchise rule
            votes: dict[int, float] = {_agent_id(c): 0.0 for c, _ in candidates}
            cand_meta = {_agent_id(c): (c, b) for c, b in candidates}
            for v in voters:
                v_bloc = _agent_bloc(v, tile)
                v_wealth = _agent_wealth(v, tile)
                weight = 1.0 if self.franchise_mode == "universal_suffrage" else (1.0 + math.sqrt(v_wealth / max(0.25, cpi)))
                best_cid = None
                best_util = -1e9
                for cid, (c_obj, c_bloc) in cand_meta.items():
                    c_fund = float(self.pending_campaign_funds.get(cid, 0.0))
                    # Same-bloc affinity + diminishing-returns campaign spend + mild charisma/noise
                    align = 2.0 if v_bloc == c_bloc else (0.6 if {v_bloc, c_bloc} <= {"capitalist", "merchant"} else 0.0)
                    camp_boost = 0.25 * math.sqrt(max(0.0, c_fund) / max(0.25, cpi))
                    noise = self.rng.uniform(-0.35, 0.35)
                    u = align + camp_boost + noise
                    if u > best_util:
                        best_util = u
                        best_cid = cid
                if best_cid is not None:
                    votes[best_cid] += weight

            ranked = sorted(candidates, key=lambda cb: (-votes[_agent_id(cb[0])], _agent_id(cb[0])))
            for winner, w_bloc in ranked[:count]:
                wid = _agent_id(winner)
                party = {
                    "capitalist": "Industrialist Party",
                    "merchant": "Mercantile Party",
                    "landed": "Agrarian Party",
                    "labor": "Labor Party",
                    "artisan": "Civic Guild Party",
                }.get(w_bloc, "Independent")
                seat = ParliamentSeat(
                    seat_index=seat_idx,
                    home_city=cname,
                    region=tile,
                    agent=winner,
                    bloc=w_bloc,
                    party=party,
                    elected_turn=int(turn),
                    wealth_at_election=_agent_wealth(winner, tile),
                    campaign_fund=float(self.pending_campaign_funds.pop(wid, 0.0)),
                    approval=60.0,
                    loyalty_to_shadow=float(self.shadow.agent_loyalty.get(wid, 0.0)),
                    scandal_exposure=0.0,
                )
                new_seats.append(seat)
                bloc_counts[w_bloc] = bloc_counts.get(w_bloc, 0) + 1
                seat_idx += 1

        old_ruling = getattr(self.nation, "ruling_faction", None)
        self.seats = new_seats
        self.last_election_turn = int(turn)
        if bloc_counts:
            top_bloc = max(bloc_counts.items(), key=lambda kv: kv[1])[0]
            new_ruling = f"{top_bloc}_coalition"
            if old_ruling is not None and old_ruling != new_ruling:
                self.shadow.on_regime_change(old_ruling, new_ruling, turn)
            self.nation.ruling_faction = new_ruling

        self.election_history.append({
            "turn": int(turn),
            "franchise_mode": self.franchise_mode,
            "seat_count": len(new_seats),
            "bloc_counts": dict(bloc_counts),
            "ruling_faction": getattr(self.nation, "ruling_faction", None),
        })
        return new_seats

    def fill_vacancies(self, turn: int) -> int:
        """Replace any MP who died since the last election with a living citizen from the same city."""
        filled = 0
        seated_ids = {s.agent_id for s in self.seats if not s.is_vacant}
        for seat in self.seats:
            if not seat.is_vacant:
                continue
            adults = [a for a in _living_adults_in_tile(seat.region, turn) if _agent_id(a) not in seated_ids]
            if not adults:
                continue
            # Prefer same bloc, fallback to wealthiest adult
            same = [a for a in adults if _agent_bloc(a, seat.region) == seat.bloc]
            pool = same if same else adults
            pool.sort(key=lambda a: (-_agent_wealth(a, seat.region), _agent_id(a)))
            repl = pool[0]
            seat.agent = repl
            seat.bloc = _agent_bloc(repl, seat.region)
            seat.wealth_at_election = _agent_wealth(repl, seat.region)
            seat.loyalty_to_shadow = float(self.shadow.agent_loyalty.get(_agent_id(repl), 0.0))
            seat.scandal_exposure = 0.0
            seated_ids.add(_agent_id(repl))
            filled += 1
        return filled

    # -----------------------------------------------------------------------
    # Bill Proposal & Custom Bill Designer
    # -----------------------------------------------------------------------

    def propose_preset_bill(self, preset_key: str, turn: int,
                            lobbying_turns: int = DEFAULT_LOBBYING_TURNS) -> Bill:
        catalog = preset_bill_catalog()
        if preset_key not in catalog:
            raise KeyError(f"Unknown preset bill: {preset_key}")
        spec = catalog[preset_key]
        clauses = [PolicyClause(c.kind, c.value, c.target_city, c.label) for c in spec["clauses"]]
        return self.design_custom_bill(spec["title"], clauses, turn=turn,
                                       sponsor="shadow_eminence", lobbying_turns=lobbying_turns)

    def design_custom_bill(self, title: str, clauses: list[PolicyClause], turn: int,
                           sponsor: str = "shadow_eminence",
                           lobbying_turns: int = DEFAULT_LOBBYING_TURNS) -> Bill:
        """Player (or AI) designs a custom or omnibus bill at any parliament session."""
        if not clauses:
            raise ValueError("A bill must contain at least one PolicyClause")
        bill = Bill(
            bill_id=self._next_bill_id,
            title=str(title),
            clauses=list(clauses),
            proposed_turn=int(turn),
            sponsor=sponsor,
            stage="committee",
            turns_until_vote=max(1, int(lobbying_turns)),
        )
        self._next_bill_id += 1
        self.active_bills.append(bill)
        return bill

    # -----------------------------------------------------------------------
    # Legislator Voting Utility (Transparent Breakdown)
    # -----------------------------------------------------------------------

    def score_mp_vote(self, seat: ParliamentSeat, bill: Bill) -> dict[str, Any]:
        """Compute transparent vote utility for one MP on *bill*."""
        self_interest = 0.0
        constituent = 0.0
        ideology = 0.0
        reasons: list[str] = []

        gov = getattr(self.nation, "government", None)
        cur_tax = float(getattr(gov, "tax_rate", 0.25) or 0.25) if gov else 0.25
        cur_tariff = float(getattr(gov, "import_tariff_rate", 0.03) or 0.03) if gov else 0.03
        cur_hhi = float(getattr(self.nation, "antitrust_hhi_threshold", 3500.0) or 3500.0)
        cpi = _region_cpi(seat.region)
        wealth_ratio = _agent_wealth(seat.agent, seat.region) / max(1.0, 50.0 * cpi)

        for clause in bill.clauses:
            k = clause.kind
            v = clause.value
            if k == "tax_rate":
                delta = float(v) - cur_tax
                if seat.bloc in ("capitalist", "merchant", "landed"):
                    hit = -180.0 * delta * min(2.0, 0.7 + 0.3 * wealth_ratio)
                    self_interest += hit
                    reasons.append(f"Tax change {delta:+.0%} ({hit:+.1f})")
                else:
                    gain = 80.0 * delta
                    constituent += gain
                    reasons.append(f"Public revenue for {seat.home_city} ({gain:+.1f})")
            elif k == "import_tariff_rate":
                delta = float(v) - cur_tariff
                if seat.bloc == "capitalist":
                    hit = 140.0 * delta
                    self_interest += hit
                    reasons.append(f"Protects domestic industry ({hit:+.1f})")
                elif seat.bloc == "merchant":
                    hit = -200.0 * delta
                    self_interest += hit
                    reasons.append(f"Hurts merchant trade margins ({hit:+.1f})")
                else:
                    hit = -60.0 * delta
                    constituent += hit
                    reasons.append(f"Consumer price impact ({hit:+.1f})")
            elif k == "antitrust_hhi_threshold":
                tighter = float(v) < cur_hhi
                if seat.bloc == "capitalist":
                    hit = -30.0 if tighter else 25.0
                    self_interest += hit
                    reasons.append(f"Owns corporation: antitrust {'tighter' if tighter else 'looser'} ({hit:+.1f})")
                elif seat.bloc in ("labor", "artisan"):
                    hit = 20.0 if tighter else -15.0
                    ideology += hit
                    reasons.append(f"Anti-monopoly stance ({hit:+.1f})")
            elif k in ("ten_hour_act", "max_workday_hours", "factory_safety_act", "truck_act"):
                pro_labor = (bool(v) if isinstance(v, bool) else float(v) <= 10.0)
                if seat.bloc == "capitalist":
                    hit = -22.0 if pro_labor else 15.0
                    self_interest += hit
                    reasons.append(f"Factory labor cost impact ({hit:+.1f})")
                elif seat.bloc in ("labor", "artisan"):
                    hit = 26.0 if pro_labor else -20.0
                    constituent += hit
                    reasons.append(f"Worker hours/safety protection ({hit:+.1f})")
            elif k == "universal_suffrage":
                if seat.bloc in ("capitalist", "landed"):
                    self_interest -= 24.0
                    reasons.append("Dilutes elite voting weight (-24.0)")
                else:
                    ideology += 28.0
                    reasons.append("Expands voter franchise (+28.0)")
            elif k == "free_press_act":
                if seat.scandal_exposure > 15.0:
                    self_interest -= 25.0
                    reasons.append("Fears press audit of own scandals (-25.0)")
                else:
                    ideology += 10.0
                    reasons.append("Supports clean-government press (+10.0)")
            elif k == "anti_inflation_mandate":
                if seat.bloc in ("merchant", "capitalist", "landed"):
                    self_interest += 14.0
                    reasons.append("Preserves purchasing power (+14.0)")
                else:
                    constituent += 8.0
                    reasons.append("Stabilizes food CPI (+8.0)")
            elif k == "child_tax_deduction":
                constituent += 12.0
                reasons.append("Popular family tax relief (+12.0)")
            elif k == "welfare_hunger_trigger_pct":
                more_generous = float(v) < float(getattr(self.nation, "welfare_hunger_trigger_pct", 0.05) or 0.05)
                if seat.bloc in ("labor", "artisan"):
                    hit = 20.0 if more_generous else -18.0
                    constituent += hit
                    reasons.append(f"Famine relief safety net ({hit:+.1f})")
                elif seat.bloc in ("capitalist", "landed"):
                    hit = -12.0 if more_generous else 10.0
                    self_interest += hit
                    reasons.append(f"Treasury welfare spending ({hit:+.1f})")
            elif k == "pork_barrel_grant":
                if clause.target_city == seat.home_city:
                    boost = min(35.0, 12.0 + 0.15 * float(v) / max(1.0, cpi))
                    constituent += boost
                    reasons.append(f"Pork-barrel grant for {seat.home_city} ({boost:+.1f})")
                else:
                    constituent -= 4.0
                    reasons.append(f"Spending goes to {clause.target_city} (-4.0)")

        # Shadow Eminence influence + loyalty + scandal penalty
        aid = seat.agent_id
        influence = 0.20 * seat.loyalty_to_shadow + float(bill.mp_influence_bonus.get(aid, 0.0))
        if aid in bill.mp_influence_reasons:
            reasons.extend(bill.mp_influence_reasons[aid])
        if bill.bill_id in seat.scandal_flipped_bill_ids:
            influence -= 60.0
            reasons.append("Scandal exposed: flips No to save face (-60.0)")

        total = round(self_interest + constituent + ideology + influence, 2)
        stance = "yes" if total >= 5.0 else ("no" if total <= -5.0 else "undecided")
        return {
            "seat_index": seat.seat_index,
            "agent_id": aid,
            "home_city": seat.home_city,
            "bloc": seat.bloc,
            "party": seat.party,
            "self_interest": round(self_interest, 2),
            "constituent": round(constituent, 2),
            "ideology": round(ideology, 2),
            "influence": round(influence, 2),
            "total": total,
            "stance": stance,
            "scandal_exposure": round(seat.scandal_exposure, 1),
            "reasons": reasons,
        }

    # -----------------------------------------------------------------------
    # Shadow Eminence Influence Levers (Above-Board + Plausible Deniability)
    # -----------------------------------------------------------------------

    def _treasury_agent(self) -> Any:
        gov = getattr(self.nation, "government", None)
        if gov is not None and getattr(gov, "agent", None) is not None:
            return gov.agent
        for t in _settled_tiles(self.nation):
            inst = getattr(t, "_institutions", None)
            if inst and getattr(inst, "gov", None) and getattr(inst.gov, "agent", None):
                return inst.gov.agent
        return None

    def apply_influence_lever(self, lever: str, seat: ParliamentSeat, *,
                              bill: Bill | None = None, amount: float = 0.0,
                              funder: Any = None, turn: int = 0) -> dict[str, Any]:
        """Execute a Shadow Eminence influence lever on *seat*.

        Supported levers:
        - 'pork_barrel'        : Legal; adds a city grant clause to *bill* (0 exposure).
        - 'campaign_donation'  : Legal; conserved cash -> MP's campaign_fund (+5 exposure).
        - 'kin_board_seat'     : Plausible deniability; pays a living relative of MP (+8 exposure).
        - 'sweetheart_loan'    : Plausible deniability; lowers credit pressure on MP/firm (+15 exposure).
        - 'opposition_research': Audits rival MP; if dirty, leaks scandal & tanks approval.
        - 'direct_bribe'       : Illicit; conserved cash -> MP, huge +40 swing (+35 exposure).
        """
        src = funder if funder is not None else self._treasury_agent()
        aid = seat.agent_id
        cpi = _region_cpi(seat.region)
        result: dict[str, Any] = {"lever": lever, "target_agent_id": aid, "ok": False}

        if lever == "pork_barrel":
            if bill is None:
                result["error"] = "pork_barrel requires an active bill"
                return result
            grant = amount if amount > 0 else round(40.0 * cpi, 2)
            bill.clauses.append(PolicyClause("pork_barrel_grant", grant, target_city=seat.home_city,
                                             label=f"Regional Grant to {seat.home_city} (${grant:.0f})"))
            self.shadow.political_capital = max(0.0, self.shadow.political_capital - 10.0)
            result.update({"ok": True, "grant": grant, "exposure_added": 0.0})

        elif lever == "campaign_donation":
            cost = amount if amount > 0 else round(30.0 * cpi, 2)
            paid = _transfer_cash_conserved(src, seat.agent, cost) if src is not None else cost
            self.pending_campaign_funds[aid] = self.pending_campaign_funds.get(aid, 0.0) + paid
            seat.campaign_fund += paid
            seat.loyalty_to_shadow = _clamp(seat.loyalty_to_shadow + 15.0, -100.0, 100.0)
            self.shadow.agent_loyalty[aid] = seat.loyalty_to_shadow
            seat.scandal_exposure = _clamp(seat.scandal_exposure + 5.0, 0.0, 100.0)
            if bill is not None:
                bill.mp_influence_bonus[aid] = bill.mp_influence_bonus.get(aid, 0.0) + 14.0
                bill.mp_influence_reasons.setdefault(aid, []).append("Campaign donation (+14.0)")
            result.update({"ok": True, "paid": paid, "exposure_added": 5.0})

        elif lever == "kin_board_seat":
            relatives = _living_family_members(seat.agent, self.nation)
            if not relatives:
                result["error"] = "MP has no living relatives for kin placement"
                return result
            kin = relatives[0]
            stipend = amount if amount > 0 else round(25.0 * cpi, 2)
            paid = _transfer_cash_conserved(src, kin, stipend) if src is not None else stipend
            seat.loyalty_to_shadow = _clamp(seat.loyalty_to_shadow + 20.0, -100.0, 100.0)
            self.shadow.agent_loyalty[aid] = seat.loyalty_to_shadow
            seat.scandal_exposure = _clamp(seat.scandal_exposure + 8.0, 0.0, 100.0)
            if bill is not None:
                bill.mp_influence_bonus[aid] = bill.mp_influence_bonus.get(aid, 0.0) + 22.0
                bill.mp_influence_reasons.setdefault(aid, []).append(
                    f"Kin board sinecure to relative #{_agent_id(kin)} (+22.0)"
                )
            result.update({"ok": True, "kin_agent_id": _agent_id(kin), "paid": paid, "exposure_added": 8.0})

        elif lever == "sweetheart_loan":
            self.shadow.political_capital = max(0.0, self.shadow.political_capital - 15.0)
            seat.loyalty_to_shadow = _clamp(seat.loyalty_to_shadow + 18.0, -100.0, 100.0)
            self.shadow.agent_loyalty[aid] = seat.loyalty_to_shadow
            seat.scandal_exposure = _clamp(seat.scandal_exposure + 15.0, 0.0, 100.0)
            if bill is not None:
                bill.mp_influence_bonus[aid] = bill.mp_influence_bonus.get(aid, 0.0) + 24.0
                bill.mp_influence_reasons.setdefault(aid, []).append("Sweetheart credit line (+24.0)")
            result.update({"ok": True, "exposure_added": 15.0})

        elif lever == "opposition_research":
            self.shadow.political_capital = max(0.0, self.shadow.political_capital - 12.0)
            if seat.scandal_exposure >= 15.0:
                seat.approval = max(0.0, seat.approval - 35.0)
                self.shadow.agent_kompromat[aid] = seat.scandal_exposure
                if bill is not None:
                    bill.mp_influence_bonus[aid] = bill.mp_influence_bonus.get(aid, 0.0) + 20.0
                    bill.mp_influence_reasons.setdefault(aid, []).append("Kompromat leverage (+20.0)")
                result.update({"ok": True, "dirt_found": True, "exposure_added": 0.0})
            else:
                # Backfire on Shadow Eminence credibility if target is clean
                self.shadow.credibility = max(0.0, self.shadow.credibility - 8.0)
                result.update({"ok": True, "dirt_found": False, "backfire": True})

        elif lever == "direct_bribe":
            bribe = amount if amount > 0 else round(50.0 * cpi, 2)
            paid = _transfer_cash_conserved(src, seat.agent, bribe) if src is not None else bribe
            seat.scandal_exposure = _clamp(seat.scandal_exposure + 35.0, 0.0, 100.0)
            if bill is not None:
                bill.mp_influence_bonus[aid] = bill.mp_influence_bonus.get(aid, 0.0) + 40.0
                bill.mp_influence_reasons.setdefault(aid, []).append("Secret cash bribe (+40.0)")
            result.update({"ok": True, "paid": paid, "exposure_added": 35.0})

        else:
            result["error"] = f"Unknown lever: {lever}"
            return result

        self.shadow.action_log.append({"turn": int(turn), **result})
        return result

    # -----------------------------------------------------------------------
    # Scandal Audits, Floor Votes, Enactment & Per-Turn Step
    # -----------------------------------------------------------------------

    def run_scandal_audits(self, turn: int) -> list[dict]:
        """Roll Free-Press / Anti-Corruption audits on exposed MPs."""
        uncovered = []
        for seat in self.seats:
            if seat.is_vacant or seat.scandal_exposure <= 20.0:
                continue
            prob = _clamp((seat.scandal_exposure / 100.0) * self.press_freedom * 0.65, 0.0, 0.90)
            if self.rng.random() < prob:
                seat.approval = max(0.0, seat.approval - 40.0)
                seat.scandal_exposure = max(0.0, seat.scandal_exposure - 30.0)
                self.shadow.credibility = max(0.0, self.shadow.credibility - 12.0)
                self.shadow.scandals_triggered += 1
                for b in self.active_bills:
                    seat.scandal_flipped_bill_ids.add(b.bill_id)
                evt = {
                    "turn": int(turn),
                    "kind": "political_scandal",
                    "agent_id": seat.agent_id,
                    "home_city": seat.home_city,
                    "press_freedom": round(self.press_freedom, 2),
                }
                self.scandal_log.append(evt)
                uncovered.append(evt)
        return uncovered

    def _enact_bill(self, bill: Bill, turn: int) -> None:
        """Apply every PolicyClause in *bill* onto live Nation / Government / Region objects."""
        gov = getattr(self.nation, "government", None)
        tiles = _settled_tiles(self.nation)
        treasury = self._treasury_agent()

        for clause in bill.clauses:
            k, v = clause.kind, clause.value
            if k == "tax_rate" and gov is not None:
                gov.tax_rate = _clamp(float(v), 0.05, 0.75)
            elif k == "import_tariff_rate" and gov is not None:
                gov.import_tariff_enabled = float(v) > 0.0
                gov.import_tariff_rate = _clamp(float(v), 0.0, 0.50)
            elif k == "antitrust_hhi_threshold":
                self.nation.antitrust_hhi_threshold = float(v)
            elif k == "max_workday_hours":
                self.nation.max_workday_hours = _clamp(float(v), 6.0, 16.0)
            elif k == "ten_hour_act":
                self.nation.ten_hour_act = bool(v)
            elif k == "factory_safety_act":
                self.nation.factory_safety_act = bool(v)
            elif k == "truck_act":
                self.nation.truck_act_enacted = bool(v)
            elif k == "child_tax_deduction" and gov is not None:
                gov.child_tax_deduction_enabled = bool(v)
            elif k == "welfare_hunger_trigger_pct":
                self.nation.welfare_hunger_trigger_pct = _clamp(float(v), 0.0, 1.0)
            elif k == "anti_inflation_mandate":
                for t in tiles:
                    b = getattr(t, "bank", None)
                    if b is not None:
                        b.auto_anti_inflation_policy = bool(v)
            elif k == "universal_suffrage":
                self.franchise_mode = "universal_suffrage" if bool(v) else "property_weighted"
            elif k == "free_press_act":
                self.press_freedom = _clamp(float(v), 0.05, 1.0)
            elif k == "pork_barrel_grant" and clause.target_city and treasury is not None:
                for t in tiles:
                    if _region_name(t) == clause.target_city:
                        inst = getattr(t, "_institutions", None)
                        local_gov = getattr(inst, "gov", None) if inst else None
                        local_agent = getattr(local_gov, "agent", None) if local_gov else None
                        if local_agent is not None and local_agent is not treasury:
                            _transfer_cash_conserved(treasury, local_agent, float(v))
                        break

    def resolve_floor_vote(self, bill: Bill, turn: int) -> dict[str, Any]:
        """Conduct the floor vote for *bill* and enact if Yes > No."""
        yes_n = no_n = abstain_n = 0
        records = []
        for seat in self.seats:
            if seat.is_vacant:
                continue
            sc = self.score_mp_vote(seat, bill)
            if sc["total"] > 0.0:
                yes_n += 1
                sc["vote"] = "yes"
            elif sc["total"] < 0.0:
                no_n += 1
                sc["vote"] = "no"
            else:
                abstain_n += 1
                sc["vote"] = "abstain"
            records.append(sc)
        bill.vote_records = records
        bill.vote_tally = {"yes": yes_n, "no": no_n, "abstain": abstain_n}
        if yes_n > no_n:
            bill.stage = "enacted"
            self._enact_bill(bill, turn)
            self.shadow.bills_enacted += 1
        else:
            bill.stage = "defeated"
            self.shadow.bills_defeated += 1
        if bill in self.active_bills:
            self.active_bills.remove(bill)
        self.bill_history.append(bill)
        return {"bill_id": bill.bill_id, "title": bill.title, "stage": bill.stage, "tally": bill.vote_tally}

    def step_turn(self, turn: int) -> dict[str, Any]:
        """Advance Parliament & Shadow Eminence by one turn."""
        self.shadow.on_turn()
        summary: dict[str, Any] = {"turn": int(turn), "election": False, "scandals": [], "votes": []}

        if not self.seats or (int(turn) - self.last_election_turn >= ELECTION_INTERVAL_TURNS):
            self.run_election(turn)
            summary["election"] = True
        else:
            self.fill_vacancies(turn)

        summary["scandals"] = self.run_scandal_audits(turn)

        for bill in list(self.active_bills):
            bill.turns_until_vote -= 1
            if bill.turns_until_vote <= 0:
                summary["votes"].append(self.resolve_floor_vote(bill, turn))

        return summary

    def snapshot_ui_state(self) -> dict[str, Any]:
        """Serialize live Parliament, Bills, and Shadow Eminence state for dashboard/UI panels."""
        bills_out = []
        for b in self.active_bills:
            scores = [self.score_mp_vote(s, b) for s in self.seats if not s.is_vacant]
            bills_out.append({
                "bill_id": b.bill_id,
                "title": b.title,
                "stage": b.stage,
                "turns_until_vote": b.turns_until_vote,
                "clauses": [c.describe() for c in b.clauses],
                "projected_yes": sum(1 for r in scores if r["stance"] == "yes"),
                "projected_no": sum(1 for r in scores if r["stance"] == "no"),
                "projected_undecided": sum(1 for r in scores if r["stance"] == "undecided"),
                "mp_scores": scores,
            })
        return {
            "nation": getattr(self.nation, "name", "?"),
            "franchise_mode": self.franchise_mode,
            "press_freedom": round(self.press_freedom, 2),
            "ruling_faction": getattr(self.nation, "ruling_faction", None),
            "seat_count": len(self.seats),
            "shadow_eminence": {
                "name": self.shadow.name,
                "political_capital": self.shadow.political_capital,
                "credibility": self.shadow.credibility,
                "regimes_survived": self.shadow.regimes_survived,
                "bills_enacted": self.shadow.bills_enacted,
                "bills_defeated": self.shadow.bills_defeated,
                "scandals_triggered": self.shadow.scandals_triggered,
            },
            "seats": [
                {
                    "seat_index": s.seat_index,
                    "agent_id": s.agent_id,
                    "home_city": s.home_city,
                    "bloc": s.bloc,
                    "party": s.party,
                    "approval": round(s.approval, 1),
                    "loyalty_to_shadow": round(s.loyalty_to_shadow, 1),
                    "scandal_exposure": round(s.scandal_exposure, 1),
                }
                for s in self.seats if not s.is_vacant
            ],
            "active_bills": bills_out,
        }
