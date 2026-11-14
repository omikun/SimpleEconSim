"""Collect settled flows, actual company conditions and source-owned decisions."""
from collections import defaultdict
import time
from scripts.economic_inspector.catalog import Catalog, actor_view, sector
from scripts.economic_inspector.flows import Flows, money_event, food_event, company_accounts, resolve_nodes
from scripts.economic_inspector.snapshots import census
from scripts.economic_inspector.hooks import Hooks
from scripts.economic_inspector.food_capture import market_food, trace_food, install_charity
from scripts.economic_inspector.reconciliation import cash_bridge, debt_bridge, food_bridge
from scripts.economic_inspector.social_evidence import SocialEvidence
from scripts.economic_inspector.society import capture


def plain(value):
    if value is None or isinstance(value, (str, int, float, bool)):
        return value
    if isinstance(value, dict):
        return {str(k): plain(v) for k, v in value.items()}
    if isinstance(value, (list, tuple)):
        return [plain(v) for v in value]
    return {'type': type(value).__name__, 'id': getattr(value, 'id', None)}


class NationRecorder:
    def __init__(self, server, nation):
        self.server, self.nation = server, nation
        self.catalog = Catalog(server, nation)
        self.initial_people = {i for i in self.catalog.members if sector(self.catalog.actors[i]) == 'agents'}
        self.initial_tiles = {r.name for r in nation.tiles}
        self.initial = census(self.catalog, self.initial_people, self.initial_tiles)
        self.previous = self.initial
        self.companies, self.turns = {}, []
        self.social_turns, self.ancestry = {}, {}
        self.hooks = Hooks()
        self.begin()
        self.initial['society'], self.social_turns[0] = capture(self.catalog, self.social, {}, self.ancestry)

    def begin(self):
        self.catalog = Catalog(self.server, self.nation)
        self.money, self.food = Flows(), Flows()
        self.events, self.decisions, self.evidence = [], defaultdict(list), defaultdict(list)
        self.social = SocialEvidence()
        self.opening_firms = {i: actor_view(self.catalog.actors[i], self.catalog.locations[i], self.catalog)
                              for i in self.catalog.members if sector(self.catalog.actors[i]) == 'corporations'}
        self.hooks.observer_seconds = 0
        self.hooks.phases.clear()

    def install(self):
        from economy import actor_accounts, capitalist_planner
        import food_accounts, run_trace
        original_money, original_food, original_emit = actor_accounts.record, food_accounts.record, run_trace.emit
        original_plan = capitalist_planner.EliteCapitalistPlanner.plan_and_execute_elite
        def record_money(region, *args, **kwargs):
            event = original_money(region, *args, **kwargs)
            def observe():
                nodes=(self.catalog.node(event['payer_id'],region),self.catalog.node(event['recipient_id'],region))
                domestic=getattr(region,'owner_nation',None) is self.nation
                # Copy observer metadata; never modify the authoritative journal.
                self.events.append({**event,'observer_nodes':nodes,'observer_domestic':domestic,
                    'observer_included':domestic or event['payer_id'] in self.catalog.members or event['recipient_id'] in self.catalog.members})
                market_food(self.food, event, self.catalog, region)
            self.hooks.after(observe)
            return event
        def record_food(region, *args, **kwargs):
            row = original_food(region, *args, **kwargs)
            self.hooks.after(lambda: food_event(self.food, row, self.catalog, region))
            return row
        def emit(region, **kwargs):
            result = original_emit(region, **kwargs)
            if kwargs.get('kind'):
                self.hooks.after(lambda: self.social.observe(region, kwargs, self.catalog, plain))
            if kwargs.get('record_class') == 'transfer':
                self.hooks.after(lambda: trace_food(self.food, region, kwargs, self.catalog))
            if kwargs.get('record_class') == 'decision':
                subject = kwargs.get('subject') or {}
                ident = subject.get('id')
                if subject.get('type') == 'agent' and self.catalog.node(ident, region) == 'corporations':
                    self.hooks.after(lambda: self.evidence[ident].append(plain(kwargs)))
            return result
        def plan(planner, actor, region, turn):
            tracked = actor.is_corporation and getattr(region, 'owner_nation', None) is self.nation
            before = self.hooks.after(lambda: actor_view(actor, region, self.catalog)) if tracked else None
            result = original_plan(planner, actor, region, turn)
            if tracked:
                self.hooks.after(lambda: self.decisions[actor.id].append(dict(
                    action=(result or {}).get('action_taken') or 'no elite action',
                    result=plain(result), conditions=before,
                    after=actor_view(actor, region, self.catalog))))
            return result
        for original, wrapper in ((original_money, record_money), (original_food, record_food), (original_emit, emit)):
            self.hooks.aliases(original, wrapper)
        self.hooks.replace(capitalist_planner.EliteCapitalistPlanner, 'plan_and_execute_elite', plan)
        install_charity(self)
        for label in ('opening', 'production', 'society', 'health', 'closeout'):
            module = __import__('micro.region.' + label + '_phase', fromlist=['run'])
            self.hooks.timed(module, 'run', label)
        import sim_engine
        from sim_server import turn_pipeline
        self.hooks.timed(sim_engine, 'step_turn', 'world engine (inclusive)')
        self.hooks.timed(turn_pipeline, '_record_turn', 'history and publication')

    def finish(self, step_seconds, *, profiled=False):
        started = time.perf_counter()
        closing = Catalog(self.server, self.nation)
        snap = census(closing, self.initial_people, self.initial_tiles)
        by_actor = defaultdict(list)
        production = defaultdict(float)
        for e in self.events:
            nodes=resolve_nodes(e,closing)
            money_event(self.money,e,self.catalog,self.server.by_name.get(e['tile']),nodes=nodes,
                        included=e['observer_included'],domestic=e['observer_domestic'])
            for ident in {e['payer_id'], e['recipient_id']} - {None}:
                by_actor[ident].append(e)
            tile = self.server.by_name.get(e['tile'])
            if e['kind'] == 'production' and getattr(tile, 'owner_nation', None) is self.nation:
                production[e['good']] += e['quantity']
        production['food'] = sum(e['value'] for e in self.food.export()
                                 if e['kind'] in ('harvest', 'commons_gathering') and e['source'] != 'rest of world')
        industries = defaultdict(lambda: defaultdict(lambda: defaultdict(float)))
        ids = self.catalog.members | closing.members
        for ident in sorted(ids):
            actor = closing.actors.get(ident) or self.catalog.actors.get(ident)
            if not actor or sector(actor) != 'corporations':
                continue
            tile = closing.locations.get(ident) or self.catalog.locations.get(ident)
            view = actor_view(actor, tile, closing)
            currencies = {e['currency'] or 'unknown' for e in by_actor[ident]} | {view['currency']}
            by_currency = {unit: company_accounts([e for e in by_actor[ident] if (e['currency'] or 'unknown') == unit], actor)
                           for unit in currencies}
            accounts = by_currency[view['currency']]
            opening = self.opening_firms.get(ident)
            if opening and opening['currency'] == view['currency']:
                accounts['cash_residual'] = view['cash'] - opening['cash'] - sum(accounts['cash_by_kind'].values())
            row = dict(turn=self.server.turn, present_in_nation=ident in closing.members,
                       state=view, decisions=self.decisions[ident], evidence=self.evidence[ident],
                       accounts=accounts, accounts_by_currency=by_currency)
            company = self.companies.setdefault(ident, dict(id=ident, name=view['name'], industry=view['industry'],
                first_turn=self.server.turn, turns=[]))
            company['turns'].append(row)
            company['industries'] = sorted({r['state']['industry'] for r in company['turns']})
            for unit, account in by_currency.items():
                for key in ('income', 'costs', 'surplus', 'produced', 'loan_proceeds', 'principal_repaid'):
                    industries[unit][view['industry']][key] += account[key]
                industries[unit][view['industry']]['companies'] += 1
                industries[unit][view['industry']]['staffed'] += view['employees'] > 0
                industries[unit][view['industry']]['closed'] += view['closed']
        row = dict(turn=self.server.turn, snapshot=snap, money=self.money.export(), food=self.food.export(),
                   industries=dict(industries), production=dict(production),
                   territory_added=sorted(set(snap['tiles'])-set(self.previous['tiles'])),
                   territory_removed=sorted(set(self.previous['tiles'])-set(snap['tiles'])),
                   timing=dict(step_seconds=step_seconds, observer_callbacks_seconds=self.hooks.observer_seconds,
                               collection_seconds=time.perf_counter()-started, profiled=profiled,
                               phases=dict(self.hooks.phases)), violations=plain(self.server.violations))
        row['cash_bridge'] = cash_bridge(self.previous, snap, row['money'])
        row['debt_bridge'] = debt_bridge(self.previous, snap, self.events, closing)
        row['food_bridge'] = food_bridge(self.previous, snap, row['food'])
        snap['society'], self.social_turns[self.server.turn] = capture(closing, self.social, by_actor, self.ancestry)
        row['timing']['collection_seconds'] = time.perf_counter()-started
        self.turns.append(row)
        self.previous = snap
        return row

    def close(self):
        self.hooks.close()
