"""
province.py — shared institutions for the v3 province model.

A Province owns ONE bundle of institutions (bank / government / charity) that
is shared by all its tiles.  Each Region keeps its own per-tile economy
(production, prices, local auction) but forwards ``region.bank / .gov /
.charity`` to the owning province's bundle — preserving the ~40 existing
read sites across region.py, world_trade.py, forex.py, econsim_live.py and
the viewers.

Millstone D keeps behavior byte-identical: every Region still gets its own
bundle (one tile : one bundle) and ``Region.step()`` runs the institutional
helpers in the exact same order as today.  Milestone E then lets several
Regions point at ONE shared bundle and moves the institutional steps to run
once per province per turn.
"""

from __future__ import annotations
from treasury_composition import traced_membership_mutation

import government as govmod
import econsim_trade_money as _tm
from charity import Charity


class InstitutionBundle:
    """Holder for one tile's (later: one province's) bank / gov / charity.

    During construction the tile creates the bundle, then Region's
    ``bank`` / ``gov`` / ``charity`` properties forward to it.  A Province
    owns exactly one bundle and shares it across its tiles.
    """

    def __init__(self, name: str, recipes, t: int = 0,
                 initial_cash: float = 200.0, wilderness: bool = False,
                 gov=None, charity=None, bank=None, central_bank=None):
        # Government (None on unclaimed wilderness — no institutions).
        if wilderness:
            self.gov = None
            self.bank = None
            self.charity = None
        else:
            if gov is not None:
                self.gov = gov
            else:
                self.gov = govmod.Government(name, t, initial_cash=initial_cash)
                self.gov.agent.is_government = True
            self.bank = bank if bank is not None else _tm.Bank(gov=self.gov, central_bank=central_bank)
            self.charity = charity if charity is not None else Charity(name, recipes)


# Backwards-compatible factory: one bundle per Region (legacy 1:1).
def make_bundle(name, recipes, t=0, initial_cash=200.0, wilderness=False, central_bank=None):
    return InstitutionBundle(name, recipes, t=t,
                             initial_cash=initial_cash,
                             wilderness=wilderness,
                             central_bank=central_bank)


