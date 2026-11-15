"""Build personal meal orders separately from production and resale orders."""
from goods import Goods
from food_access import household_bid, household_demand, protected_food, MEAL_BID_MULTIPLIER
from market_order_purpose import OrderPurpose
from read_observations import fixed_physical_state


@fixed_physical_state
def meal_orders(region, turn, reference, funds):
    from region_market import withdraw_if_needed, calculate_bid_limit, calculate_ask, calculate_ask_price
    from run_trace import emit
    orders = {'buyers': [], 'sellers': []}
    for actor in region.agents:
        if (not actor.alive or getattr(actor, 'military_unit_id', None)
                or actor.is_government or (actor.is_corporation and getattr(actor, 'business_closed', False))):
            continue
        quantity = 0
        if not actor.is_corporation:
            actor.remainingCash = actor.cash
            desired = household_demand(actor, region)['desired']
            funding_ids = list(getattr(region, 'household_budget_funding', {}).get(actor.id, []))
            withdraw_if_needed(region, actor, reference * MEAL_BID_MULTIPLIER, desired,
                               t=turn, trace_event_ids=funding_ids)
            order = dict(agent=actor, purpose=OrderPurpose.CONSUMPTION, spent_cash=0.0)
            funds.prepare(order, reference, funding_ids)
            quantity, demand, _ = household_bid(actor, region, reference, actor.cash)
            if quantity:
                limit = calculate_bid_limit(region, actor, Goods.food, reference, 2, quantity,
                                           use_household_plan=False, purpose=order['purpose'])
                event_id = emit(region, kind='market_buyer_order_submitted', record_class='decision',
                    phase='trade', subject={'type': 'tile', 'id': region.name, 'buyer_id': actor.id, 'good': 'food'},
                    metric_id='goods.buyer_bid_quantity', unit='units', after=quantity,
                    confidence='exact', explanation_status='submitted_order_inputs_recorded',
                    cause_event_ids=funding_ids or None,
                    inputs={'order_rule': 'household_meal_and_replenishment', 'food_demand': demand,
                            'order_purpose': order['purpose'].value, 'cash_funding_event_ids': funding_ids,
                            'cash_at_bid': actor.cash, 'reference_price': reference,
                            'unit_limit': limit, 'submitted_quantity': quantity})
                order.update(quantity=quantity, limit_price=limit, quantity_event_id=event_id)
                orders['buyers'].append(order)
        offer = calculate_ask(region, actor, Goods.food, reference, actor.employer is not None)
        if offer > 0 and quantity == 0:
            event_id = emit(region, kind='market_seller_order_submitted', record_class='decision',
                phase='trade', subject={'type': 'tile', 'id': region.name, 'seller_id': actor.id, 'good': 'food'},
                metric_id='goods.seller_offer_quantity', unit='units', after=int(offer),
                confidence='exact', explanation_status='submitted_order_inputs_recorded',
                inputs={'offer_rule': 'post_payroll_food_surplus', 'quantity': int(offer),
                        'inventory_before_order': actor.inv_get(Goods.food, 0),
                        'reserved_inventory': protected_food(actor, region)})
            orders['sellers'].append(dict(agent=actor, quantity=int(offer),
                limit_price=calculate_ask_price(region, actor, Goods.food, reference), quantity_event_id=event_id))
    return orders
