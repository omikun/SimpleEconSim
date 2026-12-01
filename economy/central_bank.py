"""National Central Bank: monetary policy, CCyB, commercial bank reserves (IORB), and statutory seigniorage."""

from __future__ import annotations

from collections import defaultdict

# Authentic historical currency reform progressions per base currency code.
CURRENCY_REDENOMINATION_NAMES: dict[str, tuple[str, ...]] = {
    "USD": ("New USD", "Greenback", "Gold Dollar", "Continental"),
    "CNY": ("New Yuan", "Gold Yuan", "Silver Yuan", "Renminbi"),
    "JPY": ("Shin-Yen", "New Yen", "Gold Yen", "Taisho Yen"),
    "INR": ("New Rupee", "Mohur", "Sovereign Rupee", "Ashoka Rupee"),
    "IDR": ("New Rupiah", "Nusantara Rupiah", "Gold Rupiah", "Garuda Rupiah"),
    "BRL": ("Cruzeiro", "Cruzado", "Cruzeiro Real", "Real"),
    "MXN": ("Nuevo Peso", "Peso Oro", "Sol Peso", "Aztec Peso"),
    "NGN": ("New Naira", "Sovereign Naira", "Eco Naira", "Gold Naira"),
    "PKR": ("New PKR", "Indus Rupee", "Crescent Rupee", "Sovereign PKR"),
    "BDT": ("New Taka", "Sonar Taka", "Bengal Taka", "Delta Taka"),
    "RUB": ("Chervonets", "New Ruble", "Sovereign Ruble", "Gold Ruble"),
    "KRW": ("Hwan", "New Won", "Sovereign Won", "Gold Won"),
    "VND": ("New Dong", "Viet Dong", "Gold Dong", "Sovereign Dong"),
    "GBP": ("New Pound", "Sovereign", "Guinea", "Crown"),
    "EUR": ("Rentenmark", "New Franc", "Ecu", "New Euro"),
    "EGP": ("New Pound", "Nile Pound", "Qirsh Gold", "Alexandrian Pound"),
}


def next_currency_name(base_currency: str, redenomination_index: int) -> str:
    """Return the next historical currency name for *base_currency* (0-based index)."""
    seq = CURRENCY_REDENOMINATION_NAMES.get(base_currency)
    if seq and 0 <= redenomination_index < len(seq):
        return seq[redenomination_index]
    if redenomination_index == 0:
        return f"New {base_currency}"
    return f"New {base_currency} {redenomination_index + 1}"