class Province:
    """A sub-national territory sharing ONE institution bundle.

    Tiles keep their own economy (production, prices, local auction); the
    province's tiles all point at the SAME ``InstitutionBundle`` so bank /
    government / charity are shared.  ``Province.step`` runs the once-per-
    province institutional flows (charity donations, deposit interest) across
    all member tiles; per-tile economy runs via ``Region.step_economy``.
    """

    def __init__(self, name, nation, t=0, recipes=None, institutions=None,
                 zero_capital=False):
        self.name = name
        self.nation = nation
        # Capacity is province data so frontier selection and future map
        # rules can share one policy instead of duplicating a hidden limit.
        self.max_tiles = 5
        self.tiles: list = []
        self.food_shipments: list[dict] = []
        if recipes is None:
            import econsim_states
            recipes = econsim_states.recipes
        if institutions is not None:
            # Adopt a caller-supplied bundle (join-at-claim: the host
            # province's existing shared bundle — no new bank/gov/charity is
            # ever created, so no phantom capital is minted).
            self.institutions = institutions
        else:
            # Own the shared bundle.  Tiles are CONSTRUCTED with this bundle
            # (Region.__init__ institutions=...), so no per-tile bank/government/
            # charity with countable capital is ever abandoned — a tile that
            # re-points to a new bundle would leave its old bank's $2000 capital
            # and $200 gov cash un-counted (a guaranteed SUPPLY SHIFT).
            initial_cash = 0.0 if zero_capital else 200.0
            cb = getattr(nation, 'central_bank', None)
            self.institutions = make_bundle(name, recipes, t=t,
                                            initial_cash=initial_cash,
                                            central_bank=cb)
            if zero_capital:
                # Frontier founding: the fresh bank starts with NO share
                # capital (0 mint) — the settlers' founding charter below
                # pools a small share of their de-cashed wealth into it.
                self.institutions.bank.capital = 0.0
        self.currency = getattr(nation, 'currency', None)

    @property
    def bank(self):
        return self.institutions.bank

    @property
    def gov(self):
        return self.institutions.gov

    @property
    def charity(self):
        return self.institutions.charity

    @traced_membership_mutation
    def add_tile(self, region, *, own_bank: bool = False):
        """Adopt *region*, wiring it to this province's gov & charity.

        When ``own_bank=True`` and this province already has a seat tile,
        *region* receives its own tile-level commercial ``Bank`` linked to the
        nation's ``CentralBank`` while sharing the province's gov & charity.
        """
        if own_bank and self.tiles and region not in self.tiles:
            cb = getattr(self.nation, 'central_bank', None)
            tile_bank = _tm.Bank(gov=self.gov, central_bank=cb)
            region._institutions = InstitutionBundle(
                region.name, getattr(region, 'recipes', None),
                gov=self.gov, charity=self.charity, bank=tile_bank, central_bank=cb)
            for a in getattr(region, 'agents', ()):
                a._bank_ref = tile_bank
        else:
            region._institutions = self.institutions
        region.province = self
        if region not in self.tiles:
            self.tiles.append(region)

    def all_agents(self):
        out = []
        for r in self.tiles:
            out.extend(r.agents)
        return out

    def step(self, t, gameplay_flags=None):
        """Run one province turn.

        Order mirrors the legacy per-tile cadence but runs the SHARED
        institutionals once across all member agents:
          1. charity collects donations (before trade, so it has cash),
          2. each tile's per-tile economy (labour/produce/trade/tax/live) —
             the province guards in Region.step_economy skip the shared
             institutionals that would otherwise double-run per tile,
          3. bank pays deposit interest once,
          4. charity distributes food once,
          5. government seals its income once.
        """
        all_agents = self.all_agents()
        bank = self.bank
        charity = self.charity
        gov = self.gov
        from economy.actor_accounts import begin_turn
        for region in self.tiles:
            region._last_turn = t
            begin_turn(region, t)
        from food_logistics import deliver_province_food, dispatch_province_food
        from world_config import FULL_GAMEPLAY_FLAGS
        flags = FULL_GAMEPLAY_FLAGS if gameplay_flags is None else gameplay_flags
        if (flags.national_food_logistics and flags.food_relief
                and getattr(self, '_food_relief_prepared_turn', None) != t):
            deliver_province_food(self, t)
            dispatch_province_food(self, t)
        if charity is not None and bank is not None:
            for a in all_agents:
                a.clear_wealth_cache()
            charity.collect_donations(t, all_agents, bank, regions=self.tiles)
        for r in self.tiles:
            r.step_economy(t, gameplay_flags=gameplay_flags)
        cb = getattr(self.nation, 'central_bank', None)
        if cb is not None:
            cb.update_policy(getattr(self.nation, 'tiles', self.tiles), turn=t)
        seen_banks = set()
        for r in self.tiles:
            rb = getattr(r, 'bank', None)
            if rb is None or id(rb) in seen_banks:
                continue
            seen_banks.add(id(rb))
            bank_agents = all_agents if rb is bank and all(getattr(t2, 'bank', None) is bank for t2 in self.tiles) else list(r.agents)
            rb.PayDepositInterest(bank_agents, trace_region=r)
        # Each district distributes its share before its own meals/mortality.
        if gov is not None:
            income_snapshot = gov.seal_income(t)
            from government import trace_income_snapshot
            member_tiles = [region.name for region in self.tiles]
            for region in self.tiles:
                trace_income_snapshot(
                    gov, region, income_snapshot, t, scope='shared_province',
                    member_tiles=member_tiles)
        from economy.actor_accounts import seal_turn
        for region in self.tiles:
            region._audit_cash(t, 'province_settlement_done')
            seal_turn(region, t, event_regions=self.tiles)


def partition_contiguous(cells, layout, nparts, rng=None):
    """Split a contiguous set of even-r offset (row, col) cells into
    *nparts* contiguous subclusters with BALANCED sizes.

    The first two seeds are the FARTHEST pair (most separated cells), so a
    compact cluster splits into two halves ([2,2] for size 4, [2,3] for size
    5) instead of the old greedy [3,1] / [3,1,1] lopsided splits.  Additional
    seeds (nparts > 2) are chosen greedily by max-min distance from the seeds.
    Parts grow by BFS from their seeds: a cell adjacent to a part is assigned
    to the part with the FEWEST members (guarantees contiguity + balance).

    *cells*: list of (row, col).  *layout*: {name: (q, r)} axial map (hexmap).
    Returns a list of lists of (row, col).  When *nparts* == 1 (or the cluster
    is too small to split), returns the whole cluster as one part.
    """
    import random as _random
    rng = rng if rng is not None else _random
    cells = list(cells)
    if nparts <= 1 or len(cells) < nparts:
        return [cells]
    from hexmap import offset_to_axial, hex_distance, axial_to_offset  # noqa
    # Seed the first two parts with the FARTHEST pair (most separated cells).
    best_pair, best_d = None, -1.0
    for i in range(len(cells)):
        for j in range(i + 1, len(cells)):
            d = _offset_dist(cells[i], cells[j])
            if d > best_d:
                best_d = d
                best_pair = (cells[i], cells[j])
    seeds = [best_pair[0], best_pair[1]]
    # Additional seeds (nparts > 2): greedy max-min-distance from the seeds.
    while len(seeds) < nparts and len(seeds) < len(cells):
        best = None
        best_d = -1
        for c in cells:
            if c in seeds:
                continue
            d = min(_offset_dist(c, s) for s in seeds)
            if d > best_d:
                best_d = d
                best = c
        if best is not None:
            seeds.append(best)
        else:
            break
    # Balanced BFS growth: ROUND-ROBIN over parts, always growing the next
    # part in turn with its nearest ADJACENT (distance 1) unassigned cell —
    # guaranteed contiguity AND balance ([2,2] for size 4, [2,3] for size 5).
    # Fall back to nearest-distance when a part has no adjacent frontier
    # (never happens for these connected clusters).
    parts = [[s] for s in seeds]
    remaining = set(cells) - set(seeds)
    ri = 0
    while remaining:
        pi = ri % len(parts)
        part = parts[pi]
        best_cell = None
        for c in list(remaining):
            if min(_offset_dist(c, m) for m in part) == 1:
                best_cell = c
                break
        if best_cell is None:
            best_cell = min(remaining,
                            key=lambda c: min(_offset_dist(c, m) for m in part))
        if best_cell is None:
            break
        parts[pi].append(best_cell)
        remaining.remove(best_cell)
        ri += 1
    return parts


