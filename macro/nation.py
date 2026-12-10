"""
Nation — sovereign wrapper around a Government for the Call of Capital tile game (M0).

A Nation owns one sovereign Government and a list of tiles (Region objects).
It is deliberately dependency-light: it imports `government` and `region` (for
type annotations) but does NOT start a simulation or touch module-level sim
state at import time.  Only creating a Nation registers its Government with
`econsim_states.governments` (so `find_government_for_agent` resolves).

Currency seam (future phase): `Nation.currency` is the authoritative field.
`add_tile` sets `region.home_currency = nation.currency` at claim time so all
tiles of a nation share one currency.  A later `set_currency()` hook re-points
tile currencies + rebuilds FX desks; `forex.audit_currency_total` already
iterates arbitrary currency names, so a switch is audit-safe by construction.

M0 scope:
  - Nation init over 1..N Regions; gov.regions populated;
    legitimacy baseline 0.6; importable without running a sim.
  - add_tile / remove_tile
  - treasury() accessor
  - claim_tile / transfer_tile (single-call citizen reparenting)  [M0.4]
"""

from __future__ import annotations
from treasury_composition import traced_membership_mutation

import econsim_states
from government import Government


DEFAULT_LEGITIMACY = 0.6


class Nation:
    """One sovereign state owning 0..N tiles (Regions).

    Attributes
    ----------
    name : str
        Nation identifier.  Also the default currency name.
    government : Government
        The sovereign government of this nation.  Its ``regions`` list is
        populated by ``add_tile``.
    tiles : list[Region]
        Tiles (Region objects) currently under this nation's control.
    legitimacy : float
        0..1 consent metric; baseline 0.6 (per priority_tasks.md M0.1).
    regime_type : str
        e.g. 'autocracy' | 'democracy' | 'theocracy'.  Default 'autocracy'.
    currency : str
        Authoritative currency name for all tiles.
    claims : dict[str, float]
        Claimant nation name -> claim strength (M0.4).  This nation's own
        entry reflects its ownership; foreign entries are pending/invasive.
    """

    def __init__(self, name: str, currency: str | None = None,
                 regime_type: str = 'autocracy',
                 legitimacy: float = DEFAULT_LEGITIMACY,
                 initial_cash: float = 0.0,
                 t: int = 0,
                 register: bool = True):
        self.name = name
        self.currency = currency if currency is not None else name
        self.regime_type = regime_type
        self.legitimacy = float(
            max(0.0, min(1.0, legitimacy if legitimacy is not None
                         else DEFAULT_LEGITIMACY)))
        self.tiles: list = []
        self.provinces: list = []   # v3 province model (shared institutions)
        # Data-driven names used when a frontier claim founds a province.
        # Keeping this on the nation makes the naming policy available to the
        # native runtime instead of leaving it as Python module-only state.
        from world_names import GLOBAL_NATION_DATA, get_family_occupation_weight
        self.frontier_province_names = GLOBAL_NATION_DATA.get(name, {})
        # Cultural/institutional parental occupation stickiness (default 0.50,
        # country-calibrated, modifiable by government propaganda & transport tech).
        self.family_occupation_weight: float = get_family_occupation_weight(name)
        self.propaganda_occupation_mod: float = 0.0   # <0 modernizing/mobile, >0 traditionalist
        self.transport_mobility_mod: float = 0.0      # <0 as roads/canals/railroads expand mobility
        self.claims: dict = {name: 1.0}
        # ---- M3 regime state (population-driven consent / ruling faction) ----
        # ruling_faction: name of the faction currently holding power (None =
        # no faction in power).  opposition: list of faction names that were
        # deposed and continue as opposition (M3.6 engine-only UI seam).
        self.ruling_faction = None
        self.opposition: list = []
        self._incumbent_faction = None   # incumbent for betrayal memory (M3.3)
        self.regime_log: list = []       # per-turn regime events (state archive)
        self.claim_log: list = []        # per-turn wilderness claim events
        self.intents: list = []          # queued / pending strategic intents
        self.construction_projects: list = []  # active construction projects
        self.military_units: list = []   # active military units
        self.ai = None                   # NationPolicyAI instance if AI-controlled
        # Phase 2: Labor & Competition legislation state
        self.ten_hour_act = False
        self.max_workday_hours = 16.0
        self.factory_safety_act = False
        self.truck_act_enacted = False
        self.antitrust_hhi_threshold = 3500.0
        # National Parliament & persistent Shadow Eminence (lazy-initialized)
        self.parliament = None
        self.shadow_eminence = None

        # One sovereign Government per Nation.  The Government class already
        # owns `regions` + `citizen_ids`; add_tile wires them.
        self.government = Government(name, t, initial_cash=initial_cash)
        # Give the government a stable currency pointer too (same seam).
        self.government.currency = self.currency
        # One National Central Bank per Nation (governs policy rate, CCyB,
        # commercial bank reserves, and statutory seigniorage).
        from economy.central_bank import CentralBank
        self.central_bank = CentralBank(name=name, currency=self.currency, gov=self.government)

        if register:
            econsim_states.governments.append(self.government)

    def effective_family_occupation_weight(self, region=None) -> float:
        """Compute effective parental occupation weight in [0.05, 0.90].

        Combines country baseline family-centricity with government propaganda
        modifiers, explicit transport mobility modifiers, and unlocked
        transportation technologies.
        """
        w = float(getattr(self, 'family_occupation_weight', 0.50))
        w += float(getattr(self, 'propaganda_occupation_mod', 0.0))
        w += float(getattr(self, 'transport_mobility_mod', 0.0))
        if region is not None:
            w += float(getattr(region, 'propaganda_occupation_mod', 0.0))
        techs = getattr(self, 'unlocked_techs', None)
        if techs:
            if 'paved_roads' in techs or 'turnpikes' in techs:
                w -= 0.04
            if 'canals' in techs:
                w -= 0.05
            if 'railroads' in techs:
                w -= 0.08
            if 'steam_transport' in techs or 'automobiles' in techs:
                w -= 0.08
        return max(0.05, min(0.90, w))

    # ------------------------------------------------------------------
    # Tile membership
    # ------------------------------------------------------------------

    @traced_membership_mutation
    def add_tile(self, region) -> None:
        """Take sovereignty of *region*.

        Wires:
          1. region.owner_nation -> self
          2. region.home_currency = self.currency  (nation-shared currency seam)
          3. region.gov registered into this nation's government.regions
          4. every non-gov agent of the region re-registered as a citizen
        """
        region.owner_nation = self
        region.home_currency = self.currency
        # Sync the government's currency pointer (kept in lockstep).
        self.government.currency = self.currency
        self.government.agent.home_currency = self.currency
        # The seated local government is skipped by citizen registration below,
        # but its hand cash has the same denomination as every other tile wallet.
        # Leaving its construction-time tile name here makes later frontier
        # payments debit national cash while crediting a fictitious currency.
        local_government = getattr(region, 'gov', None)
        if local_government is not None:
            local_government.currency = self.currency
            local_government.agent.home_currency = self.currency
        # Record the owning nation's claim on the tile (strength 1.0).
        claims = self._claims_of(region)
        claims[self.name] = 1.0
        if region not in self.tiles:
            self.tiles.append(region)
        if region not in self.government.regions:
            self.government.regions.append(region)
        for agent in list(getattr(region, 'agents', [])):
            if agent is getattr(region.gov, 'agent', None):
                continue
            self.government._add_citizen(agent)
            agent.region = region.name
            agent.home_currency = self.currency
            # v3: seed the persistent homeland once at claim time (the
            # tile is the birth homeland for founders).  NEVER updated on
            # later moves - only citizenship changes; the claim rule
            # counts stable origin_nation so it stays meaningful.
            if getattr(agent, 'origin_nation', None) is None:
                agent.origin_nation = self.name

    @traced_membership_mutation
    def remove_tile(self, region) -> bool:
        """Release sovereignty over *region* without transferring it.

        Removes region from tiles + gov.regions.  Citizen re-registration is
        the caller's responsibility (transfer uses _reparent_tile; removal is
        for eviction-style flows that later migrate the population).
        Returns True if the tile was owned.
        """
        if region not in self.tiles:
            return False
        self.tiles = [r for r in self.tiles if r is not region]
        if region in self.government.regions:
            self.government.regions = [
                r for r in self.government.regions if r is not region]
        if getattr(region, 'owner_nation', None) is self:
            region.owner_nation = None
        return True

    def owned_tiles(self) -> list:
        """Alias returning the territory list (map code reads this)."""
        return list(self.tiles)

    # ------------------------------------------------------------------
    # Treasury
    # ------------------------------------------------------------------

    def _treasury_entities(self):
        """Unique live government and bank objects backing treasury reports."""
        governments = []
        seen_governments = set()
        banks = []
        seen_banks = set()

        def add_bank(bank):
            if bank is not None and id(bank) not in seen_banks:
                seen_banks.add(id(bank))
                banks.append(bank)

        def add_government(government, tier):
            if government is None or id(government) in seen_governments:
                return
            seen_governments.add(id(government))
            governments.append((government, tier))
            add_bank(getattr(government, '_bank_ref', None))
            add_bank(getattr(government.agent, '_bank_ref', None))

        add_government(self.government, 'sovereign')
        # Provincial references precede municipal aliases, so a shared
        # government is classified at its highest tier.
        for region in self.tiles:
            province = getattr(region, 'province', None)
            if province is not None:
                add_government(getattr(province, 'gov', None), 'provincial')
                add_bank(getattr(province, 'bank', None))
        for region in self.tiles:
            add_government(getattr(region, 'gov', None), 'municipal')
            add_bank(getattr(region, 'bank', None))
        return governments, banks

    def treasury(self) -> dict:
        """Nation-level treasury snapshot across all tiles.

        Count each sovereign/provincial/municipal government and bank deposit
        account once, even when several tiles share their institutions.
        Values retain the model's existing unconverted currency semantics.
        Deposit bank-reference indices are local to this report.
        """
        governments, banks = self._treasury_entities()

        accounts = []
        for government, tier in governments:
            deposit_accounts = []
            for index, bank in enumerate(banks):
                balance = bank.deposits.get(government.agent, 0.0)
                if balance:
                    bank_gov = getattr(bank, 'gov', None)
                    deposit_accounts.append({
                        'bank_reference_index': index,
                        'bank_government': getattr(bank_gov, 'name', None),
                        'balance': float(balance)})
            accounts.append({
                'government_id': getattr(government.agent, 'id', government.name),
                'government': government.name, 'tier': tier,
                'cash': float(government.agent.cash),
                'deposits': sum(row['balance'] for row in deposit_accounts),
                'deposit_accounts': deposit_accounts,
                'food': int(getattr(government, 'food_inventory', 0))})

        sovereign_cash = sum(row['cash'] for row in accounts if row['tier'] == 'sovereign')
        provincial_cash = sum(row['cash'] for row in accounts if row['tier'] == 'provincial')
        municipal_cash = sum(row['cash'] for row in accounts if row['tier'] == 'municipal')
        cash = sovereign_cash + provincial_cash + municipal_cash
        deposits = sum(row['deposits'] for row in accounts)
        food = sum(row['food'] for row in accounts)

        return {
            'name': self.name,
            'currency': self.currency,
            'sovereign_cash': sovereign_cash,
            'provincial_cash': provincial_cash,
            'municipal_cash': municipal_cash,
            'cash': cash,
            'deposits': deposits,
            'food': food,
            'total': cash + deposits,
            'accounts': accounts,
        }

    # ------------------------------------------------------------------
    # Ownership / claims  (M0.4 seam)
    # ------------------------------------------------------------------

    @staticmethod
    def _claims_of(region) -> dict:
        """Returns the region's claims dict, lazily creating it if absent.

        Region does not own a ``claims`` attribute until M0.4 touches
        Region.__init__; this helper keeps Nation working on plain Regions
        in the meantime.
        """
        claims = getattr(region, 'claims', None)
        if claims is None:
            claims = {}
            region.claims = claims
        return claims

    def claim_tile(self, region, strength: float = 1.0) -> None:
        """Record a claim on *region*; owning-nation claims adjust strength."""
        claims = self._claims_of(region)
        claims[self.name] = max(claims.get(self.name, 0.0), strength)
        if getattr(region, 'owner_nation', None) is self:
            region.owner_nation = self
            claims[self.name] = 1.0

    def transfer_tile(self, region, new_nation) -> bool:
        """Transfer sovereignty of *region* to *new_nation*.

        Single-call citizen reparenting: resolves every agent in the tile to
        the new nation's government (the seam M4 annexation / eviction reuse).
        Money and goods never move — only jurisdiction does.
        Returns True on success.
        """
        old_gov = self.government
        new_gov = new_nation.government
        self._reparent_tile(region, old_gov, new_gov, new_nation)
        return True

    @traced_membership_mutation
    def _reparent_tile(self, region, old_gov, new_gov, new_nation) -> None:
        """Migrate *region* from old_gov to new_gov jurisdiction.

        Moves tiles membership, gov.regions membership, owner_nation,
        home_currency, and all agent citizenship in one call.
        """
        # 1. Territory lists
        if region in self.tiles:
            self.tiles = [r for r in self.tiles if r is not region]
        if region in old_gov.regions:
            old_gov.regions = [r for r in old_gov.regions if r is not region]
        # 2. Ownership pointer
        region.owner_nation = new_nation
        region.home_currency = new_nation.currency
        new_gov.currency = new_nation.currency
        # 3. Government membership
        if region not in new_gov.regions:
            new_gov.regions.append(region)
        if region not in new_nation.tiles:
            new_nation.tiles.append(region)
        # 4. Citizenship migration (every non-gov agent)
        for agent in list(getattr(region, 'agents', [])):
            if agent is getattr(region.gov, 'agent', None):
                continue
            old_gov.citizen_ids.discard(agent.id)
            new_gov._add_citizen(agent)
            agent.region = region.name
            agent.home_currency = new_nation.currency
        # 5. Claims bookkeeping: the new owner claims the tile at 1.0; the
        #    old nation's claim (if any) is left intact as a latent claim.
        claims = self._claims_of(region)
        claims[new_nation.name] = 1.0

    # ------------------------------------------------------------------
    # Strategic Intents / Commands
    # ------------------------------------------------------------------

    def submit_intent(self, intent, t: int = 0) -> None:
        """Submit a strategic Intent (e.g. BuildIntent) for this Nation."""
        intent.nation_name = self.name
        intent.submitted_turn = t
        if self.regime_type == 'democracy':
            intent.approval_delay = 1
            intent.status = 'pending_approval'
        else:
            intent.approval_delay = 0
            intent.status = 'approved'
        self.intents.append(intent)

    @property
    def intent_queue(self) -> list:
        """Alias for intents queue."""
        return self.intents

    # ------------------------------------------------------------------
    # National Parliament & Shadow Eminence
    # ------------------------------------------------------------------

    def ensure_parliament(self, seed: int | None = None,
                          use_preset_seat_ratios: bool = True):
        """Lazily attach a NationalParliament and persistent ShadowEminence."""
        from parliament import NationalParliament, ShadowEminence
        if self.shadow_eminence is None:
            self.shadow_eminence = ShadowEminence()
        if self.parliament is None:
            self.parliament = NationalParliament(
                self, shadow=self.shadow_eminence, seed=seed,
                use_preset_seat_ratios=use_preset_seat_ratios,
            )
        return self.parliament

    def notify_regime_change(self, new_regime: str, turn: int = 0) -> None:
        """Record regime turnover while keeping the player's Shadow Eminence intact."""
        old_regime = self.regime_type
        self.regime_type = new_regime
        if self.shadow_eminence is not None:
            self.shadow_eminence.on_regime_change(old_regime, new_regime, turn)

    # ------------------------------------------------------------------
    # Introspection
    # ------------------------------------------------------------------

    def __repr__(self):
        return (f"Nation({self.name}, tiles={len(self.tiles)}, "
                f"legitimacy={self.legitimacy:.2f}, cur={self.currency})")
