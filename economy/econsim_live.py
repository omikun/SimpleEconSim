"""
econsim_live.py — Agent demographics and lifecycle orchestrator.

Delegates specific demographic mechanisms to dedicated sub-modules:
  - demographics_consumption.py: food/luxury consumption, bottleneck analysis
  - demographics_career.py: learned career switching, job seeking, subsidies
  - demographics_reproduction.py: agent reproduction, fertility scaling, trusts
  - demographics_estate.py: mortality, debt resolution, inheritance, escheat
"""

import random
from dataclasses import dataclass
from typing import Any

from goods import Goods
from logger import logdebug
from random_cache import rand

from demographics_consumption import (
    compute_bottleneck_weights, consume_goods, consume_daily_food,
    transfer_dependent_food,
)
from demographics_career import handle_career_switching
from demographics_reproduction import (
    handle_reproduction
)
from demographics_estate import (
    is_last_of_profession, living_descendants_recursive,
    cleanup_dead_agent_links, handle_company_inheritance,
    deposit_pool, forgive_bad_debt, recapitalize,
    loan_bank_currency, reclaim_dead_route_cargo,
    escheat_dead_parked_goods, handle_debt_inheritance,
    handle_wealth_inheritance, zero_out_dead_agent, handle_death
)

# Backward-compatibility aliases
_compute_bottleneck_weights = compute_bottleneck_weights
_consume_goods = consume_goods
_consume_daily_food = consume_daily_food
_handle_career_switching = handle_career_switching
_handle_reproduction = handle_reproduction
_is_last_of_profession = is_last_of_profession
_living_descendants_recursive = living_descendants_recursive
_cleanup_dead_agent_links = cleanup_dead_agent_links
_handle_company_inheritance = handle_company_inheritance
_deposit_pool = deposit_pool
_forgive_bad_debt = forgive_bad_debt
_recapitalize = recapitalize
_loan_bank_currency = loan_bank_currency
_reclaim_dead_route_cargo = reclaim_dead_route_cargo
_escheat_dead_parked_goods = escheat_dead_parked_goods
_handle_debt_inheritance = handle_debt_inheritance
_handle_wealth_inheritance = handle_wealth_inheritance
_zero_out_dead_agent = zero_out_dead_agent
_handle_death = handle_death


@dataclass
class LiveContext:
    """Context object replacing global state reads/writes in Live()."""
    recipes: dict
    goods: list
    governments: list
    default_gov: Any
    hungry_log: dict
    dead_pop: list
    deadstarve_pop: list
    production_log: dict
    starve_limit: int
    profession: dict
    max_career_switches: int
    p_birth: float
    birth_gap: int
    bank: Any
    most_demand: Any
    charity: Any = None
    max_agents: int = 400
    carrying_capacity: int = 400
    cost_of_living: float = 11.25
    food_price: float = 1.0
    source_region: Any = None
    gameplay_flags: Any = None