def _offset_dist(a, b):
    """Even-r offset (row,col) distance approximated by axial hex distance."""
    from hexmap import offset_to_axial, hex_distance
    qa, ra = offset_to_axial(a[1], a[0])
    qb, rb = offset_to_axial(b[1], b[0])
    return hex_distance((qa, ra), (qb, rb))


def partition_contiguous_graph(nodes, neighbors_func, nparts: int, rng=None, pos_func=None):
    """Split a contiguous set of arbitrary graph *nodes* into *nparts* contiguous subclusters
    with balanced sizes using shortest-path BFS graph distances.

    *nodes*: list of node objects (or IDs).
    *neighbors_func*: callable(node) -> iterable of neighbor nodes.
    *pos_func*: optional callable(node) -> (x, y) for Euclidean tie-breaking.
    """
    import random as _random
    rng = rng if rng is not None else _random
    node_list = list(nodes)
    if nparts <= 1 or len(node_list) < nparts:
        return [node_list]

    node_set = set(node_list)
    node_order = {node: index for index, node in enumerate(node_list)}
    # Compute all-pairs shortest path BFS within node_set
    from collections import deque
    dist_map = {}
    for src in node_list:
        dist_map[src] = {src: 0}
        q = deque([src])
        while q:
            curr = q.popleft()
            d = dist_map[src][curr]
            for nbr in neighbors_func(curr):
                if nbr in node_set and nbr not in dist_map[src]:
                    dist_map[src][nbr] = d + 1
                    q.append(nbr)

    def get_d(u, v):
        d = dist_map.get(u, {}).get(v, 9999)
        if d >= 9999 and pos_func is not None:
            p1 = pos_func(u)
            p2 = pos_func(v)
            return 100.0 + ((p1[0] - p2[0])**2 + (p1[1] - p2[1])**2)**0.5
        return d

    # 1. Farthest pair for the first two seeds
    best_pair, best_d = None, -1.0
    for i in range(len(node_list)):
        for j in range(i + 1, len(node_list)):
            d = get_d(node_list[i], node_list[j])
            if d > best_d:
                best_d = d
                best_pair = (node_list[i], node_list[j])

    if best_pair is None:
        return [node_list]

    seeds = [best_pair[0], best_pair[1]]
    # 2. Additional seeds (nparts > 2): greedy max-min distance from seeds
    while len(seeds) < nparts and len(seeds) < len(node_list):
        best_cand = None
        best_min_d = -1
        for cand in node_list:
            if cand in seeds:
                continue
            d = min(get_d(cand, s) for s in seeds)
            if d > best_min_d:
                best_min_d = d
                best_cand = cand
        if best_cand is not None:
            seeds.append(best_cand)
        else:
            break

    # 3. Balanced BFS growth: round-robin over parts, assigning adjacent unassigned nodes
    parts = [[s] for s in seeds]
    remaining = set(node_list) - set(seeds)
    ri = 0
    while remaining:
        pi = ri % len(parts)
        part = parts[pi]
        part_set = set(part)
        # Find remaining nodes adjacent to this part
        adjacent_cands = []
        for cand in remaining:
            nbrs = neighbors_func(cand)
            if any(nbr in part_set for nbr in nbrs):
                adjacent_cands.append(cand)

        if adjacent_cands:
            best_cell = min(adjacent_cands, key=lambda c: (min(get_d(c, m) for m in part), node_order[c]))
        else:
            # Fallback to closest remaining node
            best_cell = min(remaining, key=lambda c: (min(get_d(c, m) for m in part), node_order[c]))

        parts[pi].append(best_cell)
        remaining.remove(best_cell)
        ri += 1

    return parts
