"""Observe ordinary surplus offers; only the auction may debit a willing buyer."""
from economy.transformation_graph import TransformationGraph
from goods import Goods
from run_trace import emit


def liquidate_inventory(decision):
    from region_market import excess_non_producer_saleable
    actor, region = decision.agent, decision.region
    candidates, selected = [], None
    for good in getattr(region, 'goods', ()):
        spec = TransformationGraph.get_commodity_spec(good)
        if good == Goods.food or spec is None or spec.prestige_rating > 0:
            continue
        quantity = excess_non_producer_saleable(region, actor, good)
        row = dict(good=good.name, quantity=quantity, seller_inventory=actor.inv_get(good, 0),
                   reason='ordinary_surplus_offer' if quantity else 'stock_reserved_or_absent')
        candidates.append(row)
        if quantity and selected is None:
            selected = row
    ident = emit(region, kind='elite_inventory_liquidation_decision', record_class='decision',
                 subject={'type': 'agent', 'id': actor.id}, metric_id='ai.elite_economic_decision',
                 unit='offer', after='offer_surplus' if selected else 'continue',
                 formula_id='elite.ordinary_surplus_offer.v2',
                 inputs={'evaluated_goods': candidates, 'settlement_path': 'ordinary_auction',
                         'cash_received': 0, 'buyer_selected': False})
    if ident is not None:
        decision.result['evaluation_event_ids'].append(ident)
    if selected:
        decision.result.update(action_taken='OFFER_SURPLUS_' + selected['good'].upper(),
                               details={**selected, 'cash_received': 0,
                                        'settlement_path': 'ordinary_auction'})
    return decision.result
