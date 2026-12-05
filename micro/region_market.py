"""Market clearing, order prices, reference updates, and bid/ask mechanics."""
from treasury_trace import begin_public_change, finish_public_change

import math
from goods import Goods
from food_access import household_demand, protected_food
from logger import loginfo
import econsim_trade_money as _tm
import forex as _fx
from region_logistics import all_routes, transport_cost_per_unit
from market_order_purpose import OrderPurpose
from read_observations import fixed_physical_state, physical_scope


def borrow_food(region, agent, food_price, t=None):
    from households import human, buyer
    from economy.credit_policy import fund_cash
    if human(agent) and buyer(agent, region):
        need = household_demand(agent, region, reserve_turns=0)['meal_gap']
        # Use the same auction allowance as the real household bid, including
        # cultivators waiting for harvest. Inventory and family food count first.
        fund_cash(region, agent, need * max(0, food_price) * 1.75, t or 0,
                  reason='food_purchase_liquidity', partial=True)


def borrow_inputs(region, agent, t=None):
    from economy.elite_plan_orders import active_plan, cash_reserve
    from economy.credit_policy import fund_cash
    plan = active_plan(region, agent)
    if plan:
        remaining = max(0, plan.get('purchase_quantity', 0) - plan.get('input_filled', 0))
        fund_cash(region, agent, cash_reserve(agent, region) + remaining * plan['limit_price'],
                  t or 0, reason='planned_production_liquidity', partial=True)
        return
    r = region.recipes.get(agent.output)
    if not r or r.get('numInput', 0) <= 0:
        return
    cost = region.recipes[r['input']]['price'] * r['numInput']
    fund_cash(region, agent, cost, t or 0, reason='production_input_liquidity', partial=True)


def deposit_excess(region, agent, all_goods_price, t=None):
    from economy.elite_plan_orders import active_plan
    if active_plan(region, agent):
        return  # Committed working cash is not an excess savings sweep.
    mult = agent.consumption_multiplier
    total_liquid = agent.cash + region.bank.deposits.get(agent, 0)
    current_deposits = region.bank.deposits.get(agent, 0)
    if agent.is_trader:
        deposit_fraction = 0.10
        cash_floor = int(region.cost_of_living * 2) + int(all_goods_price * 15)
    else:
        deposit_fraction = max(0.30, min(0.70, 0.70 / max(1.0, mult)))
        cash_floor = int(all_goods_price * (100 / max(1.0, mult)))
    max_deposits = max(0.0, total_liquid - cash_floor) * deposit_fraction
    excess = max(0, max_deposits - current_deposits)
    if agent.cash > cash_floor and excess > 0:
        region.bank.Deposit(
            agent, min(agent.cash - cash_floor, excess),
            trace_region=region, t=t, reason='excess_cash_sweep')