def Live(t, agents, context: LiveContext):
    """Process one turn of the life-cycle for all agents (in place)."""
    ctx = context
    from world_config import FULL_GAMEPLAY_FLAGS
    flags = FULL_GAMEPLAY_FLAGS if ctx.gameplay_flags is None else ctx.gameplay_flags

    # 1. Pre-life-cycle government transfers
    for government in ctx.governments:
        government.distribute_ubi(t, agents, region=ctx.source_region)
    if flags.chain_immigration:
        for government in ctx.governments:
            immigrants = government.spawn_immigrants(t, agents)
            if immigrants:
                agents.extend(immigrants)
    if flags.birth_benefits:
        import government as government_module
        recipients_by_government = {}
        for agent in agents:
            if agent.is_corporation or agent.alive is False:
                continue
            if getattr(agent, '_parental_leave_turns_remaining', 0) <= 0:
                continue
            government = (government_module.find_government_for_agent(agent)
                          or ctx.default_gov)
            if government is not None:
                recipients_by_government.setdefault(government, []).append(agent)
        for government, recipients in recipients_by_government.items():
            government.process_parental_leave(t, recipients,
                                              region=ctx.source_region)

    # Public grain purchased in the market is delivered before households eat
    # and before a calorie deficit can cause death this turn.
    for government in ctx.governments:
        government.provide_food_aid(t, agents, ctx.food_price,
                                    region=ctx.source_region)

    if ctx.charity is not None:
        ctx.charity.distribute_food(t, agents,
                                   regions=(ctx.source_region,) if ctx.source_region else ())

    # Landholders preserve their resident workforce from their own grain stock.
    # Public aid and charity get first opportunity; relief precedes consumption
    # and the starvation mortality check, regardless of shuffled agent order.
    from feudal_tribute import feed_estate_residents
    if flags.feudal_tribute:
        feed_estate_residents(ctx.source_region, t, agents)

    from households import allocate
    lifecycle_enabled = flags.household_lifecycle
    if flags.household_food:
        if ctx.source_region is not None:
            allocate(ctx.source_region, t)
        else:
            from types import SimpleNamespace
            allocate(SimpleNamespace(name='Households', agents=agents, _last_turn=t), t)
    if ctx.source_region is not None:
        from households import human
        from nutrition import basic_food_units
        ctx.source_region.food_turn_need = sum(basic_food_units(a) for a in agents if human(a))

    # 2. Career bottleneck analysis
    choices_list = [g for g in ctx.goods if g != Goods.gov]
    bottleneck_weights = compute_bottleneck_weights(ctx, agents, choices_list)

    # 3. Per-agent life-cycle
    new_agents = []
    number_of_switches = 0
    number_food_consumed = number_wood_consumed = number_furniture_consumed = 0
    number_dead = 0
    number_dead_starved = ctx.deadstarve_pop[-1]

    random.shuffle(agents)
    from career_transitions import step_careers
    from world_config import gameplay_flags_for
    region = ctx.source_region
    if region is not None:
        result = step_careers(region, t, independent=gameplay_flags_for(region).career_mobility)
        number_of_switches += result.get('switched', 0)
    rand.reset()
    civilian_food_units_eaten = 0
    civilian_food_meal_count = 0
    for agent in agents:
        if not agent.alive:
            continue
        if agent.is_corporation or agent.is_government or getattr(agent, 'military_unit_id', None):
            new_agents.append(agent)
            continue
        number_food_consumed, number_wood_consumed, number_furniture_consumed = consume_goods(
            ctx, agent, number_food_consumed, number_wood_consumed, number_furniture_consumed
        )
        eaten_food_units = consume_daily_food(
            agent, region=ctx.source_region, turn=t)
        number_food_consumed += eaten_food_units
        civilian_food_units_eaten += eaten_food_units
        civilian_food_meal_count += 1
        number_food_consumed, number_of_switches = handle_career_switching(
            ctx, t, agent, agents, choices_list, bottleneck_weights, number_of_switches
        )
        if lifecycle_enabled:
            number_food_consumed = handle_reproduction(ctx, t, agent, agents, new_agents)
        died = handle_death(ctx, t, agent, agents) if lifecycle_enabled else False
        if died:
            number_dead += 1
            number_dead_starved += 1 if getattr(agent, 'died_of_starvation', False) else 0
        else:
            new_agents.append(agent)

    if ctx.source_region is not None:
        from run_trace import emit
        emit(
            ctx.source_region, kind='civilian_food_consumption_total',
            record_class='outcome', phase='demographics',
            subject={'type': 'tile', 'id': ctx.source_region.name,
                     'good': Goods.food.name},
            metric_id='goods.civilian_food_consumption', unit='food_units',
            before=0, after=int(civilian_food_units_eaten),
            formula_id='demographics.civilian_food_consumption_total.v1',
            inputs={'turn': int(t),
                    'meal_records': int(civilian_food_meal_count),
                    'eaten_food_units': int(civilian_food_units_eaten)})

    # 4. Post-life-cycle welfare
    food_price = ctx.food_price
    if ctx.default_gov is not None:
        reserve = ctx.default_gov.target_food_reserve * food_price * 2
        ctx.default_gov.distribute_welfare(t, new_agents, min_reserve=reserve,
                                           region=ctx.source_region)

    # 5. Logging
    for good in ctx.goods:
        ctx.hungry_log[good].append(
            sum(1 for a in agents if a.output == good and a.hungry_steps > 0))
    ctx.dead_pop.append(number_dead)
    ctx.deadstarve_pop.append(number_dead_starved)
    logdebug(t, 'num dead', number_dead)
    logdebug("consumed ", number_food_consumed, "food", number_wood_consumed, "wood", number_furniture_consumed, "furniture")
    return new_agents