class CentralBank:
    """One Central Bank per Nation, governing its currency and member commercial banks.

    Commercial banks (one per settled tile) read ``policy_rate``, ``ccyb``, and
    ``anti_inflation_policy_enabled`` from their nation's ``CentralBank``, and
    may park excess capital in Central Bank reserves (earning IORB) instead of
    expanding private credit during inflationary booms.
    """

    def __init__(self, name: str, currency: str, gov=None):
        self.name = name
        self.base_currency = currency
        self.currency = currency
        self.gov = gov
        self.redenomination_count = 0
        self.redenomination_log = []
        self.auto_redenominate = False
        self.redenomination_threshold = 1000.0
        self.redenomination_factor = 1000.0
        self.capital = 0.0
        self.policy_rate = 0.005
        self.ccyb = 0.0
        self.iorb_rate = 0.00375
        self.base_price_index = 0.0
        self.prev_price_index = 0.0
        self.inflation_streak = 0
        self.anti_inflation_policy_enabled = False
        self.anti_inflation_policy_recommended = False
        self.auto_anti_inflation_policy = False
        self.reserves = defaultdict(float)   # commercial bank -> reserve balance
        self.total_reserves = 0.0
        self.sovereign_bonds_held = []
        self.cumulative_seigniorage_remitted = 0.0
        self._last_policy_turn = -1

    def set_anti_inflation_policy(self, enabled: bool):
        """Enable or disable national anti-inflation monetary tightening."""
        self.anti_inflation_policy_enabled = bool(enabled)
        if self.anti_inflation_policy_enabled:
            self.anti_inflation_policy_recommended = False
        else:
            self.policy_rate = 0.005
            self.ccyb = 0.0
            self.iorb_rate = 0.00375

    def accept_reserves(self, commercial_bank, amount: float) -> float:
        """Park excess commercial bank capital in CB reserves (100% double-entry conserved)."""
        amt = max(0.0, min(float(amount), max(0.0, float(commercial_bank.capital))))
        if amt <= 0.0:
            return 0.0
        commercial_bank.capital -= amt
        commercial_bank.cb_reserves = float(getattr(commercial_bank, 'cb_reserves', 0.0) or 0.0) + amt
        self.reserves[commercial_bank] = float(self.reserves.get(commercial_bank, 0.0)) + amt
        self.total_reserves += amt
        return amt

    def release_reserves(self, commercial_bank, amount: float) -> float:
        """Release commercial bank reserves back to bank capital (100% double-entry conserved)."""
        held = float(getattr(commercial_bank, 'cb_reserves', 0.0) or 0.0)
        amt = max(0.0, min(float(amount), held))
        if amt <= 0.0:
            return 0.0
        commercial_bank.cb_reserves = held - amt
        commercial_bank.capital += amt
        self.reserves[commercial_bank] = max(0.0, float(self.reserves.get(commercial_bank, 0.0)) - amt)
        self.total_reserves = max(0.0, self.total_reserves - amt)
        return amt

    def update_policy(self, tiles, turn: int | None = None):
        """Compute nation-wide CPI across settled tiles and update national monetary policy."""
        if turn is not None and self._last_policy_turn == turn:
            return
        if turn is not None:
            self._last_policy_turn = turn
        from goods import Goods
        weighted_sum = 0.0
        total_weight = 0.0
        food_wsum = 0.0
        for tile in tiles or ():
            if getattr(tile, 'wilderness', False) or getattr(tile, 'is_ocean', False):
                continue
            recipes = getattr(tile, 'recipes', None)
            if not isinstance(recipes, dict):
                continue
            px = []
            for g in (Goods.food, Goods.wood, Goods.furniture):
                p = float(recipes.get(g, {}).get('price', 0.0) or 0.0)
                if p > 0.0:
                    px.append(p)
            if not px:
                continue
            w = max(1.0, float(len(getattr(tile, 'agents', ()) or ())))
            weighted_sum += (sum(px) / len(px)) * w
            food_wsum += float(recipes.get(Goods.food, {}).get('price', 1.0) or 1.0) * w
            total_weight += w
        if total_weight <= 0.0:
            return
        price_index = weighted_sum / total_weight
        food_scale = max(1e-4, food_wsum / total_weight)
        if self.base_price_index <= 0.0:
            self.base_price_index = price_index
        prev_p = float(self.prev_price_index or 0.0)
        infl = 0.0
        cum_infl = 0.0
        if prev_p > 0.0:
            infl = max(-0.10, min(0.25, (price_index - prev_p) / prev_p))
            cum_ratio = price_index / max(0.01, float(self.base_price_index))
            cum_infl = max(0.0, cum_ratio - 1.25)
            self.inflation_streak = (self.inflation_streak + 1) if infl > 0.03 else 0
            triggered = (cum_ratio >= 1.35) or (self.inflation_streak >= 3)
            if triggered and not self.anti_inflation_policy_enabled:
                if self.auto_anti_inflation_policy:
                    self.anti_inflation_policy_enabled = True
                    self.anti_inflation_policy_recommended = False
                else:
                    self.anti_inflation_policy_recommended = True
        self.prev_price_index = price_index
        if self.anti_inflation_policy_enabled:
            if prev_p > 0.0:
                self.policy_rate = max(0.002, min(0.08, 0.005 + 0.25 * max(0.0, infl - 0.01) + 0.02 * cum_infl))
                self.ccyb = max(0.0, min(0.18, max(0.0, infl - 0.01) * 1.5 + 0.05 * cum_infl))
                self.iorb_rate = self.policy_rate * 0.75
        else:
            self.policy_rate = 0.005
            self.ccyb = 0.0
            self.iorb_rate = 0.00375
        # Statutory CB surplus cap: remit excess CB capital above 25k * food_scale to treasury
        surplus_cap = 25000.0 * food_scale
        treasury = getattr(self.gov, 'agent', None)
        if self.capital > surplus_cap and treasury is not None:
            remit = self.capital - surplus_cap
            self.capital -= remit
            treasury.cash += remit
            self.cumulative_seigniorage_remitted += remit

    def redenominate(self, nation_tiles, *, all_tiles=None, nation=None,
                     currencies=None, factor: float | None = None, turn: int = 0) -> dict:
        """Atomically redenominate this nation's currency by *factor* (default 1000:1).

        Renames the currency using authentic historical reform names, rescales
        all domestic balances, loans, deposits, prices, wages, foreign wallets,
        foreign reserves, and FX mid-rates so real purchasing power and cross-
        border parity remain 100% invariant.
        """
        f = float(factor if factor is not None else self.redenomination_factor)
        if f <= 1.0:
            raise ValueError(f"Redenomination factor must be > 1.0, got {f}")
        old_cur = self.currency
        new_cur = next_currency_name(self.base_currency, self.redenomination_count)
        self.redenomination_count += 1
        self.currency = new_cur

        world_tiles = list(all_tiles) if all_tiles is not None else list(nation_tiles)
        dom_tiles = [t for t in nation_tiles if getattr(t, 'home_currency', None) == old_cur]
        seen_banks = set()
        seen_loans = set()
        seen_agents = set()
        seen_govs = set()
        seen_charities = set()

        for tile in dom_tiles:
            tile.home_currency = new_cur
            for attr in ('cost_of_living', 'food_price', 'all_goods_price'):
                if hasattr(tile, attr) and getattr(tile, attr) is not None:
                    setattr(tile, attr, float(getattr(tile, attr)) / f)
            for rec in (getattr(tile, 'recipes', None) or {}).values():
                if isinstance(rec, dict) and 'price' in rec:
                    rec['price'] = float(rec['price']) / f
            if isinstance(getattr(tile, '_price_ref', None), dict):
                for g, v in list(tile._price_ref.items()):
                    tile._price_ref[g] = float(v) / f

            for a in list(getattr(tile, 'agents', ()) or ()):
                if id(a) in seen_agents:
                    continue
                seen_agents.add(id(a))
                a.cash = float(getattr(a, 'cash', 0.0)) / f
                if hasattr(a, 'remainingCash'):
                    a.remainingCash = float(getattr(a, 'remainingCash', 0.0)) / f
                if hasattr(a, 'wage'):
                    a.wage = float(getattr(a, 'wage', 0.0)) / f
                if getattr(a, 'home_currency', None) == old_cur:
                    a.home_currency = new_cur
                for loan in getattr(a, 'loans', ()) or ():
                    if id(loan) not in seen_loans:
                        seen_loans.add(id(loan))
                        loan.principle = float(loan.principle) / f
                        loan.principle_paid = float(loan.principle_paid) / f
                        loan.interest_paid = float(loan.interest_paid) / f

            bank = getattr(tile, 'bank', None)
            if bank is not None and id(bank) not in seen_banks:
                seen_banks.add(id(bank))
                for attr in ('capital', 'cb_reserves', 'total_deposits', 'total_liabilities',
                             'fx_pool', 'turn_loan_interest', 'base_price_index',
                             'prev_price_index', 'total_dividends_paid', 'total_interest_earned',
                             'total_deposit_interest_paid'):
                    if hasattr(bank, attr) and getattr(bank, attr) is not None:
                        setattr(bank, attr, float(getattr(bank, attr)) / f)
                for dep_a, bal in list(getattr(bank, 'deposits', {}).items()):
                    bank.deposits[dep_a] = float(bal) / f
                for loan in getattr(bank, 'loans', ()) or ():
                    if id(loan) not in seen_loans:
                        seen_loans.add(id(loan))
                        loan.principle = float(loan.principle) / f
                        loan.principle_paid = float(loan.principle_paid) / f
                        loan.interest_paid = float(loan.interest_paid) / f

            gov = getattr(tile, 'gov', None)
            if gov is not None and id(gov) not in seen_govs:
                seen_govs.add(id(gov))
                gov.currency = new_cur
                ga = getattr(gov, 'agent', None)
                if ga is not None and id(ga) not in seen_agents:
                    seen_agents.add(id(ga))
                    ga.cash = float(getattr(ga, 'cash', 0.0)) / f

            ch = getattr(tile, 'charity', None)
            if ch is not None and id(ch) not in seen_charities:
                seen_charities.add(id(ch))
                ca = getattr(ch, 'agent', None)
                if ca is not None and id(ca) not in seen_agents:
                    seen_agents.add(id(ca))
                    ca.cash = float(getattr(ca, 'cash', 0.0)) / f

        # Rescale foreign wallets, foreign reserves, and FX desk quotes across ALL tiles.
        seen_all_banks = set()
        for tile in world_tiles:
            for a in getattr(tile, 'agents', ()) or ():
                w = getattr(a, 'wallets', None)
                if w is not None and old_cur in w:
                    val = float(w.pop(old_cur)) / f
                    if val != 0.0:
                        w[new_cur] = float(w.get(new_cur, 0.0)) + val
            b = getattr(tile, 'bank', None)
            if b is not None and id(b) not in seen_all_banks:
                seen_all_banks.add(id(b))
                fr = getattr(b, 'foreign_reserves', None)
                if fr is not None and old_cur in fr:
                    val = float(fr.pop(old_cur)) / f
                    if val != 0.0:
                        fr[new_cur] = float(fr.get(new_cur, 0.0)) + val
            for desk in (getattr(tile, 'forex_desks', None) or {}).values():
                if getattr(desk, 'home', None) == old_cur:
                    desk.home = new_cur
                    desk.mid = float(desk.mid) / f
                elif getattr(desk, 'other', None) == old_cur:
                    desk.other = new_cur
                    desk.mid = float(desk.mid) * f

        self.capital /= f
        self.total_reserves /= f
        for bk, rv in list(self.reserves.items()):
            self.reserves[bk] = float(rv) / f
        self.base_price_index /= f
        self.prev_price_index /= f
        self.cumulative_seigniorage_remitted /= f
        if nation is not None:
            nation.currency = new_cur
            if getattr(nation, 'government', None) is not None:
                nation.government.currency = new_cur
        if currencies is not None:
            for idx, cur in enumerate(currencies):
                if cur == old_cur:
                    currencies[idx] = new_cur

        event = {
            "turn": int(turn),
            "old_currency": old_cur,
            "new_currency": new_cur,
            "factor": f,
            "redenomination_count": self.redenomination_count,
        }
        self.redenomination_log.append(event)
        return event