@fixed_physical_state
def decide_borrow_deposit(region, agents, all_goods_price, food_price, t):
    for a in agents:
        if not a.alive or getattr(a, 'military_unit_id', None):
            continue
        _tm.borrow_if_needed(t, a, bank=region.bank, trace_region=region)
        _tm.PayLoans(a, bank=region.bank, trace_region=region, t=t)
        if getattr(a, 'business_closed', False):
            a.remainingCash = 0
            continue
        borrow_food(region, a, food_price, t=t)
        borrow_inputs(region, a, t=t)
        deposit_excess(region, a, all_goods_price, t=t)
        if a.is_trader:
            trader_food_inv = max(0.0, float(a.inv_get(Goods.food, 0)))
            trader_reserve = max(0.0, 4.0 - trader_food_inv) * food_price
            total_liquid = a.cash + region.bank.deposits.get(a, 0)
            if total_liquid < trader_reserve:
                region.bank.Borrow(t, a, trader_reserve - total_liquid, trace_region=region)
            dest = a.destination_region
            if dest is not None:
                fee = (dest.gov.get_trade_fee_multiplier()
                       if dest.gov is not None else getattr(region, '_trade_fee_mult', 0.95))
                desk = region.forex_desks.get(dest.name) or getattr(region, 'forex', None)
                fx_rate = desk.buy_rate() if desk is not None else 1.0
                total_liquid = a.cash + region.bank.deposits.get(a, 0)
                tg = getattr(a, 'trade_good', None)
                check_goods = [g for g in ([tg] if tg in (Goods.food, Goods.wood, Goods.furniture) else [])
                               + [Goods.food, Goods.wood, Goods.furniture]]
                seen_g = set()
                for g in check_goods:
                    if g in seen_g:
                        continue
                    seen_g.add(g)
                    local = region.recipes.get(g, {}).get('price', 0)
                    if local <= 0:
                        continue
                    remote = dest.recipes.get(g, {}).get('price', 0)
                    effective = remote * fx_rate * fee
                    if effective > local * 1.05:
                        base_maxinv = float(region.recipes.get(g, {}).get('maxinv', 10))
                        if g == Goods.wood:
                            base_maxinv = max(base_maxinv, 25.0)
                        elif g == Goods.furniture:
                            base_maxinv = max(base_maxinv, 12.0)
                        cap_mult = max(1, min(5, 1 + int(max(0.0, total_liquid) // max(20.0 * max(0.01, food_price), 5.0 * local))))
                        target = local * (base_maxinv * cap_mult) + trader_reserve
                        total_liquid = a.cash + region.bank.deposits.get(a, 0)
                        if total_liquid < target:
                            region.bank.Borrow(t, a, target - total_liquid, trace_region=region)
                        break
        a.remainingCash = a.cash


def withdraw_if_needed(region, agent, good_price, current_desired, t=None,
                       trace_event_ids=None):
    bank_balance = region.bank.deposits.get(agent, 0)
    if bank_balance > 0 and agent.remainingCash < good_price * current_desired:
        region.bank.Withdraw(
            agent, min(bank_balance, good_price * current_desired - agent.remainingCash),
            trace_region=region, t=t, reason='fund_market_bid',
            trace_event_ids=trace_event_ids)


def input_good(region, agent):
    if getattr(agent, 'output', Goods.none) not in region.recipes:
        return Goods.none
    return region.recipes[agent.output].get('input', Goods.none)


def food_reserve_units(agent):
    """Food a living grower keeps for the next meal before offering surplus."""
    from nutrition import appetite_units
    return appetite_units(agent)


def emergency_food_surplus(agent, region=None):
    """Food a public buyer may purchase without taking a person's next meal."""
    if not agent.alive or agent.is_government:
        return 0
    if region is not None:
        from food_access import food_surplus
        return food_surplus(agent, region, emergency=True)
    reserve = 0 if agent.is_corporation else food_reserve_units(agent)
    return max(0, agent.inv_get(Goods.food, 0) - reserve)


def _order_quantity(return_reason, quantity, reason):
    if return_reason:
        return quantity, reason if quantity <= 0 else 'positive_quantity'
    return quantity


def calculate_bid(region, agent, good, good_price, current_desired, agent_recipe,
                  is_employee, mult, *, return_reason=False):
    if getattr(agent, 'business_closed', False):
        return _order_quantity(return_reason, 0, 'business_closed')

    from economy.elite_plan_orders import input_bid
    planned_input = input_bid(region, agent, good)
    if planned_input is not None:
        return _order_quantity(return_reason, planned_input, 'elite_production_plan')
    from economy.elite_plan_orders import active_plan
    if agent.is_corporation and active_plan(region, agent):
        return _order_quantity(return_reason, 0, 'funds_committed_to_production_plan')
    if agent.is_government:
        return _order_quantity(return_reason, 0, 'public_purchases_require_program_order')

    if good == Goods.transport and not agent.is_trader:
        return _order_quantity(return_reason, 0, 'transport_service_trader_only')
    if good == Goods.food and not agent.is_corporation and not agent.is_government:
        from food_access import independent_food_inputs
        inputs = independent_food_inputs(agent, region)
        own_meal = household_demand(agent, region, reserve_turns=0)
        usable = max(0, agent.inv_get(Goods.food, 0) - own_meal['target'])
        missing = max(0, inputs - usable)
        spendable = max(0, agent.remainingCash - own_meal['meal_gap'] * good_price * 1.75)
        affordable = int(spendable // max(.001, good_price * 1.75))
        return _order_quantity(return_reason, min(math.ceil(missing), affordable), 'production_seed_and_input' if missing else 'household_food_after_income')
    if agent.is_trader:
        if good == Goods.food:
            from food_access import household_bid
            quantity, demand, _ = household_bid(agent, region, good_price, max(0, agent.remainingCash))
            export_bid = 0
            if getattr(agent, 'trade_good', None) == Goods.food:
                destination = agent.destination_region
                profitable = True
                if destination is not None:
                    dest_price = destination.recipes.get(good, {}).get('price', 0)
                    min_margin = region.IMPORT_MARGIN_MIN
                    desk = region.forex_desks.get(destination.name) or getattr(region, 'forex', None)
                    home_per_dest = desk.buy_rate() if desk is not None else 1.0
                    net_foreign = dest_price * home_per_dest
                    t_cost = transport_cost_per_unit(region)
                    profitable = net_foreign > (good_price + t_cost) * (1.0 + min_margin)
                if profitable:
                    cap_mult = max(1, min(5, 1 + int(max(0.0, agent.remainingCash) // max(20.0 * max(0.01, good_price), 5.0 * max(0.01, good_price)))))
                    max_trader_inventory = region.recipes.get(good, {}).get('maxinv', 10) * cap_mult
                    total_holding = (agent.inventory_export[good.value]
                                     + agent.inventory_foreign[good.value])
                    for rt in all_routes(region):
                        total_holding += rt.holdings_of(agent).get(good, 0)
                    space = max(0, max_trader_inventory - total_holding)
                    trader_food_inv = max(0.0, float(agent.inv_get(Goods.food, 0)))
                    meal_reserve = max(0.0, 4.0 - trader_food_inv) * good_price
                    max_fill_price = good_price * 1.75
                    spendable = max(0, agent.remainingCash - quantity * max_fill_price - meal_reserve)
                    if space > 0 and spendable >= max_fill_price and max_fill_price > 0:
                        export_bid = int(min(space, spendable // max_fill_price))
            total_q = quantity + export_bid
            return _order_quantity(return_reason, total_q, 'trader_food_need_satisfied' if (demand['desired'] <= 0 and export_bid <= 0)
                          else 'trader_food_unaffordable')
        if agent.trade_good is not None and good != agent.trade_good:
            return _order_quantity(return_reason, 0, 'not_selected_trade_good')
        destination = agent.destination_region
        if destination is not None:
            dest_price = destination.recipes.get(good, {}).get('price', 0)
            min_margin = region.IMPORT_MARGIN_MIN
            desk = region.forex_desks.get(destination.name) or getattr(region, 'forex', None)
            home_per_dest = desk.buy_rate() if desk is not None else 1.0
            net_foreign = dest_price * home_per_dest
            t_cost = transport_cost_per_unit(region)
            if net_foreign <= (good_price + t_cost) * (1.0 + min_margin):
                return _order_quantity(return_reason, 0, 'destination_margin_not_profitable')
        base_maxinv = float(region.recipes.get(good, {}).get('maxinv', agent_recipe.get('maxinv', 10)))
        if good == Goods.wood:
            base_maxinv = max(base_maxinv, 25.0)
        elif good == Goods.furniture:
            base_maxinv = max(base_maxinv, 12.0)
        food_price_local = max(0.01, float(region.recipes.get(Goods.food, {}).get('price', getattr(region, 'food_price', 1.0) or 1.0)))
        cap_mult = max(1, min(5, 1 + int(max(0.0, agent.remainingCash) // max(20.0 * food_price_local, 5.0 * max(0.01, good_price)))))
        max_trader_inventory = base_maxinv * cap_mult
        total_holding = agent.inv_get(good, 0) + agent.inventory_export[good.value] + agent.inventory_foreign[good.value]
        for rt in all_routes(region):
            total_holding += rt.holdings_of(agent).get(good, 0)
        space = max(0, max_trader_inventory - total_holding)
        trader_food_inv = max(0.0, float(agent.inv_get(Goods.food, 0)))
        meal_reserve = max(0.0, 4.0 - trader_food_inv) * food_price_local
        spendable = max(0, agent.remainingCash - meal_reserve)
        if space <= 0:
            return _order_quantity(return_reason, 0, 'trader_inventory_capacity_full')
        max_fill_price = good_price * 1.25
        if spendable < max_fill_price or max_fill_price <= 0:
            return _order_quantity(return_reason, 0, 'trader_cash_below_reserve')
        affordable = spendable // max_fill_price
        bid = min(space, affordable)
        return _order_quantity(return_reason, max(0, bid), 'trader_cash_cannot_buy_unit')
    from abundance import order as household_order
    planned = household_order(region, agent, good)
    if planned is not None:
        return _order_quantity(return_reason, planned['quantity'], 'funded_household_basket')
    if agent.is_corporation and good == agent_recipe.get('setup_good'):
        missing = max(0, agent_recipe.get('setup_units', 1) - agent.inv_get(good, 0))
        payroll = max(0, getattr(agent, 'wage', 0)) * len(agent.employees)
        available = max(0, agent.remainingCash - payroll)
        return _order_quantity(return_reason, min(missing, int(available // (good_price * 1.5))), 'workshop_equipment_unfunded')
    if good == Goods.food and not agent.is_government:
        # Household food already returned above; only business input/store
        # demand can reach this branch.
        from food_access import business_food_target
        desired = max(0, business_food_target(agent, region) - agent.inv_get(good, 0))
        affordable = int(max(0, agent.remainingCash) // (good_price * 1.75)) if good_price > 0 else 0
        return _order_quantity(return_reason, int(min(desired, affordable)), 'business_food_stock_sufficient' if desired <= 0
                      else 'business_food_unaffordable')
    if not is_employee and input_good(region, agent) == good:
        num_employees = len(agent.employees) if agent.is_corporation else 0
        desired = max(0, agent_recipe['numInput'] * 2 * (1 + num_employees) - agent.inv_get(good, 0))
        if mult > 1.0:
            desired = int(desired * mult)
        affordable = agent.remainingCash // good_price if good_price > 0 else desired
        reason = ('production_input_stock_sufficient' if desired <= 0 else
                  'production_input_unaffordable' if affordable <= 0 else
                  'positive_quantity')
        return _order_quantity(return_reason, int(min(desired, affordable)), reason)
    elif agent.is_corporation:
        return _order_quantity(return_reason, 0, 'business_has_no_productive_use')
    elif (is_employee or agent.output != good) and agent.remainingCash > good_price:
        if good == Goods.food:
            max_inventory_limit = agent_recipe['maxinv']
            if agent.is_corporation:
                max_inventory_limit *= (1 + len(agent.employees))
            if mult > 1.0:
                max_inventory_limit = int(max_inventory_limit * min(mult, 3.0))
            num_storable = max(0, max_inventory_limit - agent.inv_get(good, 0))
            base_desire = min(current_desired, agent.remainingCash // good_price)
            bid = min(int(base_desire * mult), num_storable)
            reason = ('household_inventory_capacity_full' if num_storable <= 0 else
                      'household_desire_zero' if base_desire <= 0 else
                      'scaled_need_below_one' if bid <= 0 else 'positive_quantity')
            return _order_quantity(return_reason, max(0, min(bid, num_storable)), reason)
        spendable = max(0.0, agent.remainingCash - 2.0 * getattr(region, 'food_price', 1.0))
        if spendable < good_price:
            return _order_quantity(return_reason, 0, 'cash_reserved_for_food')
        if good in (Goods.wool, Goods.iron_ore, Goods.iron, Goods.cotton, Goods.nitrates):
            return _order_quantity(return_reason, 0, 'industrial_input_not_household_good')
        if good == Goods.coal:
            _ul = set(getattr(region, 'unlocked_techs', ()) or ())
            if 'coal_coking' not in _ul and 'steam_engines' not in _ul:
                wood_p = float(region.recipes.get(Goods.wood, {}).get('price', 1.0))
                if agent.inv_get(Goods.wood, 0) >= 1 or wood_p <= good_price * 1.25:
                    return _order_quantity(return_reason, 0, 'wood_fuel_substitute')
        if good in (Goods.wood, Goods.coal):
            max_inventory_limit = 2 if mult <= 1.5 else int(2 * min(mult, 2.0))
            eff_desired = 1 if mult <= 1.5 else min(current_desired, 2)
        elif good in (Goods.furniture, Goods.cloth, Goods.tools):
            max_inventory_limit = max(2, int(3 * min(mult, 3.0)))
            eff_desired = min(current_desired, 2)
        else:
            if mult <= 1.05 and not getattr(agent, 'is_lord', False):
                return _order_quantity(return_reason, 0, 'low_discretionary_consumption_multiplier')
            max_inventory_limit = max(2, int(2 * min(mult, 3.0)))
            eff_desired = min(current_desired, 2)
        if agent.is_corporation:
            max_inventory_limit *= (1 + len(agent.employees))
        num_storable = max(0, max_inventory_limit - agent.inv_get(good, 0))
        if num_storable <= 0:
            return _order_quantity(return_reason, 0, 'household_inventory_capacity_full')
        base_desire = min(eff_desired, int(spendable // good_price)) if good_price > 0 else eff_desired
        bid = min(int(max(base_desire, base_desire * mult)), num_storable)
        reason = ('household_desire_zero' if base_desire <= 0 else 'positive_quantity')
        return _order_quantity(return_reason, max(0, min(bid, num_storable)), reason)
    if is_employee:
        return _order_quantity(return_reason, 0, 'employee_household_branch_not_eligible')
    if (not is_employee and agent.output != good and good_price > 0
            and agent.remainingCash <= good_price):
        return _order_quantity(return_reason, 0, 'cash_at_or_below_unit_price')
    return _order_quantity(return_reason, 0, 'no_applicable_purchase_need')


def excess_non_producer_saleable(region, agent, good):
    """Return excess inventory a non-producer household/lord can sell on the market."""
    if good == Goods.food:
        from food_access import food_surplus
        return food_surplus(agent, region)
    if (getattr(agent, 'is_trader', False) or getattr(agent, 'is_government', False)
            or agent.output == good or agent.output == Goods.gov
            or good in (Goods.food, Goods.transport, Goods.gov, Goods.none)):
        return 0
    if input_good(region, agent) == good:
        return 0
    stock = int(agent.inv_get(good, 0))
    if stock <= 0:
        return 0
    from abundance import enabled, USES
    if enabled(region) and good in USES:
        recipe = region.recipes.get(agent.output, {})
        equipment = recipe.get('setup_units', 0) if recipe.get('setup_good') == good else 0
        return max(0, stock - USES[good].saturation - equipment)
    if good == Goods.wood:
        reserve = 2
    elif good == Goods.furniture:
        reserve = 2
    else:
        reserve = 0
    return max(0, stock - reserve)


def calculate_ask(region, agent, good, good_price, is_employee, *,
                  return_reason=False):
    from abundance import enabled
    abundance_sale = enabled(region)
    if (good == Goods.food and agent.id == getattr(region, 'scenario_grain_holder_id', None)
            and getattr(region, 'scenario_grain_policy', 'open') == 'hold'):
        stock = max(0, agent.inv_get(Goods.food, 0))
        reserved = min(stock, max(0, int(getattr(region, 'scenario_grain_reserved_units', 0))))
        quantity = min(stock, stock - reserved +
                       max(0, int(getattr(region, 'scenario_grain_offer_units', 0))))
        reason = ('scenario_grain_policy_reserve' if quantity <= 0 else
                  'positive_quantity')
        return _order_quantity(return_reason, quantity, reason)
    if agent.is_trader:
        dest = getattr(agent, 'destination_region', None) or region.destination_region
        if dest is not None:
            desk = region.forex_desks.get(dest.name) or getattr(region, 'forex', None)
            fx_rate = desk.buy_rate() if desk is not None else region.exchange_rate
            fee = dest.gov.get_trade_fee_multiplier() if dest.gov is not None else getattr(region, '_trade_fee_mult', 0.95)
            foreign_net = dest.recipes.get(good, {}).get('price', 0) * fee * fx_rate
            if good_price <= foreign_net:
                return _order_quantity(return_reason, 0, 'trader_inventory_reserved_for_route_sale')
        quantity = max(0, agent.inventory_export[good.value])
        return _order_quantity(return_reason, quantity, 'trader_has_no_export_inventory')
    if good == Goods.food and not agent.is_government:
        from food_access import food_surplus
        quantity = food_surplus(agent, region)
        return _order_quantity(return_reason, quantity, 'food_stock_protected_for_meals_or_business')
    if is_employee:
        return _order_quantity(return_reason, 0, 'employees_do_not_offer_inventory')
    if agent.output != good and agent.output != Goods.gov:
        quantity = excess_non_producer_saleable(region, agent, good)
        reason = ('nonproducer_stock_below_reserve' if agent.inv_get(good, 0) > 0
                  else 'nonproducer_has_no_inventory')
        return _order_quantity(return_reason, quantity, reason)
    if agent.output == good or (agent.output == Goods.gov and agent.inv_get(good, 0) > 0):
        cost_to_make = 0.0
        agent_recipe = region.recipes.get(good, {})
        if agent.output == good and agent_recipe.get('numInput', 0) > 0 and agent_recipe.get('production', 0) > 0:
            cost_to_make = (agent_recipe['numInput'] * agent.cost_get(agent_recipe['input'], 0)) / agent_recipe['production']
        if good == Goods.food and agent.output == Goods.food:
            quantity = max(0, agent.inv_get(good, 0) - food_reserve_units(agent))
            reason = ('producer_food_kept_for_meals' if quantity <= 0
                      and agent.inv_get(good, 0) > 0 else 'producer_has_no_stock')
            return _order_quantity(return_reason, quantity, reason)
        elif good_price >= cost_to_make or abundance_sale:
            quantity = max(0, agent.inv_get(good, 0))
            return _order_quantity(return_reason, quantity, 'producer_has_no_stock')
        return _order_quantity(return_reason, 0, 'price_below_producer_cost_basis')
    return _order_quantity(return_reason, 0, 'no_saleable_stock')


def calculate_transport_bid(region, agent, transport_price):
    """Traders bid transport based on goods waiting in export inventory."""
    if not agent.is_trader:
        return 0
    capacity = region.recipes[Goods.transport]['capacity']
    from world_trade import TRADE_GOODS
    total_export = sum(agent.inventory_export[g.value] for g in TRADE_GOODS)
    if total_export <= 0:
        return 0
    needed = max(1, (total_export + capacity - 1) // capacity)
    spendable = max(0, agent.remainingCash - region.cost_of_living * 2)
    affordable = int(spendable // transport_price) if transport_price > 0 else needed
    max_buy = min(needed, region.recipes[Goods.transport]['maxinv'])
    return min(max_buy, affordable)


def calculate_ask_price(region, agent, good, ref, *, offer_quantity=None,
                        cause_event_ids=None):
    """Per-agent local ask price for output *good*."""
    if agent.is_trader or agent.output != good:
        return ref
    stock = agent.inv_get(good, 0)
    maxinv = region.recipes.get(good, {}).get('maxinv', 10)
    hungry = getattr(agent, 'hungry_steps', 0)
    from economy.market_math import ask_terms
    ask, scarcity, urgency, mult = ask_terms(ref, stock, maxinv, hungry,
                                            region.ASK_URGENCY_MIN, region.ASK_URGENCY_MAX)
    from run_trace import emit
    trace = getattr(region, '_run_trace', None)
    production_event_id = (trace._turn_production_events.get(
        (str(agent.id), good.name)) if trace is not None else None)
    source_ids = list(cause_event_ids or ())
    if production_event_id is not None and production_event_id not in source_ids:
        source_ids.append(production_event_id)
    emit(region, kind='local_seller_ask', record_class='calculation',
         subject={'type': 'tile', 'id': region.name, 'good': good.name,
                  'seller_id': agent.id},
         metric_id='goods.seller_ask', unit='local_currency_per_unit',
         after=ask, formula_id='market.local_ask.v1',
         cause_event_ids=source_ids or None,
         inputs={'reference': ref, 'stock': stock, 'max_inventory': maxinv,
                 'hungry_steps': hungry, 'scarcity_multiplier': scarcity,
                 'urgency_multiplier': urgency, 'bounded_multiplier': mult,
                 'offer_quantity': offer_quantity,
                 'urgency_min': region.ASK_URGENCY_MIN,
                 'urgency_max': region.ASK_URGENCY_MAX,
                 'currency': region.home_currency})
    return ask


def calculate_bid_limit(region, agent, good, ref, demand_ratio, quantity, *,
                        use_household_plan=True, purpose=None):
    """Maximum price this submitted order will pay per unit.

    The reference is the neutral quote. Funded excess demand raises the limit
    gradually. Explicit consumption orders bypass business margin/reserve caps;
    production and resale purposes retain their respective value ceilings.
    """
    if purpose is not None:
        purpose = OrderPurpose(purpose)
    if quantity <= 0 or ref <= 0:
        return 0.0
    pressure = max(0.0, min(2.0, float(demand_ratio) - 1.0))
    premium = min(0.50, pressure * 0.20)
    need_premium = 0.0
    if good == Goods.food and not getattr(agent, 'is_corporation', False):
        need_premium = min(0.75, max(0.0, getattr(agent, 'hungry_steps', 0) * 0.05))
    limit = ref * (1.0 + max(premium, need_premium))

    # Bound productive buyers by output value after direct payroll. This is a
    # ceiling, not a profit forecast: debts, transport, and unsold output can
    # still make the recipe unprofitable. A person's meal is not an input bid.
    if (purpose in (None, OrderPurpose.PRODUCTION) and input_good(region, agent) == good
            and (purpose == OrderPurpose.PRODUCTION or good != Goods.food or agent.is_corporation)):
        recipe = region.recipes.get(agent.output, {})
        input_units = max(0.0, float(recipe.get('numInput', 0)))
        output_units = max(0.0, float(recipe.get('production', 0)))
        if input_units > 0 and output_units > 0:
            output_value = output_units * float(
                region.recipes.get(agent.output, {}).get('price', 0.0))
            payroll = max(0.0, float(getattr(agent, 'wage', 0.0))
                         * len(getattr(agent, 'employees', ())))
            limit = min(limit, max(0.0, (output_value - payroll) / input_units))

    if purpose in (None, OrderPurpose.RESALE) and getattr(agent, 'is_trader', False):
        dest = getattr(agent, 'destination_region', None) or region.destination_region
        if dest is not None:
            desk = region.forex_desks.get(dest.name) or getattr(region, 'forex', None)
            fx_rate = desk.buy_rate() if desk is not None else region.exchange_rate
            fee = (dest.gov.get_trade_fee_multiplier(include_import_tariff=False)
                   if dest.gov is not None else getattr(region, '_trade_fee_mult', 0.95))
            from economy.trade_costs import import_tariff_terms
            tariff, drawback, effective_tariff = import_tariff_terms(
                dest, getattr(agent, 'home_currency', region.home_currency))
            destination_value = (dest.recipes.get(good, {}).get('price', 0.0)
                                 * fee * fx_rate * (1.0 - effective_tariff))
            limit = min(limit, max(0.0, destination_value - transport_cost_per_unit(region)))

    available_cash = max(0.0, getattr(agent, 'cash', 0.0))
    from abundance import order as household_order
    planned = household_order(region, agent, good) if use_household_plan else None
    if planned is not None:
        limit = min(limit, planned['limit'])
    limit = max(0.0, min(limit, available_cash / quantity))
    if purpose == OrderPurpose.CONSUMPTION:
        return limit
    from economy.elite_plan_orders import cap_limit
    return cap_limit(region, agent, good, quantity, limit)


def import_ask_price(region, trader, good, *, source_unit_cost=None,
                     freight_per_unit=0.0, source_currency=None,
                     source_region_name=None, shipment_id=None,
                     source_cost_status=None, return_event_id=False):
    """Ask for one imported lot using its landed cost and tariff terms."""
    source_region_name = source_region_name or getattr(trader, 'home_region', None)
    src_region = (region.neighbors.get(source_region_name)
                  or getattr(region, 'destination_region', None))
    if source_unit_cost is not None:
        cost_home = float(source_unit_cost)
        quote_cost_basis = 'shipment_lot_source_cost'
    else:
        cost_home = float(trader.cost_get(good, 0.0))
        quote_cost_basis = 'trader_average_cost'
    if cost_home <= 0.05 + 1e-9 and src_region is not None:
        cost_home = max(0.05, src_region.recipes.get(good, {}).get('price', 0.0))
        quote_cost_basis = 'source_reference_price'
    cost_home = max(0.05, cost_home)
    freight_per_unit = max(0.0, float(freight_per_unit or 0.0))
    source_currency = (source_currency or getattr(src_region, 'home_currency', None)
                       or getattr(trader, 'home_currency', None))
    from economy.inventory_provenance import source_to_destination_rate
    fx_source_to_destination, fx_method = source_to_destination_rate(
        region, source_region_name, source_currency)
    if fx_source_to_destination is None:
        # Keep legacy shipments tradable when a bilateral desk is absent, but
        # make the parity assumption explicit in the quote trace.
        fx_source_to_destination = 1.0
        fx_method = 'parity_assumed_no_bilateral_rate'
    landed_cost_source = cost_home + freight_per_unit
    landed_cost_destination = landed_cost_source * fx_source_to_destination
    margin = region.IMPORT_MARGIN_MIN + (
        region.IMPORT_MARGIN_MAX - region.IMPORT_MARGIN_MIN) * (
            abs(hash((trader.id, good))) % 1000) / 1000.0
    from economy.trade_costs import import_tariff_terms
    tariff, drawback, effective_tariff = import_tariff_terms(
        region, getattr(trader, 'home_currency', source_currency))
    denom = max(0.05, 1.0 - effective_tariff)
    break_even_ask = landed_cost_destination / denom
    uncapped_ask = break_even_ask * (1.0 + margin)
    ask = uncapped_ask
    dest_price = region.recipes.get(good, {}).get('price', 0.0)
    cap = None
    cap_binding = False
    cap_below_break_even = False
    if dest_price > 0:
        cap = dest_price * (1.0 + region.IMPORT_MARGIN_MIN)
        cap_below_break_even = cap + 1e-9 < break_even_ask
        cap_binding = cap + 1e-9 < ask and not cap_below_break_even
        ask = max(break_even_ask, min(ask, cap))
    ask = max(0.05, ask)
    from run_trace import emit
    trace = getattr(region, '_run_trace', None)
    arrival_event_id = (trace.shipment_event_id(shipment_id, 'arrival')
                        if trace is not None
                        and hasattr(trace, 'shipment_event_id') else None)
    if shipment_id is None:
        arrival_status = 'unlinked_legacy_cargo'
    elif arrival_event_id is None:
        arrival_status = 'arrival_trace_missing'
    else:
        arrival_status = 'linked_to_shipment_arrival'
    quote_event_id = emit(
         region, kind='import_delivered_quote', record_class='calculation',
         subject={'type': 'tile', 'id': region.name, 'good': good.name,
                  'seller_id': trader.id, 'shipment_id': shipment_id},
         metric_id='goods.delivered_quote', unit='local_currency_per_unit',
         after=ask, formula_id='market.import_ask.landed_cost.v2',
         cause_event_ids=[arrival_event_id] if arrival_event_id is not None else None,
         inputs={'source_tile': src_region.name if src_region is not None else None,
                 'shipment_id': shipment_id,
                 'arrival_event_id': arrival_event_id,
                 'arrival_evidence_status': arrival_status,
                 'owner_trader_id': trader.id,
                 'source_cost_status': source_cost_status,
                 'source_unit_cost': source_unit_cost,
                 'quote_cost_basis_unit_cost': cost_home,
                 'quote_cost_basis': quote_cost_basis,
                 'freight_per_unit': freight_per_unit,
                 'landed_cost_source_currency': landed_cost_source,
                 'landed_cost_destination_currency': landed_cost_destination,
                 'source_currency': source_currency,
                 'fx_source_to_destination_rate': fx_source_to_destination,
                 'fx_valuation_method': fx_method,
                 'margin': margin,
                 'tariff': tariff, 'drawback': drawback,
                 'effective_tariff': effective_tariff,
                 'denominator': denom, 'break_even_ask': break_even_ask,
                 'uncapped_ask': uncapped_ask,
                 'destination_price_cap_binding': cap_binding,
                 'destination_price_cap_below_break_even': cap_below_break_even,
                 'destination_price_cap': cap,
                 'destination_reference': dest_price,
                 'minimum_import_margin': region.IMPORT_MARGIN_MIN,
                 'currency': region.home_currency})
    return (ask, quote_event_id) if return_event_id else ask


def record_paid_price(region, good, turn, quantity, paid, event_id=None):
    """One dated VWAP per good/turn, merging both food auctions by paid units."""
    if quantity <= 0:
        return
    history = region.__dict__.setdefault('_paid_price_observations', {}).setdefault(good, [])
    window = max(1, int(getattr(region, 'price_observation_window', 12)))
    history[:] = [row for row in history if 0 <= turn - row['turn'] < window]
    if history and history[-1]['turn'] == turn:
        history[-1]['quantity'] += quantity
        history[-1]['paid'] += paid
    else:
        history.append({'turn': int(turn), 'quantity': quantity, 'paid': paid})
    if event_id:
        history[-1].setdefault('cause_event_ids', []).append(event_id)


def _buyer_afford_cap(region, good, buyers, demand_ratio):
    """75th-percentile affordable unit price over the tile's full target population
    when demand > supply (avoids selection bias from pre-filtered high-cash bidders)."""
    if demand_ratio <= 1.0 or not buyers:
        return None
    food_p = max(0.01, float(region.recipes.get(Goods.food, {}).get('price', getattr(region, 'food_price', 1.0) or 1.0)))
    agents = getattr(region, 'agents', ()) or ()
    caps = []
    if good in (Goods.wood, Goods.coal, Goods.furniture, Goods.cloth, Goods.tools):
        for a in agents:
            if (not getattr(a, 'alive', True) or getattr(a, 'is_government', False)
                    or getattr(a, 'is_corporation', False) or getattr(a, 'is_trader', False)):
                continue
            caps.append(max(0.0, float(getattr(a, 'cash', 0.0)) - 2.0 * food_p))
    elif good in (Goods.wool, Goods.iron_ore, Goods.iron, Goods.cotton, Goods.nitrates):
        for a in agents:
            if (not getattr(a, 'alive', True) or getattr(a, 'is_government', False)
                    or getattr(a, 'is_trader', False)):
                continue
            out_rec = region.recipes.get(getattr(a, 'output', None), {})
            if out_rec.get('input') != good:
                continue
            cap = max(0.0, float(getattr(a, 'cash', 0.0)))
            units = float(out_rec.get('numInput', 0) or 0)
            out_u = float(out_rec.get('production', 0) or 0)
            if units > 0 and out_u > 0:
                payroll = max(0.0, float(getattr(a, 'wage', 0.0) or 0.0) * len(getattr(a, 'employees', ()) or ()))
                ceiling = max(0.0, (out_u * float(out_rec.get('price', 0.0) or 0.0) - payroll) / units)
                cap = min(cap, ceiling)
            caps.append(cap)
        if not caps:
            for row in buyers:
                caps.append(max(0.0, float(getattr(row['agent'], 'cash', 0.0))))
    else:
        for a in agents:
            if (not getattr(a, 'alive', True) or getattr(a, 'is_government', False)
                    or getattr(a, 'is_corporation', False) or getattr(a, 'is_trader', False)):
                continue
            if float(getattr(a, 'consumption_multiplier', 1.0) or 1.0) <= 1.05 and not getattr(a, 'is_lord', False):
                continue
            caps.append(max(0.0, float(getattr(a, 'cash', 0.0)) - 2.0 * food_p))
    if not caps:
        return None
    caps.sort()
    idx = len(caps) - 1 if len(caps) < 4 else min(len(caps) - 1, (len(caps) * 3) // 4)
    return max(0.5, caps[idx])


def update_price_ref(region, good, demand_ratio, *, local_asks=None,
                     imported_asks=None, bids=None, cause_event_ids=None,
                     max_affordable_bid=None):
    """Bounded move-toward-target price reference WITH demand-gated supply scarcity."""
    from run_trace import emit
    ref = region._price_ref[good]
    old_ref = ref
    old_display_price = region.recipes.get(good, {}).get('price', ref)
    inflation = 0.25 * math.tanh(demand_ratio - 1.0)
    maxinv = region.recipes.get(good, {}).get('maxinv', 10)
    producers = [a for a in region.agents
                 if a.output == good and not getattr(a, 'is_trader', False)]
    if producers:
        avg_inv = sum(a.inv_get(good, 0) for a in producers) / len(producers)
    else:
        avg_inv = 0.0
    raw_scarcity = max(-0.6, min(1.0, 1.0 - avg_inv / max(0.1, maxinv * 0.5)))
    if raw_scarcity > 0.0:
        scarcity = raw_scarcity * max(0.0, min(1.0, (demand_ratio - 1.0) / 0.50))
    else:
        scarcity = raw_scarcity * max(0.0, min(1.0, 1.15 - demand_ratio))

    influence = inflation + 0.30 * scarcity
    influence = max(-0.35, min(0.50, influence))
    target = ref * (1.0 + influence)
    blended = ref + (target - ref) * 0.25
    ref = blended
    turn = int(getattr(region, '_last_turn', 0) or 0)
    half_life = max(.01, float(getattr(region, 'price_observation_half_life', 3.0)))
    window = max(1, int(getattr(region, 'price_observation_window', 12)))
    observations = [dict(row) for row in getattr(region, '_paid_price_observations', {}).get(good, [])
                    if 0 <= turn - row['turn'] < window and row['quantity'] > 0]
    recent = [row['paid'] / row['quantity'] for row in observations]
    weights = [2 ** (-(turn - row['turn']) / half_life) for row in observations]
    recent_event_ids = [ident for row in observations for ident in row.get('cause_event_ids', ())]
    sample_mean = None
    sample_blend = .3 * max(weights, default=0.0)
    if recent:
        sample_mean = sum(price * weight for price, weight in zip(recent, weights)) / sum(weights)
        ref = (1 - sample_blend) * ref + sample_blend * sample_mean
    down_clamp = 0.88 if bool(getattr(region, 'era1_2_tech_enabled', False)) else 0.9125
    ref = max(old_ref * down_clamp, min(old_ref * 1.125, ref))
    if max_affordable_bid is not None and max_affordable_bid > 0.0 and ref > max_affordable_bid:
        ref = min(ref, max(max_affordable_bid, old_ref * 0.95))
    after_vwap = ref
    r = region.recipes.get(good, {})
    from abundance import enabled as abundance_enabled
    low_floor = bool(getattr(region, 'era1_2_tech_enabled', False))
    market_floor = (0.01 if low_floor else 0.1) if abundance_enabled(region) else None
    cost_floor = 0.01 if low_floor else 1.0
    input_good = r.get('input') if r.get('numInput', 0) > 0 else None
    input_price = (region.recipes[input_good]['price'] if input_good is not None
                   and r.get('production', 0) > 0 else None)
    if r.get('numInput', 0) > 0 and r.get('production', 0) > 0:
        cost_floor = max(0.01 if low_floor else 0.1, (r['numInput'] * input_price)
                         / r['production'])
    if market_floor is not None:
        cost_floor = market_floor
    ref = max(cost_floor, ref)
    bank_ref = getattr(region, 'bank', None)
    bpi = float(getattr(bank_ref, 'base_price_index', 0.0) or 0.0) if bank_ref is not None else 0.0
    ppi = float(getattr(bank_ref, 'prev_price_index', 0.0) or 0.0) if bank_ref is not None else 0.0
    cpi_scale = max(1.0, ppi / bpi) if (bpi > 0.0 and ppi > 0.0) else 1.0
    price_cap = 100.0 * cpi_scale
    base_floor = 0.01 if low_floor else 0.1
    price_floor = max(1e-4, base_floor * min(1.0, ppi / bpi)) if (bpi > 0.0 and ppi > 0.0) else base_floor
    ref = max(price_floor, min(price_cap, ref))
    region._price_ref[good] = ref
    if good in region.recipes:
        region.recipes[good]['price'] = ref
    price_cause_ids = list(recent_event_ids)
    for event_id in cause_event_ids or ():
        if event_id is not None and event_id not in price_cause_ids:
            price_cause_ids.append(event_id)
    emit(region, kind='market_price_update', record_class='calculation',
         subject={'type': 'tile', 'id': region.name, 'good': good.name},
         metric_id='goods.price', unit='local_currency_per_unit',
         before=old_display_price, after=ref, formula_id='market.reference.v2',
         cause_event_ids=price_cause_ids,
         inputs={'demand_ratio': demand_ratio, 'local_asks': local_asks,
                 'imported_asks': imported_asks, 'bids': bids,
                 'prior_reference': old_ref,
                 'market_floor': market_floor,
                 'producer_count': len(producers), 'average_producer_inventory': avg_inv,
                 'max_inventory': maxinv, 'scarcity': scarcity,
                 'inflation_term': inflation, 'bounded_influence': influence,
                 'target': target, 'move_blend': blended,
                 'recent_market_price_samples': list(recent),
                 'paid_observations': observations, 'observation_turn': turn,
                 'observation_half_life': half_life, 'observation_window': window,
                 'sample_weights': weights, 'sample_blend': sample_blend,
                 'recent_sample_mean': sample_mean, 'vwap': sample_mean,
                 'after_sample_blend': after_vwap, 'after_vwap': after_vwap,
                 'input_good': input_good.name if input_good is not None else None,
                 'input_price': input_price,
                 'input_quantity': r.get('numInput', 0),
                 'production_quantity': r.get('production', 0),
                 'input_cost_floor': cost_floor,
                 'prior_display_price': old_display_price,
                 'new_internal_reference': ref,
                 'price_basis': 'displayed_recipe_reference',
                 'currency': getattr(region, 'home_currency', None)},
         constraints={'active_floor': cost_floor if after_vwap < cost_floor else None,
                      'active_cap': price_cap if max(cost_floor, after_vwap) > price_cap else None})


def _group_zero_order_evidence(rows):
    groups = {}
    for row in rows:
        reason = row['reason']
        evidence = dict(row)
        del evidence['reason']
        groups.setdefault(reason, []).append(evidence)
    return [{'reason': reason, 'count': len(evidence), 'orders': evidence}
            for reason, evidence in sorted(groups.items())]


def gather_import_pool(region, good):
    """Return (pool, total) of pending import asks for *good*."""
    pend = getattr(region, 'pending_imports', None) or {}
    entries = pend.get(good)
    if not entries:
        return [], 0
    pool = []
    total = 0
    for e in entries:
        trader, qty = e[0], e[1]
        is_parked = e[2] if len(e) > 2 else False
        if qty > 0 and getattr(trader, 'is_trader', False):
            pool.append(list(e))
            total += qty
    return pool, total


def clear_discriminatory(region, good, ref, total_asks, total_bids,
                         imp_pool, agents, t, local_orders=None):
    """Clear one good, using the exact submitted local quantities when given."""
    from run_trace import emit
    book = []
    buyer_orders = {row['agent'].id: row for row in (local_orders or {}).get('buyers', ())}
    for row in buyer_orders.values():
        row['spent_cash'] = 0.0
    if local_orders is not None:
        for row in local_orders.get('sellers', ()):
            seller, qty = row['agent'], int(row['quantity'])
            if qty > 0 and getattr(seller, 'alive', True):
                book.append([float(row['limit_price']), qty, seller, False])
        buyer_order_event_ids = {
            row['agent'].id: row.get('quantity_event_id')
            for row in local_orders.get('buyers', ())}
        buyer_order_provenance = {row['agent'].id: {key: row[key] for key in ('order_id', 'plan_id', 'step_id') if key in row}
                                  for row in local_orders.get('buyers', ())}
        seller_order_event_ids = {
            row['agent'].id: row.get('quantity_event_id')
            for row in local_orders.get('sellers', ())}
    else:
        buyer_order_event_ids = {}
        buyer_order_provenance = {}
        seller_order_event_ids = {}
        for a in agents:
            if getattr(a, 'is_trader', False) or not getattr(a, 'alive', True):
                continue
            if a.output == good:
                qty = a.inventory[good.value]
                if good == Goods.food:
                    qty = max(0, qty - 2)
            else:
                qty = excess_non_producer_saleable(region, a, good)
            if qty > 0:
                book.append([calculate_ask_price(region, a, good, ref), qty, a, False])
    for item in imp_pool:
        trader, qty = item[0], item[1]
        ask, quote_event_id = import_ask_price(
            region, trader, good,
            shipment_id=item[3] if len(item) > 3 else None,
            source_unit_cost=item[4] if len(item) > 4 else None,
            freight_per_unit=item[5] if len(item) > 5 else 0.0,
            source_currency=item[6] if len(item) > 6 else None,
            source_cost_status=item[7] if len(item) > 7 else None,
            source_region_name=item[9] if len(item) > 9 else None,
            return_event_id=True)
        is_parked = item[2] if len(item) > 2 else False
        book.append([ask, qty, trader, True, is_parked,
                     *(item[3:] if len(item) > 3 else []), quote_event_id])
    book.sort(key=lambda o: o[0])

    bid_limits = {}
    if local_orders is not None:
        bid_rows = [row for row in local_orders.get('buyers', ())
                    if int(row['quantity']) > 0 and getattr(row['agent'], 'alive', True)]
        bid_rows.sort(key=lambda row: (-float(row['limit_price']), row['agent'].id))
        buyers = [row['agent'] for row in bid_rows]
        rem_bids = {row['agent'].id: int(row['quantity']) for row in bid_rows}
        bid_limits = {row['agent'].id: float(row['limit_price']) for row in bid_rows}
    else:
        if not hasattr(region, '_cached_hungry_sorted') or region._cached_hungry_turn != t:
            region._cached_hungry_sorted = sorted(
                agents, key=lambda a: a.hungry_steps, reverse=True)
            region._cached_hungry_turn = t
        buyers = [a for a in region._cached_hungry_sorted
                  if not getattr(a, 'military_unit_id', None)]
        if good != Goods.food:
            buyers.sort(key=lambda a: (
                0 if input_good(region, a) == good else (1 if getattr(a, 'is_trader', False) else 2),
                -getattr(a, 'hungry_steps', 0)
            ))
        bid_attr = f'bid_{good.name}'
        has_explicit_bids = any(hasattr(a, bid_attr) for a in buyers)
        rem_bids = {
            a.id: int(getattr(a, bid_attr, 0)) if has_explicit_bids else total_bids
            for a in buyers
        }
        if has_explicit_bids:
            buyers = [a for a in buyers if rem_bids.get(a.id, 0) > 0]

    cash_collected = 0.0
    opening_bids = dict(rem_bids)
    opening_cash = {a.id: a.cash for a in buyers}
    units = 0
    prices = []
    sale_event_ids = []
    settled_sales = []
    imp_units = 0
    imp_value = 0.0
    import_sales_by_source = {}
    bi = 0
    for b in book:
        ask, qty, seller, is_import = b[0], b[1], b[2], b[3]
        is_parked = b[4] if len(b) > 4 else False
        shipment_id = b[5] if len(b) > 5 else None
        source_unit_cost = b[6] if len(b) > 6 else None
        freight_per_unit = b[7] if len(b) > 7 else None
        source_currency = b[8] if len(b) > 8 else None
        source_cost_status = b[9] if len(b) > 9 else None
        source_shipment_id = b[10] if len(b) > 10 else shipment_id
        source_region = b[11] if len(b) > 11 else None
        route_history = list(b[12] if len(b) > 12 and b[12] else [])
        source_acquisitions = list(b[13] if len(b) > 13 and b[13] else [])
        seller_home_region = b[14] if len(b) > 14 else None
        import_quote_event_id = b[15] if len(b) > 15 else None
        seller_account_region = seller_home_region or region
        if qty <= 0 or units >= total_bids:
            continue
        remaining = qty
        if is_import:
            # Offers can precede meals or another lot's settlement. Recheck the
            # physical wallet before selling whole units from this offer.
            stock = (seller.parked_get(region.name, good) if is_parked
                     else seller.inventory_foreign[good.value])
            remaining = min(remaining, max(0, int(stock)))
        while remaining > 0 and units < total_bids and bi < len(buyers):
            buyer = buyers[bi]
            want = rem_bids.get(buyer.id, 0)
            if want <= 0 or buyer is seller:
                bi += 1
                continue
            bid_limit = bid_limits.get(buyer.id, float('inf'))
            if bid_limit + 1e-9 < ask:
                bi = len(buyers)
                break
            unit_price = (ask + bid_limit) / 2.0 if math.isfinite(bid_limit) else ask
            from economy.elite_plan_orders import spendable_cash
            order = buyer_orders.get(buyer.id, {})
            consumption = order.get('purpose') == OrderPurpose.CONSUMPTION
            available = max(0, buyer.cash) if consumption else spendable_cash(region, buyer)
            afford = int(available / unit_price) if unit_price > 0 else want
            take = min(remaining, want, max(0, afford), total_bids - units)
            if not is_import:
                take = min(take, int(max(0, seller.inv_get(good, 0))))
            if take <= 0:
                bi += 1
                continue
            cost = take * unit_price
            import_source_entry = None
            buyer_cash_before = buyer.cash
            seller_cash_before = seller.cash
            seller_wallet_before = _fx.fx_balance(seller, region.home_currency)
            gov_cash_before = region.gov.agent.cash if getattr(region, 'gov', None) is not None else None
            import_tariff_assessed = 0.0
            import_tariff_rebate = 0.0
            import_tariff_paid = 0.0
            government_cash_write_ids = []
            seller_cash_write_ids = []
            _public_write = begin_public_change(None, buyer)
            buyer.cash -= cost
            if buyer.id in buyer_orders:
                order['spent_cash'] += cost
            buyer_cash_write_ids = finish_public_change(
                _public_write, 'region_market:clear_discriminatory',
                inputs={'source_writer': 'region_market.py:clear_discriminatory:0454d7f101b16a8d:1',
                        'semantic_operation_id': locals().get('operation_id')})
            sold_source_acquisitions = []
            if is_import:
                if not getattr(seller, 'alive', True):
                    if getattr(region, 'gov', None) is not None:
                        _public_write = begin_public_change(None, region.gov.agent)
                        region.gov.agent.cash += cost
                        government_cash_write_ids = finish_public_change(
                            _public_write, 'region_market:clear_discriminatory',
                            inputs={'source_writer': 'region_market.py:clear_discriminatory:d06246a667e41f27:1',
                                    'semantic_operation_id': locals().get('operation_id')})
                        region.gov.record_income(t, 'import_escheat', cost)
                    if is_parked:
                        seller.parked_sub(region.name, good, take)
                    else:
                        seller.inventory_foreign[good.value] -= take
                elif getattr(seller, 'home_currency', None) == region.home_currency:
                    _public_write = begin_public_change(None, seller)
                    seller.cash += cost
                    if getattr(seller, 'is_trader', False):
                        seller._trader_revenue = float(getattr(seller, '_trader_revenue', 0.0)) + cost
                    finish_public_change(_public_write, 'region_market:clear_discriminatory',
                                         inputs={'source_writer': 'region_market.py:clear_discriminatory:0b380e307d584026:1', 'semantic_operation_id': locals().get('operation_id')})
                    if is_parked:
                        seller.parked_sub(region.name, good, take)
                    else:
                        seller.inventory_foreign[good.value] -= take
                else:
                    from economy.trade_costs import import_tariff_terms
                    tau, drawback, _effective_tariff = import_tariff_terms(
                        region, getattr(seller, 'home_currency', None))
                    trader_share = cost * (1.0 - tau)
                    tariff_share = cost * tau
                    rebate = tariff_share * drawback
                    gov_share = tariff_share - rebate
                    import_tariff_assessed = tariff_share
                    import_tariff_rebate = rebate
                    import_tariff_paid = gov_share
                    _fx.fx_add(seller, region.home_currency, trader_share + rebate)
                    if gov_share > 0:
                        region.gov.receive_tariff(t, gov_share, region=region)
                    if is_parked:
                        seller.parked_sub(region.name, good, take)
                    else:
                        seller.inventory_foreign[good.value] -= take
                imp_units += take
                imp_value += cost
                source_name = (getattr(source_region, 'name', source_region)
                               or getattr(seller, 'home_region', None))
                source_key = (str(source_name) if source_name is not None
                              else '__unattributed__')
                import_source_entry = import_sales_by_source.setdefault(
                    source_key, {'quantity': 0, 'value': 0.0, 'event_ids': []})
                import_source_entry['quantity'] += int(take)
                import_source_entry['value'] += float(cost)
                if shipment_id is not None:
                    found_lot = False
                    for lot in getattr(seller, 'import_lots', []):
                        if lot.get('shipment_id') == shipment_id:
                            lot['quantity'] = max(0, int(lot.get('quantity', 0)) - take)
                            from economy.inventory_provenance import consume_acquisition_links
                            sold_source_acquisitions = consume_acquisition_links(
                                lot.get('source_acquisitions', []), take)
                            found_lot = True
                            break
                    if not found_lot:
                        from economy.inventory_provenance import consume_acquisition_links
                        sold_source_acquisitions = consume_acquisition_links(
                            source_acquisitions, take)
                else:
                    from economy.inventory_provenance import consume_acquisition_links
                    sold_source_acquisitions = consume_acquisition_links(
                        source_acquisitions, take)
            else:
                _public_write = begin_public_change(None, seller)
                seller.cash += cost
                seller_cash_write_ids = finish_public_change(
                    _public_write, 'region_market:clear_discriminatory',
                    inputs={'source_writer': 'region_market.py:clear_discriminatory:dafda35ea968557f:1',
                            'semantic_operation_id': locals().get('operation_id')})
                seller.inventory[good.value] -= take

            exported_acquisition_qty = 0
            if getattr(buyer, 'is_trader', False) and not consumption:
                if good == Goods.transport:
                    buyer.inv_add(good, take)
                elif good != Goods.food:
                    old_q = buyer.inv_get(good, 0)
                    old_c = buyer.cost_get(good, 0)
                    total_q = old_q + take
                    buyer.cost_set(good, ((old_q * old_c + take * unit_price)
                                          / total_q) if total_q > 0 else unit_price)
                    buyer.inventory_export[good.value] += take
                    exported_acquisition_qty = take
                else:
                    food_needed = max(0, household_demand(buyer, region)['target'] - buyer.inv_get(good, 0))
                    keep = min(food_needed, take)
                    buyer.inv_add(good, keep)
                    if take - keep > 0:
                        export = take - keep
                        old_q = buyer.inv_get(good, 0)
                        old_c = buyer.cost_get(good, 0)
                        total_q = old_q + export
                        buyer.cost_set(good, ((old_q * old_c + export * unit_price)
                                              / total_q) if total_q > 0 else unit_price)
                        buyer.inventory_export[good.value] += export
                        exported_acquisition_qty = export
            else:
                old_q = buyer.inv_get(good, 0)
                old_c = buyer.cost_get(good, 0)
                total_q = old_q + take
                buyer.cost_set(good, ((old_q * old_c + take * unit_price)
                                      / total_q) if total_q > 0 else unit_price)
                buyer.inv_add(good, take)
                if good == Goods.food:
                    buyer.food_purchased += int(take)
            seller_cash_receipt = float(seller.cash - seller_cash_before)
            seller_wallet_receipt = float(
                _fx.fx_balance(seller, region.home_currency) - seller_wallet_before)
            seller_receipt_amount = seller_cash_receipt + seller_wallet_receipt
            shipment_cost_detail = {}
            if is_import:
                cost_currency = source_currency or getattr(seller, 'home_currency', None)
                from economy.inventory_provenance import source_to_destination_rate
                fx_source_to_destination, fx_valuation_method = source_to_destination_rate(
                    region, source_region, cost_currency)
                if fx_source_to_destination is None:
                    # Match the explicit parity fallback used to make legacy lots quotable.
                    fx_source_to_destination = 1.0
                    fx_valuation_method = 'parity_assumed_no_bilateral_rate'
                source_cost_destination_currency = (
                    float(source_unit_cost) * fx_source_to_destination
                    if source_unit_cost is not None else None)
                freight_destination_currency = (
                    float(freight_per_unit) * fx_source_to_destination
                    if freight_per_unit is not None else None)
                landed_cost_source_currency = (
                    float(source_unit_cost) + float(freight_per_unit)
                    if source_unit_cost is not None and freight_per_unit is not None else None)
                landed_cost_destination_currency = (
                    landed_cost_source_currency * fx_source_to_destination
                    if landed_cost_source_currency is not None else None)
                fx_basis = {
                    'source_home_buy_rate_inverse': 'source_desk_current_buy_quote',
                    'destination_home_buy_rate': 'destination_desk_current_buy_quote',
                    'same_currency': 'same_currency_no_conversion',
                    'parity_assumed_no_bilateral_rate': 'explicit_parity_fallback',
                }.get(fx_valuation_method, 'bilateral_desk_quote')
                shipment_cost_detail = {
                    'destination_currency': region.home_currency,
                    'destination_paid_unit_price': float(unit_price),
                    'source_cost_currency': cost_currency,
                    'source_cost_destination_currency': source_cost_destination_currency,
                    'freight_destination_currency': freight_destination_currency,
                    'landed_cost_source_currency': landed_cost_source_currency,
                    'landed_cost_destination_currency': landed_cost_destination_currency,
                    'fx_source_to_destination_rate': fx_source_to_destination,
                    'fx_valuation_method': fx_valuation_method,
                    'fx_valuation_basis': fx_basis,
                    'import_tariff_assessed': import_tariff_assessed,
                    'import_tariff_rebate': import_tariff_rebate,
                    'import_tariff_paid': import_tariff_paid,
                    'import_tariff_assessed_per_unit': import_tariff_assessed / take,
                    'import_tariff_rebate_per_unit': import_tariff_rebate / take,
                    'import_tariff_paid_per_unit': import_tariff_paid / take,
                    'seller_net_receipt': seller_receipt_amount,
                    'seller_net_receipt_per_unit': seller_receipt_amount / take,
                    'trader_landed_margin_per_unit': (
                        seller_receipt_amount / take - landed_cost_destination_currency
                        if landed_cost_destination_currency is not None else None),
                }
            cash_collected += cost
            sale_id = emit(region, kind='paid_market_sale', record_class='transfer',
                           subject={'type': 'tile', 'id': region.name, 'good': good.name},
                           metric_id='goods.sold', unit='units', before=0, after=take,
                           cause_event_ids=[event_id for event_id in (
                               buyer_order_event_ids.get(buyer.id),
                               seller_order_event_ids.get(seller.id),
                               import_quote_event_id if is_import else None)
                               if event_id is not None],
                           inputs={'buyer_id': buyer.id, 'seller_id': seller.id,
                                   'imported': is_import, 'parked': is_parked,
                                   'shipment_id': shipment_id,
                                   'source_shipment_id': source_shipment_id,
                                   'source_region': source_region,
                                   'source_unit_cost': source_unit_cost,
                                   'freight_per_unit': freight_per_unit,
                                   'source_currency': source_currency,
                                   'source_cost_status': source_cost_status,
                                   'route_history': route_history,
                                   'source_acquisitions': sold_source_acquisitions,
                                   'unit_price': unit_price, 'total_paid': cost,
                                   'order_purpose': str(order['purpose']) if order.get('purpose') is not None else None,
                                   **shipment_cost_detail,
                                   'buyer_cash_before': buyer_cash_before,
                                   'buyer_cash_after': buyer.cash,
                                   'seller_cash_delta': seller.cash - seller_cash_before,
                                   'seller_local_wallet_delta':
                                   seller_wallet_receipt,
                                   'seller_account_tile': seller_account_region.name,
                                   'government_cash_delta':
                                   region.gov.agent.cash - gov_cash_before
                                   if gov_cash_before is not None else None})
            if sale_id is not None:
                sale_event_ids.append(sale_id)
                if import_source_entry is not None:
                    import_source_entry['event_ids'].append(sale_id)
            if (getattr(buyer, 'is_government', False)
                    and not (is_import and not getattr(seller, 'alive', True)
                             and getattr(region, 'gov', None) is not None
                             and region.gov.agent is buyer)):
                _trace_government_market_purchase(
                    region, buyer, seller, good=good, quantity=take,
                    unit_price=unit_price, amount=cost, turn=t,
                    sale_event_id=sale_id,
                    buyer_cash_before=buyer_cash_before,
                    buyer_cash_after=buyer.cash,
                    seller_cash_before=seller_cash_before,
                    seller_cash_after=seller.cash,
                    imported=is_import,
                    public_write_event_ids=buyer_cash_write_ids)
            if (is_import and not getattr(seller, 'alive', True)
                    and getattr(region, 'gov', None) is not None):
                _trace_government_market_receipt(
                    region, recipient=region.gov.agent, payer=buyer,
                    good=good, quantity=take, amount=cost, turn=t,
                    sale_event_id=sale_id,
                    recipient_cash_before=gov_cash_before,
                    recipient_cash_after=region.gov.agent.cash,
                    payer_cash_before=buyer_cash_before,
                    payer_cash_after=buyer.cash,
                    public_write_event_ids=government_cash_write_ids,
                    kind='government_import_escheat_received',
                    operation_type='government_import_escheat_received',
                    receipt_reason='proceeds_from_dead_import_seller')
            elif (not is_import and getattr(region, 'gov', None) is not None
                  and region.gov.agent is seller):
                _trace_government_market_receipt(
                    region, recipient=seller, payer=buyer, good=good,
                    quantity=take, amount=cost, turn=t,
                    sale_event_id=sale_id,
                    recipient_cash_before=seller_cash_before,
                    recipient_cash_after=seller.cash,
                    payer_cash_before=buyer_cash_before,
                    payer_cash_after=buyer.cash,
                    public_write_event_ids=seller_cash_write_ids,
                    kind='government_market_sale_receipt',
                    operation_type='government_market_sale_receipt',
                    receipt_reason='government_sold_local_inventory')
            settled_sales.append({'event_id':sale_id,'quantity':take})
            emit(region, kind='paid_market_unit_price', record_class='observation',
                 subject={'type': 'tile', 'id': region.name, 'good': good.name},
                 metric_id='goods.transaction_price', unit='local_currency_per_unit',
                 after=unit_price, cause_event_ids=[sale_id] if sale_id else [],
                 inputs={'quantity': take, 'total_paid': cost,
                         'buyer_id': buyer.id, 'seller_id': seller.id,
                         'imported': is_import, 'currency': region.home_currency})
            units += take
            prices.extend([unit_price] * int(take))
            trade_events = getattr(region, 'market_trade_events', [])
            trade_events.append({'turn': int(t), 'good': good.name, 'buyer_id': buyer.id,
                                 'seller_id': seller.id, 'quantity': int(take),
                                 'unit_price': float(unit_price), 'total_paid': float(cost),
                                 'imported': bool(is_import),
                                 'shipment_id': shipment_id,
                                 'source_shipment_id': source_shipment_id,
                                 'source_region': source_region,
                                 'source_unit_cost': source_unit_cost,
                                 'freight_per_unit': freight_per_unit,
                                 'source_currency': source_currency,
                                 'source_cost_status': source_cost_status,
                                 'seller_account_tile': seller_account_region.name,
                                 **shipment_cost_detail,
                                 'route_history': route_history,
                                 'source_acquisitions': sold_source_acquisitions})
            region.market_trade_events = trade_events[-500:]
            from economy.actor_accounts import record as record_economic_event
            economic_event = record_economic_event(
                region, 'spot_sale', turn=t, payer_id=buyer.id,
                recipient_id=seller.id, good=good, quantity=take,
                amount=cost, source_id=sale_id,
                detail={**buyer_order_provenance.get(buyer.id, {}),
                        'unit_price': unit_price, 'imported': bool(is_import),
                        'order_purpose': order.get('purpose'),
                        'parked': bool(is_parked), 'shipment_id': shipment_id,
                        'source_unit_cost': source_unit_cost,
                        'freight_per_unit': freight_per_unit,
                        'source_currency': source_currency,
                        'source_cost_status': source_cost_status,
                        **shipment_cost_detail,
                        'source_shipment_id': source_shipment_id,
                        'source_region': source_region,
                        'seller_account_tile': seller_account_region.name,
                        'route_history': route_history,
                        'source_acquisitions': sold_source_acquisitions,
                        'seller_receipt': seller_receipt_amount,
                        'cash_receipt': seller_cash_receipt,
                        'wallet_receipt': seller_wallet_receipt,
                        'government_receipt':
                            (region.gov.agent.cash - gov_cash_before)
                            if gov_cash_before is not None else 0.0})
            receipt_journal_refs = []
            if seller_cash_receipt > 0 and seller_account_region is not region:
                cash_receipt_id = (
                    f'market-cash-receipt:{int(t)}:{region.name}:'
                    f'{economic_event["id"]}')
                cash_event = record_economic_event(
                    seller_account_region, 'market_sale_cash_receipt', turn=t,
                    recipient_id=seller.id, amount=seller_cash_receipt,
                    asset_id=cash_receipt_id, source_id=economic_event['id'],
                    currency=region.home_currency,
                    detail={'transfer_id': cash_receipt_id,
                            'sale_event_id': economic_event['id'],
                            'trace_event_id': sale_id,
                            'payment_kind': 'market_sale',
                            'tender': 'hand_cash',
                            'seller_id': seller.id, 'buyer_id': buyer.id,
                            'good': good.name, 'quantity': int(take),
                            'unit_price': float(unit_price),
                            'total_paid': float(cost),
                            'cash_receipt': seller_cash_receipt,
                            'currency': region.home_currency,
                            'settlement_region': region.name})
                receipt_journal_refs.append(
                    {'tile': seller_account_region.name,
                     'event_id': cash_event['id']})
            if seller_wallet_receipt > 0:
                wallet_transfer_id = (
                    f'market-wallet-receipt:{int(t)}:{region.name}:'
                    f'{economic_event["id"]}')
                wallet_event = record_economic_event(
                    seller_account_region, 'wallet_transfer_in', turn=t,
                    recipient_id=seller.id, amount=seller_wallet_receipt,
                    asset_id=wallet_transfer_id, source_id=economic_event['id'],
                    currency=region.home_currency,
                    detail={'transfer_id': wallet_transfer_id,
                            'sale_event_id': economic_event['id'],
                            'trace_event_id': sale_id,
                            'payment_kind': 'imported_market_sale',
                            'tender': 'destination_currency_wallet',
                            'seller_id': seller.id, 'buyer_id': buyer.id,
                            'good': good.name, 'quantity': int(take),
                            'unit_price': float(unit_price),
                            'total_paid': float(cost),
                            'seller_cash_receipt': seller_cash_receipt,
                            'wallet_receipt': seller_wallet_receipt,
                            'currency': region.home_currency,
                            'settlement_region': region.name})
                receipt_journal_refs.append(
                    {'tile': seller_account_region.name,
                     'event_id': wallet_event['id']})
            emit(region, kind='market_seller_receipt_posted',
                 record_class='transfer', phase='trade',
                 subject={'type': 'agent', 'id': seller.id,
                          'tile': seller_account_region.name},
                 metric_id='trade.market_seller_settlement',
                 unit=region.home_currency,
                 cause_event_ids=[sale_id] if sale_id else [],
                 inputs={'sale_event_id': economic_event['id'],
                         'destination_tile': region.name,
                         'seller_account_tile': seller_account_region.name,
                         'seller_id': seller.id, 'buyer_id': buyer.id,
                         'good': good.name, 'quantity': int(take),
                         'cash_receipt': seller_cash_receipt,
                         'wallet_receipt': seller_wallet_receipt,
                         'currency': region.home_currency,
                         'receipt_journal_refs': receipt_journal_refs})
            if exported_acquisition_qty > 0:
                from economy.inventory_provenance import record_trader_acquisition
                record_trader_acquisition(
                    buyer, good, exported_acquisition_qty, unit_price, economic_event,
                    source_region=region.name, source_seller_id=seller.id,
                    source_currency=region.home_currency,
                    purchase_trace_event_id=sale_id,
                    parent_shipment_id=shipment_id,
                    parent_source_shipment_id=source_shipment_id)
            remaining -= take
            rem_bids[buyer.id] = want - take
            if buyer.cash < unit_price or rem_bids[buyer.id] <= 0:
                bi += 1
    region._auction_import_sales[good] = (imp_units, imp_value)
    if good == Goods.food:
        lowest_ask = min((row[0] for row in book), default=None)
        for buyer in buyers:
            submitted = opening_bids.get(buyer.id, 0)
            unfilled = rem_bids.get(buyer.id, 0)
            if submitted <= 0:
                continue
            reason = ('filled' if unfilled == 0 else 'no_food_offered' if lowest_ask is None else
                      'below_seller_price' if bid_limits.get(buyer.id, float('inf')) < lowest_ask else
                      'cash_exhausted' if buyer.cash < lowest_ask else 'outbid_or_stock_exhausted')
            emit(region, kind='food_purchase_result', record_class='calculation', phase='trade',
                 subject={'type': 'tile', 'id': region.name, 'buyer_id': buyer.id, 'good': good.name},
                 metric_id='goods.food_purchase_fill', unit='units', after=submitted - unfilled,
                 formula_id='market.food_fill.v1',
                 cause_event_ids=([buyer_order_event_ids[buyer.id]]
                                  if buyer_order_event_ids.get(buyer.id) else None),
                 inputs={'submitted': submitted, 'unfilled': unfilled, 'reason': reason,
                         'cash_before': opening_cash[buyer.id], 'cash_after': buyer.cash,
                         'unit_limit': bid_limits.get(buyer.id), 'lowest_ask': lowest_ask,
                         'order_purpose': (str(buyer_orders[buyer.id]['purpose'])
                                           if buyer_orders.get(buyer.id, {}).get('purpose') is not None else None)})
    region.__dict__.setdefault('_auction_import_sales_by_source', {})
    region.__dict__.setdefault('_auction_import_sale_trace_ids', {})
    region._auction_import_sales_by_source[good] = import_sales_by_source
    realized = cash_collected / units if units else ref
    if units > 0:
        emit(region, kind='market_transaction_vwap', record_class='calculation',
             subject={'type': 'tile', 'id': region.name, 'good': good.name},
             metric_id='goods.transaction_vwap', unit='local_currency_per_unit',
             after=cash_collected / units,
             formula_id='market.transaction_vwap.v1',
             cause_event_ids=sale_event_ids,
             inputs={'total_paid': cash_collected, 'quantity': units,
                     'currency': region.home_currency})
    summary_id = emit(region, kind='market_clearing_summary', record_class='calculation',
                      subject={'type': 'tile', 'id': region.name, 'good': good.name},
                      metric_id='goods.sold', unit='units', after=units,
                      formula_id='market.discriminatory_clear.v2',
                      inputs={'offered_asks': total_asks, 'submitted_bids': total_bids,
                              'cash_collected': cash_collected, 'import_units': imp_units,
                              'import_value': imp_value, 'realized_or_reference_price': realized,
                              'no_paid_sale': not bool(prices),'settled_sales':settled_sales},
                      cause_event_ids=sale_event_ids)
    record_paid_price(region, good, t, units, cash_collected, summary_id)
    if summary_id is not None:
        region._auction_import_sale_trace_ids[good] = summary_id
        recent_ids = region.__dict__.setdefault('_trade_price_event_ids', {}).setdefault(good, [])
        recent_ids.append(summary_id)
        del recent_ids[:-12]
    return units, cash_collected, realized


def price_decay(region, good, *, cause_event_ids=None):
    from run_trace import emit
    r = region.recipes[good]
    before = r['price']
    low_floor = bool(getattr(region, 'era1_2_tech_enabled', False))
    cost_to_make = 0.01 if low_floor else 1.0
    input_good = r.get('input') if r.get('numInput', 0) > 0 else None
    input_price = (region.recipes[input_good]['price'] if input_good is not None
                   and r.get('production', 0) > 0 else None)
    if r.get('numInput', 0) > 0 and r.get('production', 0) > 0:
        cost_to_make = max(0.01 if low_floor else 0.0, (r['numInput'] * input_price) / r['production'])
    from abundance import enabled
    market_floor = (0.01 if low_floor else 0.1) if enabled(region) else None
    if market_floor is not None:
        cost_to_make = market_floor
    prior_ref = region._price_ref.get(good)
    if r['price'] > cost_to_make * 1.05:
        r['price'] = max(cost_to_make, r['price'] * 0.95)
    r['price'] = max(cost_to_make, r['price'])
    region._price_ref[good] = r['price']
    emit(region, kind='market_price_decay', record_class='calculation',
         subject={'type': 'tile', 'id': region.name, 'good': good.name},
         metric_id='goods.price', unit='local_currency_per_unit',
         before=before, after=r['price'], formula_id='market.decay.v1',
         cause_event_ids=cause_event_ids,
         inputs={'prior_display_price': before, 'market_floor': market_floor,
                 'prior_internal_reference': prior_ref,
                 'new_internal_reference': r['price'],
                 'trigger': 'no_bids_and_no_asks', 'threshold_multiplier': 1.05,
                 'decay_factor': 0.95, 'input_cost_floor': cost_to_make,
                 'input_good': input_good.name if input_good is not None else None,
                 'input_price': input_price,
                 'input_quantity': r.get('numInput', 0),
                 'production_quantity': r.get('production', 0),
                 'price_basis': 'displayed_recipe_reference',
                 'currency': getattr(region, 'home_currency', None)},
         constraints={'active_floor': cost_to_make if r['price'] == cost_to_make else None})


def set_price(region, demand_ratio, good):
    from run_trace import emit
    r = region.recipes[good]
    price = r['price']
    before = price
    fundamental_cost = 1.0
    input_good = r.get('input') if r.get('numInput', 0) > 0 else None
    input_price = (region.recipes[input_good]['price'] if input_good is not None
                   and r.get('production', 0) > 0 else None)
    if r.get('numInput', 0) > 0 and r.get('production', 0) > 0:
        fundamental_cost = (r['numInput'] * input_price) / r['production']
    food_price = region.food_price
    living_cost_floor = (4 * food_price) / max(1, r.get('production', 1))

    def lerp(a, b, t):
        return a + (b - a) * t

    if demand_ratio >= 1:
        clamped_ratio = min(5.0, demand_ratio - 1)
        price *= lerp(1.01, 1.20, clamped_ratio / 5.0)
    elif demand_ratio < 0.2:
        price *= lerp(0.90, 0.95, demand_ratio / 0.2)
    elif demand_ratio < 0.5:
        price *= lerp(0.95, 1.0, (demand_ratio - 0.2) / 0.3)
    low_floor = bool(getattr(region, 'era1_2_tech_enabled', False))
    min_price_floor = (max(0.01, fundamental_cost * 1.10) if r.get('numInput', 0) > 0 else 0.01) if low_floor else (fundamental_cost * 1.10 if r.get('numInput', 0) > 0 else max(living_cost_floor, 0.10))
    price = max(min_price_floor, price, 0.01 if low_floor else 0.1)
    if good == Goods.transport:
        price = min(price, max(min_price_floor, (50.0 if low_floor else 25.0) * max(1.0, float(food_price))))
    r['price'] = price
    emit(region, kind='transport_price_update', record_class='calculation',
         subject={'type': 'tile', 'id': region.name, 'good': good.name},
         metric_id='goods.price', unit='local_currency_per_unit',
         before=before, after=price, formula_id='market.transport.v1',
         inputs={'prior_display_price': before, 'demand_ratio': demand_ratio,
                 'fundamental_cost': fundamental_cost, 'food_price': food_price,
                 'living_cost_floor': living_cost_floor,
                 'input_good': input_good.name if input_good is not None else None,
                 'input_price': input_price,
                 'input_quantity': r.get('numInput', 0),
                 'production_quantity': r.get('production', 1),
                 'currency': region.home_currency},
         constraints={'min_price_floor': min_price_floor})
    return price


def _trace_government_food_purchase(region, seller, *, quantity, unit_price,
                                   turn, government_cash_before,
                                   government_cash_after, seller_cash_before,
                                   seller_cash_after, seller_food_before,
                                   seller_food_after, public_food_before,
                                   public_food_after, emergency_surplus):
    """Record the exact cash and stock legs of a public food purchase."""
    from finance_trace import account_ref, emit_treasury_leg, transfer_contract

    owner = getattr(region, 'owner_nation', None)
    currency = (getattr(owner, 'currency', None)
                or getattr(region, 'home_currency', None) or 'local_currency')
    clock = getattr(region, '_collective_trace_clock', {}) or {}
    sequence = int(clock.get('next', 0))
    operation_id = f'government-food-purchase:{region.name}:{int(turn)}:{sequence}'
    government = region.gov
    amount = float(quantity) * float(unit_price)
    payer = account_ref(
        'government_treasury', government.name, currency,
        nation_id=getattr(owner, 'name', None),
        subaccount='government_agent.cash',
        balance_before=government_cash_before,
        balance_after=government_cash_after,
        balance_scope='government_agent.cash')
    payee = account_ref(
        'agent', seller.id, currency,
        balance_before=seller_cash_before, balance_after=seller_cash_after,
        balance_scope='cash')
    contract = transfer_contract(
        operation_id, 'government_food_purchase', side='payer', amount=amount,
        amount_currency=currency, payer_account=payer, payee_account=payee,
        local_cash_leg_amount=amount, local_cash_leg_currency=currency,
        counterparty_leg_status='seller_cash_balance_captured',
        mutation_reference={'turn': int(turn), 'tile': region.name,
                            'seller_id': seller.id, 'good': Goods.food.name})
    event_id = emit_treasury_leg(
        region, kind='government_food_purchase',
        nation_name=getattr(owner, 'name', region.name), currency=currency,
        signed_amount=-amount, contract=contract, phase='market',
        subject_type='nation' if owner is not None else 'tile',
        inputs={'buyer': government.name, 'seller_id': seller.id,
                'quantity': int(quantity), 'unit_price': float(unit_price),
                'paid': amount, 'turn': int(turn),
                'emergency_surplus': bool(emergency_surplus),
                'seller_occupation': seller.output.name,
                'seller_food_before': int(seller_food_before),
                'seller_food_after': int(seller_food_after),
                'public_food_inventory_before': int(public_food_before),
                'public_food_inventory_after': int(public_food_after)})
    return event_id, operation_id


def _trace_government_market_purchase(region, buyer, seller, *, good, quantity,
                                     unit_price, amount, turn, sale_event_id,
                                     buyer_cash_before, buyer_cash_after,
                                     seller_cash_before, seller_cash_after,
                                     imported, public_write_event_ids):
    """Record a government agent's settled local-market cash outflow."""
    government = getattr(region, 'gov', None)
    if (government is None or getattr(government, 'agent', None) is not buyer
            or not getattr(buyer, 'is_government', False)):
        return None
    from finance_trace import account_ref, emit_treasury_leg, transfer_contract

    owner = getattr(region, 'owner_nation', None)
    currency = (getattr(owner, 'currency', None)
                or getattr(region, 'home_currency', None) or 'local_currency')
    operation_id = f'government-market-purchase:{sale_event_id}'
    payer = account_ref(
        'government_treasury', government.name, currency,
        nation_id=getattr(owner, 'name', None),
        subaccount='government_agent.cash',
        balance_before=float(buyer_cash_before),
        balance_after=float(buyer_cash_after),
        balance_scope='government_agent.cash')
    seller_receipt = float(seller_cash_after) - float(seller_cash_before)
    payee = None
    counterparty_status = 'market_settlement_details_recorded'
    if (not imported and math.isclose(seller_receipt, float(amount),
                                      rel_tol=1e-10, abs_tol=1e-8)):
        payee = account_ref(
            'agent', seller.id, currency,
            balance_before=float(seller_cash_before),
            balance_after=float(seller_cash_after), balance_scope='cash')
        counterparty_status = 'seller_cash_balance_captured'
    contract = transfer_contract(
        operation_id, 'government_market_purchase', side='payer',
        amount=amount, amount_currency=currency, payer_account=payer,
        payee_account=payee, local_cash_leg_amount=amount,
        local_cash_leg_currency=currency,
        counterparty_leg_status=counterparty_status,
        market_sale_event_id=sale_event_id,
        public_account_write_event_ids=list(public_write_event_ids or ()))
    return emit_treasury_leg(
        region, kind='government_market_purchase',
        nation_name=getattr(owner, 'name', region.name), currency=currency,
        signed_amount=-float(amount), contract=contract, phase='market',
        subject_type='nation' if owner is not None else 'tile',
        cause_event_ids=[*list(public_write_event_ids or ()), sale_event_id],
        inputs={'buyer_id': buyer.id, 'seller_id': seller.id,
                'good': good.name, 'quantity': int(quantity),
                'unit_price': float(unit_price), 'paid': float(amount),
                'turn': int(turn), 'imported': bool(imported),
                'buyer_cash_before': float(buyer_cash_before),
                'buyer_cash_after': float(buyer_cash_after),
                'seller_cash_receipt': seller_receipt})


def _trace_government_market_receipt(
        region, *, recipient, payer, good, quantity, amount, turn,
        sale_event_id, recipient_cash_before, recipient_cash_after,
        payer_cash_before, payer_cash_after, public_write_event_ids,
        kind, operation_type, receipt_reason):
    """Record a government market receipt and link both account mutations."""
    government = getattr(region, 'gov', None)
    if (government is None or getattr(government, 'agent', None) is not recipient
            or sale_event_id is None):
        return None
    receipt = float(recipient_cash_after) - float(recipient_cash_before)
    if receipt <= 0.0:
        return None

    from finance_trace import account_ref, emit_treasury_leg, transfer_contract

    owner = getattr(region, 'owner_nation', None)
    currency = (getattr(owner, 'currency', None)
                or getattr(region, 'home_currency', None) or 'local_currency')
    buyer_debit = float(payer_cash_before) - float(payer_cash_after)
    buyer_cash_captured = math.isclose(
        buyer_debit, receipt, rel_tol=1e-10, abs_tol=1e-8)
    operation_id = f'{operation_type}:{sale_event_id}'
    payer_account = account_ref(
        'agent', payer.id, currency,
        balance_before=float(payer_cash_before),
        balance_after=float(payer_cash_after), balance_scope='cash')
    payee_account = account_ref(
        'government_treasury', government.name, currency,
        nation_id=getattr(owner, 'name', None),
        subaccount='government_agent.cash',
        balance_before=float(recipient_cash_before),
        balance_after=float(recipient_cash_after),
        balance_scope='government_agent.cash')
    contract = transfer_contract(
        operation_id, operation_type, side='payee', amount=receipt,
        amount_currency=currency, payer_account=payer_account,
        payee_account=payee_account, local_cash_leg_amount=receipt,
        local_cash_leg_currency=currency,
        counterparty_leg_status=(
            'buyer_cash_balance_captured' if buyer_cash_captured
            else 'buyer_cash_balance_differs_from_treasury_receipt'),
        market_sale_event_id=sale_event_id,
        public_account_write_event_ids=list(public_write_event_ids or ()))
    return emit_treasury_leg(
        region, kind=kind,
        nation_name=getattr(owner, 'name', region.name), currency=currency,
        signed_amount=receipt, contract=contract, phase='market',
        subject_type='nation' if owner is not None else 'tile',
        cause_event_ids=[*list(public_write_event_ids or ()), sale_event_id],
        inputs={'recipient_id': recipient.id, 'payer_id': payer.id,
                'good': good.name, 'quantity': int(quantity),
                'paid': float(amount), 'treasury_receipt': receipt,
                'turn': int(turn), 'receipt_reason': receipt_reason,
                'payer_cash_debit': buyer_debit})


def _analysis_demand_target(region, good, agent_id, base_target):
    """Return an opt-in experimental inventory target, if this agent has one."""
    overrides = getattr(region, '_analysis_demand_target_overrides', {}) or {}
    factor = overrides.get(good, {}).get(agent_id)
    if factor is None:
        return int(base_target)
    factor = float(factor)
    if not math.isfinite(factor) or factor <= 0:
        raise ValueError('analysis demand target multipliers must be finite and positive')
    return max(0, int(math.ceil(int(base_target) * factor)))


def trade(region, t, *, defer_food_price=False):
    """Run market trading session for goods and transport services."""
    region._last_turn = t
    from run_trace import emit
    tracing = getattr(region, '_run_trace', None) is not None
    region._auction_import_sales_by_source = {}
    region._auction_import_sale_trace_ids = {}
    region._food_log_starts = {name: len(getattr(region, name, {}).get(Goods.food, []))
                              for name in ('sold_log', '_trade_prices', 'demand_log',
                                           'supply_log', 'demand_ratio_log')}
    region._food_prior_price_ids = list(getattr(region, '_trade_price_event_ids', {}).get(Goods.food, []))
    all_goods_price = region.all_goods_price
    food_price = region.food_price
    if getattr(region, 'province', None) is None:
        region.bank.PayDepositInterest(region.agents, trace_region=region)

    dest = region.destination_region
    if dest is not None and dest.gov is not None:
        region._trade_fee_mult = dest.gov.get_trade_fee_multiplier()
    else:
        region._trade_fee_mult = 0.95
    if not hasattr(region, 'market_chart_goods'):
        region.market_chart_goods = {
            Goods.food, Goods.wood, Goods.furniture, Goods.transport}

    # Quotes move money but not stocks; end observations before any market fill.
    with physical_scope():
        decide_borrow_deposit(region, region.agents, all_goods_price, food_price, t)
        from abundance import enabled as abundance_enabled, prepare_household_orders, USES, order as household_order
        if abundance_enabled(region):
            prepare_household_orders(region, t)

        def record_chart_demand_ratio(good, value, event_id):
            chart_log = getattr(region, 'market_demand_ratio_chart_log', None)
            if chart_log is None:
                chart_log = {}
                region.market_demand_ratio_chart_log = chart_log
            rows = chart_log.setdefault(good, [])
            point = {'turn': int(t), 'value': float(value),
                     'event_id': event_id}
            if rows and rows[-1].get('turn') == int(t):
                rows[-1] = point
            else:
                rows.append(point)
            if len(rows) > 50:
                del rows[:-50]

        # ---- Phase A: trade food, wood, furniture, and active local goods ----
        recipes = region.recipes
        agents = region.agents
        goods_goods = [Goods.food, Goods.wood, Goods.furniture]
        for g in getattr(region, 'goods', []):
            if (g in goods_goods or g in (Goods.gov, Goods.none, Goods.transport)
                    or g not in recipes or recipes[g].get('import_only', False)):
                continue
            has_market_activity = any(
                getattr(a, 'alive', True) and (
                    a.output == g
                    or a.inv_get(g, 0) > 0
                    or input_good(region, a) == g
                )
                for a in agents
            ) or bool((getattr(region, 'pending_imports', None) or {}).get(g))
            if has_market_activity or (abundance_enabled(region) and g in USES):
                goods_goods.append(g)
                region._price_ref.setdefault(g, max(0.1, recipes[g].get('price', 1.0)))
                region.demand_ratio_log.setdefault(g, [])
                region.demand_log.setdefault(g, [])
                region.supply_log.setdefault(g, [])
                region.sold_log.setdefault(g, [])
        region.market_chart_goods.update(goods_goods)
        region.market_chart_goods.add(Goods.transport)

        desired_food = 16
        desired_wood = 10
        desired_furn = max(1, int(16 / max(1, recipes[Goods.furniture]['price'])))
        desires = {Goods.food: desired_food, Goods.wood: desired_wood,
                   Goods.furniture: desired_furn}
        for g in goods_goods:
            if g not in desires:
                desires[g] = max(1, int(12 / max(1.0, recipes[g]['price'])))
        prices = {g: recipes[g]['price'] for g in goods_goods}
        total_asks = {g: 0 for g in goods_goods}
        total_bids = {g: 0 for g in goods_goods}
        local_orders = {g: {'buyers': [], 'sellers': []} for g in goods_goods}
        order_source_events = {g: {'buyers': [], 'sellers': [],
                                   'zero_buyers': [], 'zero_sellers': []}
                               for g in goods_goods}
        zero_order_evidence = {g: {'buyers': [], 'sellers': []} for g in goods_goods}
        quote_fields = [(g, g.name, g.value, f'bid_{g.name}', f'ask_{g.name}')
                        for g in goods_goods]
        demand_overrides = getattr(region, '_analysis_demand_target_overrides', {}) or {}
        funding = getattr(region, 'household_budget_funding', {})
        for a in agents:
            if not getattr(a, 'alive', True):
                for g, good_name, good_index, bid_field, ask_field in quote_fields:
                    setattr(a, bid_field, 0)
                    setattr(a, ask_field, 0)
                    zero_order_evidence[g]['buyers'].append(
                        {'agent_id': a.id, 'reason': 'dead_agent_not_evaluated',
                         'cash_affordable_units_at_bid': None,
                         'cash_affordability_basis': 'not_evaluated',
                         'cash_affordability_formula_id': None,
                         'cash_funding_event_ids': []})
                    zero_order_evidence[g]['sellers'].append(
                        {'agent_id': a.id, 'reason': 'dead_agent_not_evaluated'})
                continue
            if getattr(a, 'military_unit_id', None):
                for g, good_name, good_index, bid_field, ask_field in quote_fields:
                    setattr(a, bid_field, 0)
                    setattr(a, ask_field, 0)
                    zero_order_evidence[g]['buyers'].append(
                        {'agent_id': a.id,
                         'reason': 'military_service_not_market_eligible',
                         'cash_affordable_units_at_bid': None,
                         'cash_affordability_basis': 'not_evaluated',
                         'cash_affordability_formula_id': None,
                         'cash_funding_event_ids': []})
                    zero_order_evidence[g]['sellers'].append(
                        {'agent_id': a.id, 'reason': 'military_service_not_market_eligible'})
                continue
            ar = recipes.get(a.output, {})
            is_emp = a.employer is not None
            mult = a.consumption_multiplier
            input_commodity = input_good(region, a)
            output_name = getattr(a.output, 'name', str(a.output))
            input_name = getattr(input_commodity, 'name', str(input_commodity))
            is_trader = bool(getattr(a, 'is_trader', False))
            is_corporation = bool(getattr(a, 'is_corporation', False))
            employee_count = len(getattr(a, 'employees', ()))
            trade_good_name = getattr(getattr(a, 'trade_good', None), 'name', None)
            funding_sources = funding.get(a.id, ())
            for g, good_name, good_index, bid_field, ask_field in quote_fields:
                p = prices[g]
                base_desired = desires[g]
                d = (_analysis_demand_target(region, g, a.id, base_desired)
                     if demand_overrides else int(base_desired))
                cash_before_funding = float(getattr(a, 'cash', 0.0))
                remaining_before_funding = float(getattr(a, 'remainingCash', 0.0))
                inventory_before_order = float(a.inv_get(g, 0))
                cash_funding_event_ids = list(funding_sources)
                if household_order(region, a, g) is None:
                    withdraw_if_needed(region, a, p, d, t=t,
                                       trace_event_ids=cash_funding_event_ids)
                cash_at_bid = float(getattr(a, 'cash', 0.0))
                remaining_at_bid = float(getattr(a, 'remainingCash', 0.0))
                cash_affordable_units = (int(max(0.0, remaining_at_bid) // p)
                                         if p > 0 else None)
                bid, bid_reason = calculate_bid(
                    region, a, g, p, d, ar, is_emp, mult, return_reason=True)
                a.bid = bid
                a.remainingCash -= (min(max(0, a.remainingCash), bid * p * 1.75)
                                    if g == Goods.food else bid * p)
                total_bids[g] += bid
                if bid > 0:
                    bid_quantity = int(bid)
                    if is_trader:
                        bid_rule = ('trader_food_need' if g == Goods.food
                                    else 'trader_export_arbitrage')
                    elif g == Goods.food and not a.is_corporation and not a.is_government:
                        bid_rule = 'production_seed_and_inputs'
                    elif not is_emp and input_commodity == g:
                        bid_rule = 'production_input_replenishment'
                    else:
                        bid_rule = 'household_or_employer_inventory_need'
                    quantity_event_id = emit(
                        region, kind='market_buyer_order_submitted',
                        record_class='decision', phase='trade',
                        subject={'type': 'tile', 'id': region.name,
                                 'good': good_name, 'buyer_id': a.id},
                        metric_id='goods.buyer_bid_quantity', unit='units',
                        after=bid_quantity, confidence='exact',
                        explanation_status='submitted_order_inputs_recorded',
                        cause_event_ids=cash_funding_event_ids or None,
                        inputs={'buyer_id': a.id, 'good': good_name,
                                'quantity_calculated': bid,
                                'submitted_quantity': bid_quantity,
                                'order_rule': bid_rule,
                                'buyer_output': output_name,
                                'input_good': input_name,
                                'input_units_per_output': ar.get('numInput', 0),
                                'output_units_per_turn': ar.get('production', 0),
                                'current_desired': d,
                                **({'base_desired_target': base_desired,
                                    'analysis_demand_target_override': True}
                                   if d != base_desired else {}),
                                'consumption_multiplier': mult,
                                'inventory_before_order': inventory_before_order,
                                'cash_before_funding': cash_before_funding,
                                'remaining_cash_before_funding': remaining_before_funding,
                                'cash_at_bid': cash_at_bid,
                                'remaining_cash_at_bid': remaining_at_bid,
                                'cash_affordable_units_at_bid': cash_affordable_units,
                                'cash_affordability_basis': 'remainingCash',
                                'cash_affordability_formula_id':
                                    'market.cash_affordability_ceiling.v1',
                                'cash_funding_event_ids': cash_funding_event_ids,
                                'reference_price': p,
                                'hungry_steps': getattr(a, 'hungry_steps', 0),
                                'is_employee': is_emp,
                                'is_corporation': is_corporation,
                                'is_trader': is_trader,
                                'employee_count': employee_count,
                                **({'food_demand': household_demand(a, region)}
                                   if g == Goods.food and not a.is_corporation and not a.is_government else {}),
                                'destination': getattr(getattr(a, 'destination_region', None),
                                                       'name', None)})
                    if quantity_event_id is not None:
                        order_source_events[g]['buyers'].append(quantity_event_id)
                    row = {'agent': a, 'quantity': bid_quantity, 'quantity_event_id': quantity_event_id}
                    from economy.elite_plan_orders import attach_order
                    attach_order(region, a, g, row, t)
                    local_orders[g]['buyers'].append(row)
                elif tracing:
                    zero_order_evidence[g]['buyers'].append({
                        'agent_id': a.id, 'reason': bid_reason,
                        'inventory': inventory_before_order,
                        'cash_at_bid': cash_at_bid,
                        'remaining_cash_at_bid': remaining_at_bid,
                        'cash_affordable_units_at_bid': cash_affordable_units,
                        'cash_affordability_basis': 'remainingCash',
                        'cash_affordability_formula_id':
                            'market.cash_affordability_ceiling.v1',
                        'cash_funding_event_ids': cash_funding_event_ids,
                        'desired_quantity': d, 'reference_price': p,
                        'consumption_multiplier': mult,
                        'output_good': output_name,
                        'input_good': input_name,
                        'is_employee': is_emp,
                        'is_corporation': is_corporation,
                        'is_trader': is_trader,
                        'trade_good': trade_good_name,
                        'employee_count': employee_count})
                ask, ask_reason = calculate_ask(
                    region, a, g, p, is_emp, return_reason=True)
                a.ask = ask
                # Trader export inventory is committed to the route pipeline; it
                # is not a local seller offer. Foreign stock enters through the
                # separately priced import pool below.
                local_ask = 0 if is_trader else ask
                total_asks[g] += local_ask
                if local_ask <= 0 and tracing:
                    zero_order_evidence[g]['sellers'].append({
                        'agent_id': a.id,
                        'reason': ('trader_export_inventory_uses_route_pipeline'
                                   if is_trader else ask_reason),
                        'inventory': float(a.inv_get(g, 0)),
                        'export_inventory': int(a.inventory_export[good_index])
                        if is_trader else None,
                        'reference_price': p, 'calculated_ask': ask,
                        'output_good': output_name,
                        'is_employee': is_emp,
                        'producer_cost_basis': (a.cost_get(g, 0)
                                                if a.output == g else None)})
                if local_ask > 0:
                    stock = float(a.inv_get(g, 0))
                    if (g == Goods.food and a.id == getattr(region, 'scenario_grain_holder_id', None)
                            and getattr(region, 'scenario_grain_policy', 'open') == 'hold'):
                        offer_rule = 'scenario_grain_hold_policy'
                        reserved = min(stock, max(0, int(
                            getattr(region, 'scenario_grain_reserved_units', 0))))
                        offer_units = max(0, int(
                            getattr(region, 'scenario_grain_offer_units', 0)))
                        food_reserve = None
                    elif a.output != g:
                        offer_rule = 'nonproducer_excess_inventory'
                        reserved = (3 if g == Goods.wood else 2
                                    if g == Goods.furniture else 0)
                        offer_units = 0
                        food_reserve = None
                    else:
                        offer_rule = ('producer_food_surplus' if g == Goods.food
                                      else 'producer_inventory')
                        reserved = 0
                        offer_units = 0
                        food_reserve = food_reserve_units(a) if g == Goods.food else None
                    if g == Goods.food:
                        from food_access import protected_food
                        offer_rule = ('scenario_grain_hold_policy' if offer_rule == 'scenario_grain_hold_policy'
                                      else 'protected_food_surplus')
                        if offer_rule != 'scenario_grain_hold_policy':
                            reserved = protected_food(a, region)
                            food_reserve = reserved
                    production_event_id = getattr(
                        getattr(region, '_run_trace', None), '_turn_production_events', {}).get(
                            (str(a.id), good_name))
                    source_ids = ([production_event_id]
                                  if production_event_id is not None else [])
                    seller_order_event_id = emit(
                        region, kind='market_seller_order_submitted',
                        record_class='decision', phase='trade',
                        subject={'type': 'tile', 'id': region.name,
                                 'good': good_name, 'seller_id': a.id},
                        metric_id='goods.seller_offer_quantity', unit='units',
                        after=int(local_ask), confidence='exact',
                        explanation_status='submitted_offer_inputs_recorded',
                        cause_event_ids=source_ids or None,
                        inputs={'seller_id': a.id, 'good': good_name,
                                'quantity': int(local_ask), 'offer_rule': offer_rule,
                                'seller_output': output_name,
                                'seller_role': ('government' if a.is_government else
                                                'corporation' if a.is_corporation else
                                                'landlord' if getattr(a, 'is_lord', False) else
                                                'trader' if a.is_trader else 'person'),
                                'inventory_before_order': stock,
                                'reserved_inventory': reserved,
                                'food_meal_reserve': food_reserve,
                                'scenario_offer_units': offer_units,
                                'reference_price': p,
                                'reference_limit_price': (max(0.05, p)
                                                          if a.output != g else None),
                                'producer_cost_basis': (a.cost_get(g, 0)
                                                        if a.output == g else None),
                                'source_stock': ('current_turn_production_plus_carried_stock'
                                                 if a.output == g else
                                                 'nonproducer_carried_or_acquired_stock'),
                                'current_turn_production_event_id': production_event_id})
                    if seller_order_event_id is not None:
                        order_source_events[g]['sellers'].append(seller_order_event_id)
                    seller_limit = (calculate_ask_price(
                        region, a, g, p, offer_quantity=int(local_ask),
                        cause_event_ids=[seller_order_event_id]
                        if seller_order_event_id is not None else None)
                        if a.output == g else max(0.05, p))
                    local_orders[g]['sellers'].append({
                        'agent': a, 'quantity': int(local_ask),
                        'limit_price': seller_limit,
                        'quantity_event_id': seller_order_event_id,
                    })
                setattr(a, bid_field, bid)
                setattr(a, ask_field, ask)

    # Active state concessions alter which funded bids may legally execute.
    # Show the remaining eligible demand in the market totals and later fills.
    from market_concessions import filter_chartered_bids
    for good in goods_goods:
        submitted = local_orders[good]['buyers']
        filtered = filter_chartered_bids(region, good, submitted, t)
        permitted_by_id = {row['agent'].id: int(row['quantity']) for row in filtered}
        quote = max(0.0, float(prices.get(good, 0.0)))
        active_charters = [charter for charter in getattr(region, 'market_charters', [])
                           if charter.get('status') == 'active'
                           and charter.get('good') == getattr(good, 'value', str(good))
                           and charter.get('start_turn', 0) <= t
                           < charter.get('expiry_turn', 0)]
        governing_charter = (sorted(active_charters, key=lambda row: row['id'])[0]
                             if active_charters else None)
        final_event_by_buyer = {}
        for row in submitted:
            buyer = row['agent']
            permitted = permitted_by_id.get(buyer.id, 0)
            if permitted < int(row['quantity']):
                released_reservation = (int(row['quantity']) - permitted) * quote
                buyer.remainingCash += released_reservation
                setattr(buyer, f'bid_{good.name}', permitted)
                restricted_event_id = emit(
                    region, kind='market_bid_restricted',
                    record_class='decision', phase='trade',
                    subject={'type': 'tile', 'id': region.name,
                             'good': good.name, 'buyer_id': buyer.id},
                    metric_id='goods.buyer_bid_quantity', unit='units',
                    before=int(row['quantity']), after=permitted,
                    confidence='exact',
                    explanation_status='charter_restriction_recorded',
                    cause_event_ids=([row['quantity_event_id']]
                                     if row.get('quantity_event_id') else None),
                    inputs={'reason': 'active_market_charter',
                            'charter_id': (governing_charter.get('id')
                                           if governing_charter else None),
                            'charter_type': (governing_charter.get('type')
                                             if governing_charter else None),
                            'sponsor_id': (governing_charter.get('sponsor_id')
                                           if governing_charter else None),
                            'enforcement': (governing_charter.get('enforcement')
                                            if governing_charter else None),
                            'submitted_quantity': int(row['quantity']),
                            'permitted_quantity': permitted,
                            'released_cash_reservation': released_reservation,
                            'reservation_reference_price': quote})
                final_event_by_buyer[buyer.id] = restricted_event_id
            else:
                final_event_by_buyer[buyer.id] = row.get('quantity_event_id')
        for row in filtered:
            row['quantity_event_id'] = final_event_by_buyer.get(row['agent'].id)
        order_source_events[good]['buyers'] = [event_id for event_id in
                                                final_event_by_buyer.values()
                                                if event_id is not None]
        local_orders[good]['buyers'] = filtered
        total_bids[good] = sum(int(row['quantity']) for row in filtered)

    for good in goods_goods:
        zero_buyers = zero_order_evidence[good]['buyers']
        zero_sellers = zero_order_evidence[good]['sellers']
        if not zero_buyers and not zero_sellers:
            continue
        trace = getattr(region, '_run_trace', None)
        zero_seller_production_event_ids = []
        zero_buyer_funding_event_ids = list(dict.fromkeys(
            event_id for buyer_order in zero_buyers
            for event_id in buyer_order.get('cash_funding_event_ids', ())
            if event_id is not None))
        if trace is not None:
            for seller_order in zero_sellers:
                production_event_id = getattr(
                    trace, '_turn_production_events', {}).get(
                        (str(seller_order['agent_id']), good.name))
                if (production_event_id is not None
                        and production_event_id not in zero_seller_production_event_ids):
                    zero_seller_production_event_ids.append(production_event_id)
        zero_event_id = emit(
            region, kind='market_zero_order_summary', record_class='calculation',
            phase='trade',
            subject={'type': 'tile', 'id': region.name, 'good': good.name},
            metric_id='goods.zero_order_count', unit='orders',
            after=len(zero_buyers) + len(zero_sellers),
            formula_id='market.zero_order_tally.v1',
            cause_event_ids=(zero_seller_production_event_ids
                             + zero_buyer_funding_event_ids or None),
            inputs={'zero_buyer_count': len(zero_buyers),
                    'zero_seller_count': len(zero_sellers),
                    'buyers_by_reason': _group_zero_order_evidence(zero_buyers),
                    'sellers_by_reason': _group_zero_order_evidence(zero_sellers),
                    'positive_buyer_order_count': len(local_orders[good]['buyers']),
                    'positive_local_seller_order_count':
                        len(local_orders[good]['sellers']),
                    'seller_production_event_ids': zero_seller_production_event_ids,
                    'buyer_cash_funding_event_ids': zero_buyer_funding_event_ids})
        if zero_event_id is not None:
            if zero_buyers:
                order_source_events[good]['zero_buyers'].append(zero_event_id)
            if zero_sellers:
                order_source_events[good]['zero_sellers'].append(zero_event_id)

    max_demand_ratio = 0
    most_demand_good = Goods.food
    for good in goods_goods:
        ta = total_asks[good]
        tb = total_bids[good]
        buyer_total_causes = (order_source_events[good]['buyers']
                              + order_source_events[good]['zero_buyers'])
        seller_total_causes = (order_source_events[good]['sellers']
                               + order_source_events[good]['zero_sellers'])
        imp_pool, imp_total = gather_import_pool(region, good)
        # This assessment reads current stock; end its observations before fills
        # change anybody's inventory, cash or orders for the next good.
        from read_observations import read_scope
        with read_scope():
            emergency_surplus = (sum(emergency_food_surplus(a, region) for a in agents)
                                 if good == Goods.food and getattr(region.gov, 'emergency_food_policy', False)
                                 else 0)
        if good == Goods.food and defer_food_price:
            region._food_market_pending = {'turn': t, 'reference': prices[good],
                'bids': tb, 'asks': ta, 'imported_asks': imp_total,
                'cause_ids': [], 'private_units': 0, 'realized': prices[good],
                'main_bids': {r['agent'].id: r['quantity'] for r in local_orders[good]['buyers']}}
        if ta == 0 and imp_total == 0 and tb == 0 and emergency_surplus == 0:
            market_subject = {'type': 'tile', 'id': region.name, 'good': good.name}
            demand_event_id = emit(
                region, kind='market_demand_total', record_class='calculation',
                subject=market_subject, metric_id='goods.demand', unit='units_offered',
                after=0, formula_id='market.sum_bids.v1',
                cause_event_ids=buyer_total_causes,
                inputs={'active_agents': len(agents), 'submitted_order_count': 0,
                        'bid_quantities': []})
            supply_event_id = emit(
                region, kind='market_supply_total', record_class='calculation',
                subject=market_subject, metric_id='goods.supply', unit='units_offered',
                after=0, formula_id='market.local_plus_imports.v1',
                cause_event_ids=seller_total_causes,
                inputs={'local_asks': 0, 'imported_asks': 0,
                        'local_offer_count': 0, 'import_lots': []})
            pressure_event_id = emit(
                region, kind='market_demand_supply_ratio', record_class='calculation',
                subject=market_subject, metric_id='goods.demand_ratio', unit='ratio',
                after=1.0, formula_id='market.demand_supply_ratio.v1',
                cause_event_ids=[event_id for event_id in
                                 (demand_event_id, supply_event_id)
                                 if event_id is not None],
                inputs={'bids': 0, 'local_asks': 0, 'imported_asks': 0,
                        'total_asks': 0, 'zero_supply_ratio': 1.0,
                        'public_food_surplus_available': 0,
                        'buyer_order_count': 0, 'local_seller_order_count': 0,
                        'import_lot_count': 0})
            record_chart_demand_ratio(good, 1.0, pressure_event_id)
            if not (good == Goods.food and defer_food_price):
                price_decay(region, good,
                            cause_event_ids=[event_id for event_id in
                                             (demand_event_id, supply_event_id,
                                              pressure_event_id)
                                             if event_id is not None])
            continue
        price_ta = ta + imp_total
        demand_ratio = (tb / price_ta if price_ta else 5.0 if tb > 0 else 1.0)
        region.demand_ratio_log[good].append(demand_ratio)
        region.demand_log[good].append(tb)
        region.supply_log[good].append(price_ta)
        from run_trace import emit
        market_subject = {'type': 'tile', 'id': region.name, 'good': good.name}
        demand_event_id = emit(
            region, kind='market_demand_total', record_class='calculation',
            subject=market_subject, metric_id='goods.demand', unit='units_offered',
            after=tb, formula_id='market.sum_bids.v1',
            cause_event_ids=buyer_total_causes,
            inputs={'active_agents': len(agents),
                    'submitted_order_count': len(local_orders[good]['buyers']),
                        'bid_quantities': [
                            {'buyer_id': row['agent'].id,
                             'quantity': int(row['quantity'])}
                            for row in local_orders[good]['buyers']]})
        trace = getattr(region, '_run_trace', None)
        import_lots = []
        import_arrival_event_ids = []
        for item in imp_pool:
            shipment_id = item[3] if len(item) > 3 else None
            arrival_event_id = (trace.shipment_event_id(shipment_id, 'arrival')
                                if trace is not None
                                and hasattr(trace, 'shipment_event_id') else None)
            if arrival_event_id is not None:
                import_arrival_event_ids.append(arrival_event_id)
            import_lots.append({
                'trader_id': getattr(item[0], 'id', None),
                'quantity': int(item[1]),
                'parked': bool(item[2]) if len(item) > 2 else False,
                'shipment_id': shipment_id,
                'arrival_event_id': arrival_event_id,
                'arrival_evidence_status': (
                    'linked_to_shipment_arrival' if arrival_event_id is not None
                    else ('unlinked_legacy_cargo' if shipment_id is None
                          else 'arrival_trace_missing'))})
        supply_cause_event_ids = list(seller_total_causes)
        supply_cause_event_ids.extend(
            event_id for event_id in import_arrival_event_ids
            if event_id not in supply_cause_event_ids)
        supply_event_id = emit(
            region, kind='market_supply_total', record_class='calculation',
            subject=market_subject, metric_id='goods.supply', unit='units_offered',
            after=price_ta, formula_id='market.local_plus_imports.v1',
            cause_event_ids=supply_cause_event_ids,
            inputs={'local_asks': ta, 'imported_asks': imp_total,
                    'local_offer_count': len(local_orders[good]['sellers']),
                    'import_lots': import_lots})
        pressure_event_id = emit(
            region, kind='market_demand_supply_ratio', record_class='calculation',
            subject=market_subject, metric_id='goods.demand_ratio', unit='ratio',
            after=demand_ratio, formula_id='market.demand_supply_ratio.v1',
            cause_event_ids=[event_id for event_id in
                             (demand_event_id, supply_event_id)
                             if event_id is not None],
            inputs={'bids': tb, 'local_asks': ta,
                    'imported_asks': imp_total, 'total_asks': price_ta,
                    'zero_supply_ratio': 5.0 if tb > 0 else 1.0,
                    'public_food_surplus_available': emergency_surplus,
                    'buyer_order_count': len(local_orders[good]['buyers']),
                    'local_seller_order_count': len(local_orders[good]['sellers']),
                    'import_lot_count': len(imp_pool)})
        record_chart_demand_ratio(good, demand_ratio, pressure_event_id)
        if max_demand_ratio < demand_ratio and tb > 0:
            max_demand_ratio = demand_ratio
            most_demand_good = good
        # Orders are priced against the quote visible when submitted. Discover
        # and publish the next reference after clearing so the terms cannot
        # change between order submission and settlement.
        ref = prices[good]
        food_before_clear = {r['agent'].id: r['agent'].inv_get(Goods.food, 0)
                             for r in local_orders[good]['buyers']} if good == Goods.food else {}
        for row in local_orders[good]['buyers']:
            buyer = row['agent']
            qty = row['quantity']
            row['limit_price'] = calculate_bid_limit(
                region, buyer, good, ref, demand_ratio, qty)
            pressure = max(0.0, min(2.0, float(demand_ratio) - 1.0))
            premium = min(0.50, pressure * 0.20)
            need_premium = (min(0.75, max(0.0, getattr(buyer, 'hungry_steps', 0) * 0.05))
                            if good == Goods.food and not getattr(buyer, 'is_corporation', False)
                            else 0.0)
            input_value_ceiling = None
            if input_good(region, buyer) == good and (good != Goods.food or buyer.is_corporation):
                recipe = region.recipes.get(buyer.output, {})
                input_units = max(0.0, float(recipe.get('numInput', 0)))
                output_units = max(0.0, float(recipe.get('production', 0)))
                if input_units > 0 and output_units > 0:
                    output_value = output_units * float(
                        region.recipes.get(buyer.output, {}).get('price', 0.0))
                    payroll = max(0.0, float(getattr(buyer, 'wage', 0.0))
                                 * len(getattr(buyer, 'employees', ())))
                    input_value_ceiling = max(0.0, (output_value - payroll) / input_units)
            trader_net_value = None
            trader_tariff_terms = None
            if getattr(buyer, 'is_trader', False):
                dest = getattr(buyer, 'destination_region', None) or region.destination_region
                if dest is not None:
                    desk = region.forex_desks.get(dest.name) or getattr(region, 'forex', None)
                    fx_rate = desk.buy_rate() if desk is not None else region.exchange_rate
                    fee = (dest.gov.get_trade_fee_multiplier(include_import_tariff=False)
                           if dest.gov is not None else getattr(region, '_trade_fee_mult', 0.95))
                    from economy.trade_costs import import_tariff_terms
                    tariff_terms = import_tariff_terms(
                        dest, getattr(buyer, 'home_currency', region.home_currency))
                    tariff, drawback, effective_tariff = tariff_terms
                    trader_net_value = (dest.recipes.get(good, {}).get('price', 0.0)
                                        * fee * fx_rate * (1.0 - effective_tariff)
                                        - transport_cost_per_unit(region))
                    trader_tariff_terms = {'statutory': tariff,
                                           'drawback': drawback,
                                           'effective': effective_tariff}
            from run_trace import emit
            emit(region, kind='local_buyer_bid', record_class='calculation',
                 subject={'type': 'tile', 'id': region.name, 'good': good.name,
                          'buyer_id': buyer.id},
                 metric_id='goods.buyer_bid', unit='local_currency_per_unit',
                 after=row['limit_price'], formula_id='market.local_bid.v1',
                 cause_event_ids=([row['quantity_event_id']]
                                  if row.get('quantity_event_id') else None),
                 inputs={'reference': ref, 'demand_ratio': demand_ratio,
                         'demand_premium': premium, 'need_premium': need_premium,
                         'input_value_ceiling': input_value_ceiling,
                         'quantity': qty,
                         'household_budget_limit': (
                             household_order(region, buyer, good)['limit']
                             if household_order(region, buyer, good) is not None else None),
                         'quantity_event_id': row.get('quantity_event_id'),
                         'cash_limit': buyer.cash / qty if qty else 0.0,
                         'trader_net_value': trader_net_value,
                         'trader_tariff_terms': trader_tariff_terms,
                         'currency': region.home_currency})
        price = ref
        if min(price_ta, tb) == 0:
            region._auction_import_sales[good] = (0, 0.0)
            region._auction_import_sales_by_source[good] = {}
            from run_trace import emit
            no_trade_event_id = emit(
                region, kind='market_no_trade', record_class='observation',
                subject={'type': 'tile', 'id': region.name, 'good': good.name},
                metric_id='goods.sold', unit='units', after=0,
                cause_event_ids=([pressure_event_id]
                                 if pressure_event_id is not None else None),
                inputs={'local_asks': ta, 'imported_asks': imp_total,
                        'bids': tb, 'reason': 'no bids or no offers'})
            if no_trade_event_id is not None:
                region._auction_import_sale_trace_ids[good] = no_trade_event_id
            if good != Goods.food or (ta == 0 and emergency_surplus == 0):
                if not (good == Goods.food and defer_food_price):
                    _aff = _buyer_afford_cap(region, good, local_orders[good]['buyers'], demand_ratio)
                    update_price_ref(region, good, demand_ratio, local_asks=ta,
                                     imported_asks=imp_total, bids=tb,
                                     cause_event_ids=[pressure_event_id]
                                     if pressure_event_id is not None else None,
                                     max_affordable_bid=_aff)
                continue
            # A cash-poor population can make zero private bids. Public food
            # procurement must still be able to buy locally offered grain.
            total_bought, realized = 0, ref
        else:
            total_bought, _tcash, realized = clear_discriminatory(
                region, good, ref, price_ta, tb, imp_pool, agents, t,
                local_orders=local_orders[good])
        if good == Goods.food and defer_food_price:
            region._food_market_pending = {'turn': t, 'reference': ref,
                'bids': tb, 'asks': ta, 'imported_asks': imp_total,
                'cause_ids': [pressure_event_id] if pressure_event_id else [],
                'private_units': total_bought, 'realized': realized,
                'main_bids': {r['agent'].id: r['quantity'] for r in local_orders[good]['buyers']},
                'main_fills': {r['agent'].id: max(0, r['agent'].inv_get(Goods.food, 0)
                                                - food_before_clear[r['agent'].id])
                               for r in local_orders[good]['buyers']}}
        else:
            _aff = _buyer_afford_cap(region, good, local_orders[good]['buyers'], demand_ratio)
            update_price_ref(region, good, demand_ratio, local_asks=ta,
                             imported_asks=imp_total, bids=tb,
                             cause_event_ids=[pressure_event_id]
                             if pressure_event_id is not None else None,
                             max_affordable_bid=_aff)
        price = region._price_ref[good]
        region.sold_log[good].append(total_bought)
        region._trade_prices[good].append(realized)
        total_sold = total_bought
        charity_bought = 0
        gov_bought = 0
        askers = sorted(agents, key=lambda a: a.ask, reverse=True)

        # Charity food purchase
        if good == Goods.food:
            charity_bid = region.charity.bid_food(
                price, desires[good], region.bank, trace_region=region, t=t)
            if charity_bid > 0:
                from food_access import food_surplus
                with read_scope():
                    food_askers = [a for a in askers if food_surplus(a, region) > 0]
                for seller in food_askers:
                    if charity_bid <= 0 or region.charity.cash < price:
                        break
                    available = food_surplus(seller, region)
                    if available <= 0:
                        continue
                    bought = min(charity_bid, available, int(region.charity.cash / price))
                    if bought > 0:
                        seller.inv_add(Goods.food, -bought)
                        _public_write = begin_public_change(None, seller)
                        seller.cash += bought * price
                        finish_public_change(_public_write, 'region_market:trade',
                                             inputs={'source_writer': 'region_market.py:trade:701e4d61110a0c48:1', 'semantic_operation_id': locals().get('operation_id')})
                        region.charity.pay_for_food(bought * price)
                        region.charity.receive_food(bought, region)
                        emit(region, kind='charity_food_purchase', record_class='transfer',
                             subject={'type': 'tile', 'id': region.name, 'good': good.name},
                             metric_id='goods.sold', unit='units', before=0, after=bought,
                             inputs={'seller_id': seller.id, 'buyer': 'charity',
                                     'unit_price': price, 'paid': bought * price})
                        from economy.actor_accounts import record as record_economic_event
                        record_economic_event(
                            region, 'spot_sale', turn=t, recipient_id=seller.id,
                            good=good, quantity=bought, amount=bought * price,
                            detail={'unit_price': price, 'public_buyer': 'charity',
                                    'seller_receipt': bought * price})
                        charity_bid -= bought
                        charity_bought += bought
                if charity_bought > 0:
                    total_sold += charity_bought
                    region.sold_log[good][-1] += charity_bought
                    loginfo(t, f"{region.charity.name} bought {charity_bought} food at ${price:.2f}")
            region.charity.deposit_remaining(region.bank, trace_region=region, t=t)

            # Government food purchase
            if hasattr(region, 'gov'):
                if region.gov.emergency_food_policy:
                    from nutrition import appetite_units
                    region.gov.emergency_meal_target = sum(
                        max(0, appetite_units(a) - a.inv_get(Goods.food, 0))
                        for a in agents if a.alive and not a.is_corporation
                        and not a.is_government and not getattr(a, 'military_unit_id', None))
                gov_bid = region.gov.bid_food(
                    price, desires[good], region.bank, trace_region=region, t=t)
                if gov_bid > 0:
                    if region.gov.emergency_food_policy:
                        gov_askers = sorted(
                            (a for a in agents if emergency_food_surplus(a, region) > 0),
                            key=lambda a: (-emergency_food_surplus(a, region), a.id))
                    else:
                        from food_access import food_surplus
                        gov_askers = [a for a in askers if food_surplus(a, region) > 0]
                    for seller in gov_askers:
                        if gov_bid <= 0 or region.gov.agent.cash < price:
                            break
                        available = (emergency_food_surplus(seller, region)
                                     if region.gov.emergency_food_policy else
                                     food_surplus(seller, region))
                        if available <= 0:
                            continue
                        bought = min(gov_bid, available,
                                     int(region.gov.agent.cash / price))
                        if bought > 0:
                            purchase_amount = bought * price
                            government_cash_before = float(region.gov.agent.cash)
                            seller_cash_before = float(seller.cash)
                            seller_food_before = int(seller.inv_get(Goods.food, 0))
                            public_food_before = region.gov.food_at(region)
                            seller.inv_add(Goods.food, -bought)
                            _public_write = begin_public_change(None, seller)
                            seller.cash += purchase_amount
                            finish_public_change(_public_write, 'region_market:trade',
                                                 inputs={'source_writer': 'region_market.py:trade:decd8fd0b840f957:1', 'semantic_operation_id': locals().get('operation_id')})
                            region.gov.pay_for_food(purchase_amount, trace_region=region)
                            region.gov.receive_food(bought, region)
                            purchase_event_id, purchase_operation_id = _trace_government_food_purchase(
                                region, seller, quantity=bought, unit_price=price,
                                turn=t, government_cash_before=government_cash_before,
                                government_cash_after=float(region.gov.agent.cash),
                                seller_cash_before=seller_cash_before,
                                seller_cash_after=float(seller.cash),
                                seller_food_before=seller_food_before,
                                seller_food_after=int(seller.inv_get(Goods.food, 0)),
                                public_food_before=public_food_before,
                                public_food_after=region.gov.food_at(region),
                                emergency_surplus=region.gov.emergency_food_policy)
                            emit(region, kind='government_food_purchase', record_class='transfer',
                                 subject={'type': 'tile', 'id': region.name, 'good': good.name},
                                 metric_id='goods.sold', unit='units', before=0, after=bought,
                                 cause_event_ids=([purchase_event_id]
                                                  if purchase_event_id else None),
                                 inputs={'operation_id': purchase_operation_id,
                                         'seller_id': seller.id, 'buyer': 'government',
                                         'unit_price': price, 'paid': purchase_amount,
                                         'emergency_surplus': region.gov.emergency_food_policy,
                                         'seller_occupation': seller.output.name})
                            from economy.actor_accounts import record as record_economic_event
                            record_economic_event(
                                region, 'spot_sale', turn=t,
                                payer_id=region.gov.agent.id, recipient_id=seller.id,
                                good=good, quantity=bought, amount=bought * price,
                                detail={'unit_price': price,
                                        'public_buyer': 'government',
                                        'emergency_surplus': region.gov.emergency_food_policy,
                                        'seller_receipt': bought * price})
                            gov_bid -= bought
                            gov_bought += bought
                    if gov_bought > 0:
                        total_sold += gov_bought
                        region.sold_log[good][-1] += gov_bought
                        loginfo(t, f"Government({region.gov.name}) bought "
                                f"{gov_bought} food at ${price:.2f}")
                region.gov.deposit_remaining(region.bank, trace_region=region, t=t)
        emit(region, kind='market_total_units_sold', record_class='calculation',
             subject={'type': 'tile', 'id': region.name, 'good': good.name},
             metric_id='goods.sold', unit='units', after=region.sold_log[good][-1],
             formula_id='market.clear_plus_public_buyers.v1',
             inputs={'private_units': total_bought, 'charity_units': charity_bought,
                     'government_units': gov_bought})

    # ---- Phase B: trade transport ----
    transport_price = recipes[Goods.transport]['price']
    tr_asks = 0
    tr_bids = 0
    for a in agents:
        tr_bid = calculate_transport_bid(region, a, transport_price)
        a.bid_transport = tr_bid
        a.remainingCash -= tr_bid * transport_price
        tr_bids += tr_bid
        tr_ask = calculate_ask(region, a, Goods.transport, transport_price, a.employer is not None)
        a.ask_transport = tr_ask
        tr_asks += tr_ask
    transport_subject = {'type': 'tile', 'id': region.name,
                         'good': Goods.transport.name}
    if tr_asks == 0 and tr_bids == 0:
        pressure_event_id = emit(
            region, kind='market_demand_supply_ratio', record_class='calculation',
            subject=transport_subject, metric_id='goods.demand_ratio',
            unit='ratio', after=5.0,
            formula_id='market.transport_demand_supply_ratio.v1',
            inputs={'bids': 0, 'asks': 0, 'zero_supply_ratio': 5.0,
                    'market_kind': 'transport_service'})
        record_chart_demand_ratio(Goods.transport, 5.0, pressure_event_id)
        price_decay(region, Goods.transport)
    else:
        dr = 5.0 if tr_asks == 0 else tr_bids / tr_asks
        region.demand_ratio_log[Goods.transport].append(dr)
        region.demand_log[Goods.transport].append(tr_bids)
        region.supply_log[Goods.transport].append(tr_asks)
        demand_event_id = emit(region, kind='transport_demand_total', record_class='calculation',
             subject=transport_subject, metric_id='goods.demand',
             unit='units_offered', after=tr_bids, formula_id='market.sum_transport_bids.v1',
             inputs={'transport_bid_units': tr_bids})
        supply_event_id = emit(region, kind='transport_supply_total', record_class='calculation',
             subject=transport_subject, metric_id='goods.supply',
             unit='units_offered', after=tr_asks, formula_id='market.sum_transport_asks.v1',
             inputs={'transport_ask_units': tr_asks})
        pressure_event_id = emit(
            region, kind='market_demand_supply_ratio', record_class='calculation',
            subject=transport_subject, metric_id='goods.demand_ratio',
            unit='ratio', after=dr,
            formula_id='market.transport_demand_supply_ratio.v1',
            cause_event_ids=[event_id for event_id in
                             (demand_event_id, supply_event_id)
                             if event_id is not None],
            inputs={'bids': tr_bids, 'asks': tr_asks,
                    'zero_supply_ratio': 5.0,
                    'market_kind': 'transport_service'})
        record_chart_demand_ratio(Goods.transport, dr, pressure_event_id)
        if max_demand_ratio < dr and tr_bids > 0:
            max_demand_ratio = dr
        price = set_price(region, dr, Goods.transport)
        if dr > 0 and tr_bids > 0 and tr_asks > 0:
            from transport_market import settle_transport
            total_sold = settle_transport(region, agents, price, t)
            region.sold_log[Goods.transport].append(total_sold)
        else:
            region.sold_log[Goods.transport].append(0)
        emit(region, kind='transport_units_sold', record_class='calculation',
             subject=transport_subject, metric_id='goods.sold', unit='units',
             after=region.sold_log[Goods.transport][-1],
             formula_id='market.uniform_transport_clear.v2',
             inputs={'bids': tr_bids, 'asks': tr_asks})

    recorded_chart_goods = set(goods_goods) | {Goods.transport}
    for good in getattr(region, 'market_chart_goods', set()) - recorded_chart_goods:
        pressure_event_id = emit(
            region, kind='market_demand_supply_ratio', record_class='calculation',
            subject={'type': 'tile', 'id': region.name, 'good': good.name},
            metric_id='goods.demand_ratio', unit='ratio', after=5.0,
            formula_id='market.demand_supply_ratio.v1',
            inputs={'bids': 0, 'local_asks': 0, 'imported_asks': 0,
                    'total_asks': 0, 'zero_supply_ratio': 5.0,
                    'market_activity': False,
                    'reason': 'no active buyers, producers, or pending imports'})
        record_chart_demand_ratio(good, 5.0, pressure_event_id)

    region.most_demand = most_demand_good
    region.household_budget_active = False


def food_after_payroll(region, t):
    """One food-only settlement using paid cash; never rerun credit or payroll."""
    if getattr(region, '_food_after_payroll_turn', None) == t:
        return 0
    region._food_after_payroll_turn = t
    from household_finance import HouseholdMealFunds
    from household_market import meal_orders
    from run_trace import emit
    pending = getattr(region, '_food_market_pending', None)
    if pending is not None and pending['turn'] != t:
        pending = None
    ref = pending['reference'] if pending else region.recipes[Goods.food]['price']
    old_imports = {name: getattr(region, name, {}).get(Goods.food) for name in
                  ('_auction_import_sales', '_auction_import_sales_by_source',
                   '_auction_import_sale_trace_ids')}
    from world_trade import pending_imports
    import_pool = []
    for other in region.neighbors.values():
        import_pool.extend(list(item) for item in pending_imports(region, other).get(Goods.food, ()))
    with HouseholdMealFunds(region, t) as funds:
        orders = meal_orders(region, t, ref, funds)
        bids = sum(row['quantity'] for row in orders['buyers'])
        asks = sum(row['quantity'] for row in orders['sellers'])
        units, paid, realized = clear_discriminatory(
            region, Goods.food, ref, asks, bids, import_pool, region.agents, t, local_orders=orders)
    late_id = region._auction_import_sale_trace_ids.get(Goods.food)
    early = old_imports['_auction_import_sales'] or (0, 0.0)
    late = region._auction_import_sales.get(Goods.food, (0, 0.0))
    region._auction_import_sales[Goods.food] = (early[0] + late[0], early[1] + late[1])
    merged = dict(old_imports['_auction_import_sales_by_source'] or {})
    for source, row in region._auction_import_sales_by_source.get(Goods.food, {}).items():
        old = merged.get(source, {'quantity': 0, 'value': 0.0, 'event_ids': []})
        merged[source] = {'quantity': old['quantity'] + row['quantity'],
                          'value': old['value'] + row['value'],
                          'event_ids': old['event_ids'] + row['event_ids']}
    region._auction_import_sales_by_source[Goods.food] = merged
    sold = region.sold_log.setdefault(Goods.food, [])
    start = getattr(region, '_food_log_starts', {}).get('sold_log', len(sold))
    if len(sold) > start:
        sold[-1] += units
    else:
        sold.append(units)
    if pending is not None:
        prior_units = pending['private_units']
        combined_units = prior_units + units
        if combined_units:
            combined_price = (pending['realized'] * prior_units + realized * units) / combined_units
            samples = region._trade_prices.setdefault(Goods.food, [])
            start = getattr(region, '_food_log_starts', {}).get('_trade_prices', len(samples))
            if len(samples) > start:
                samples[-1] = combined_price
            else:
                samples.append(combined_price)
            combined_id = emit(region, kind='food_market_combined_vwap', record_class='calculation',
                phase='trade', subject={'type': 'tile', 'id': region.name, 'good': 'food'},
                metric_id='goods.transaction_vwap', unit='local_currency_per_unit', after=combined_price,
                formula_id='market.transaction_vwap.v1',
                inputs={'total_paid': pending['realized'] * prior_units + paid,
                        'quantity': combined_units, 'currency': region.home_currency},
                cause_event_ids=[value for value in (old_imports['_auction_import_sale_trace_ids'], late_id) if value])
            if combined_id:
                region._trade_price_event_ids[Goods.food] = [
                    *getattr(region, '_food_prior_price_ids', []), combined_id][-12:]
        # Count renewed orders/offers once rather than treating the same
        # unfilled demand as two populations for price discovery.
        if 'main_bids' in pending:
            merged_bids = dict(pending['main_bids'])
            for row in orders['buyers']:
                ident = row['agent'].id
                merged_bids[ident] = max(merged_bids.get(ident, 0),
                    row['quantity'] + pending.get('main_fills', {}).get(ident, 0))
            combined_bids = sum(merged_bids.values())
        else:
            combined_bids = max(pending['bids'], bids)
        combined_asks = max(pending['asks'] + pending['imported_asks'], asks)
        ratio = (combined_bids / combined_asks if combined_asks else
                 5.0 if combined_bids > 0 else 1.0)
        for name, value in (('demand_log', combined_bids), ('supply_log', combined_asks),
                            ('demand_ratio_log', ratio)):
            series = getattr(region, name).setdefault(Goods.food, [])
            if len(series) > getattr(region, '_food_log_starts', {}).get(name, len(series)):
                series[-1] = value
            else:
                series.append(value)
        if combined_bids == 0 and combined_asks == 0:
            price_decay(region, Goods.food)
        else:
            _food_aff = None
            if ratio > 1.0 and combined_bids > 0:
                _fcaps = [
                    max(0.0, float(getattr(a, 'cash', 0.0)))
                    for a in region.agents
                    if getattr(a, 'alive', True) and not getattr(a, 'is_government', False)
                    and not getattr(a, 'is_corporation', False) and not getattr(a, 'is_trader', False)
                ]
                if _fcaps:
                    _fcaps.sort()
                    _idx = len(_fcaps) - 1 if len(_fcaps) < 4 else min(len(_fcaps) - 1, (len(_fcaps) * 3) // 4)
                    _food_aff = max(0.5, _fcaps[_idx])
            update_price_ref(region, Goods.food, ratio, local_asks=combined_asks,
                             imported_asks=0, bids=combined_bids,
                             cause_event_ids=[*pending['cause_ids'], *([late_id] if late_id else [])],
                             max_affordable_bid=_food_aff)
        region._food_market_pending = None
    region.food_after_payroll_units = units
    return units
