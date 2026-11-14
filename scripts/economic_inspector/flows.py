"""Recorded directional transfers, keeping currencies and noncash uses separate."""
from collections import defaultdict
from economy.actor_accounts import _NONCASH_EVENTS, recorded_cash_delta
from food_audit import SOURCES, SINKS
from scripts.economic_inspector.catalog import sector


def resolve_nodes(event, closing):
    """Resolve newly registered identities without reclassifying known roles."""
    def resolve(ident, known):
        if known != 'unattributed' or ident is None:
            return known
        actor = closing.actors.get(ident)
        if actor is None:
            return known
        return sector(actor) if event['observer_domestic'] else closing.node(ident)
    return tuple(resolve(ident, node) for ident, node in zip(
        (event['payer_id'], event['recipient_id']), event['observer_nodes']))


class Flows:
    def __init__(self):
        self.rows = defaultdict(float)
        self.counts = defaultdict(int)

    def add(self, source, target, value, kind, currency):
        if value <= 0 or (source == target == 'rest of world'):
            return
        key = (currency, source, target, kind)
        self.rows[key] += value
        self.counts[key] += 1

    def export(self):
        return [dict(currency=c, source=s, target=t, kind=k, value=round(v, 6), count=self.counts[(c, s, t, k)])
                for (c, s, t, k), v in sorted(self.rows.items())]


def money_event(flows, event, catalog, tile, *, nodes=None, included=None, domestic=None):
    kind = event['kind']
    if kind in _NONCASH_EVENTS or event['amount'] <= 0:
        return
    payer, recipient = event['payer_id'], event['recipient_id']
    if included is False or (included is None and payer not in catalog.members and recipient not in catalog.members
            and getattr(tile, 'owner_nation', None) is not catalog.nation):
        return
    source, target = nodes or (catalog.node(payer, tile), catalog.node(recipient, tile))
    if domestic is None:domestic=getattr(tile, 'owner_nation', None) is catalog.nation
    bank = 'banks' if domestic else 'rest of world'
    if kind in ('bank_loan', 'bank_withdrawal', 'bank_deposit_interest'):
        source = bank
    elif kind in ('bank_deposit', 'bank_loan_repayment'):
        target = bank
    if kind == 'fx_conversion':
        source = 'FX desks' if payer is None else source
        target = 'FX desks' if recipient is None else target
    public_buyer = event.get('detail', {}).get('public_buyer')
    if kind == 'spot_sale' and payer is None and public_buyer in ('charity', 'government'):
        source = ('charities' if public_buyer == 'charity' else 'government') if bank == 'banks' else 'rest of world'
    currency = event['currency'] or 'unknown'
    # Remote sale receipts have a separate journal leg. Preserve unequal legs
    # against an explicit clearing node instead of inventing a balanced transfer.
    paid = -recorded_cash_delta([event], payer) if payer is not None else event['amount']
    received = recorded_cash_delta([event], recipient) if recipient is not None else event['amount']
    if abs(paid - received) > 1e-8:
        flows.add(source, 'clearing / unmatched leg', paid, kind, currency)
        flows.add('clearing / unmatched leg', target, received, kind, currency)
    else:
        flows.add(source, target, paid, kind, currency)


def food_event(flows, row, catalog, tile):
    if row.get('physical_stock_loss') is False:
        return
    kind = row['kind']
    source = catalog.food_node(row.get('source'), tile)
    target = catalog.food_node(row.get('destination'), tile)
    domestic = getattr(tile, 'owner_nation', None) is catalog.nation
    if source is None:
        source = ('food produced' if kind == 'harvest' else 'commons gathered'
                  if kind == 'commons_gathering' else 'opening endowment'
                  if kind.startswith('opening_') else 'rest of world'
                  if kind == 'external_food_receipt' else 'unattributed')
        if not domestic:
            source = 'rest of world'
    if target is None:
        target = ('citizens consumed' if kind == 'meal' else 'seed planted'
                  if kind == 'seed_use' else 'losses / other uses'
                  if kind in SINKS else 'unattributed')
        if not domestic:
            target = 'rest of world'
    flows.add(source, target, row['units'], kind, row['good'])


def company_accounts(events, actor):
    from economy.operating_accounts import operating_result
    from collections import Counter
    by_kind = Counter()
    income = costs = 0
    for event in events:
        gain = operating_result([event], actor)
        income += max(0, gain)
        costs += max(0, -gain)
        by_kind[event['kind']] += recorded_cash_delta([event], actor.id)
    return dict(income=round(income, 6), costs=round(costs, 6), surplus=round(income-costs, 6),
                cash_by_kind={k: round(v, 6) for k, v in by_kind.items() if abs(v) > 1e-8},
                produced=sum(e['quantity'] for e in events if e['kind']=='production' and e['recipient_id']==actor.id),
                input_purchases=sum(e['quantity'] for e in events if e['kind']=='spot_sale' and e['payer_id']==actor.id),
                loan_proceeds=sum(e['amount'] for e in events if e['kind']=='bank_loan' and e['recipient_id']==actor.id),
                principal_repaid=sum(e['detail'].get('principal_repaid', 0) for e in events
                                     if e['kind']=='bank_loan_repayment' and e['payer_id']==actor.id),
                cash_residual=None)
