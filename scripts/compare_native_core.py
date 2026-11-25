"""Compare the native core integration loop with complete Python core turns."""
import argparse
import copy
import json
import os
from pathlib import Path
import random
import subprocess
import time
import hashlib
import inspect
import math
from enum import Enum
from collections import deque
from native_snapshot import execution_state, read_snapshot, write_snapshot


def seed_corporate_workshop(tiles, shift_hours):
    from goods import Goods

    candidates = [tile for tile in tiles if not tile.wilderness and Goods.furniture in tile.recipes]
    for tile in candidates:
        workers = [agent for agent in tile.agents
                   if agent.alive and not agent.is_government and not agent.is_corporation
                   and not agent.is_trader and not agent.is_native_child
                   and agent.output not in (Goods.food, Goods.gov, Goods.none)
                   and getattr(agent, 'employer', None) is None]
        firms = [agent for agent in tile.agents
                 if agent.output == Goods.furniture and not agent.is_government and not agent.is_trader]
        if len(workers) < 3 or not firms:
            continue

        firm = firms[0]
        selected = workers[:3]
        firm.is_corporation = True
        firm.company_name = 'Parity Furniture Works'
        firm.employees = list(selected)
        firm.output = Goods.furniture
        firm.shift_hours = shift_hours
        firm.machinery_level = 1.0
        firm.broken_machinery = 0.0
        firm.cash = 1000.0
        firm.inv_set(Goods.wood, 500)
        firm.inv_set(Goods.furniture, 0)
        firm.business_closed = False
        for worker in selected:
            worker.employer = firm
            worker.work_fatigue = 0.0
            worker.is_striking = False
            worker.in_revolt = False
        tile._native_corp_fixture = {'firm': firm.id, 'workers': [worker.id for worker in selected]}
        return
    raise AssertionError('Could not seed corporate workshop')


def seed_market_charters(tiles, regional_trade):
    from goods import Goods
    from market_concessions import submit_concession_petition

    towns = [tile for tile in tiles if not tile.wilderness
             and sum(a.output == Goods.furniture for a in tile.agents) >= 2]
    buying, processing, shipping = towns[:3]
    for town, kind in ((buying, 'exclusive_buying'), (processing, 'exclusive_processing')):
        sponsor, rival = [a for a in town.agents if a.output == Goods.furniture][:2]
        if kind == 'exclusive_processing':
            sponsor.is_corporation = rival.is_corporation = True
        for actor in (sponsor, rival):
            actor.cash = max(50, actor.cash)
        seller = next(a for a in town.agents if a.output == Goods.wood)
        seller.inv_add(Goods.wood, 40)
        petition = submit_concession_petition(sponsor, town, Goods.wood, kind, 1, 3, 0)
        petition['player_decision'] = 'approve'
    sponsor = next(a for a in buying.agents if a.output == Goods.furniture)
    pending = submit_concession_petition(sponsor, buying, Goods.food, 'exclusive_buying', 1, 3, 0)
    pending['player_review'] = True
    submit_concession_petition(sponsor, buying, Goods.furniture, 'exclusive_buying', 1, 3, 0)
    if regional_trade:
        trader = shipping.trader_agents[0]
        trader.inventory_export[Goods.wood] = 10
        shipping.market_charters.append(dict(id=1, good=Goods.wood.value, type='exclusive_route',
            sponsor_id=shipping.gov.agent.id, start_turn=1, expiry_turn=3, status='active', enforcement=.65))


def concession_state(value):
    if isinstance(value, list):
        return [concession_state(item) for item in value]
    if isinstance(value, dict):
        # These trace handles are omitted by the canonical snapshot export.
        return {key: concession_state(item) for key, item in value.items()
                if key not in ('petition_event_id', 'planner_decision_event_ids')}
    return value


def seed_in_transit_inventory(tiles):
    from goods import Goods

    source = next(tile for tile in tiles if tile.trader_agents
                  and any(not route.dst.wilderness for route in tile.routes.values()))
    route = next(route for route in source.routes.values() if not route.dst.wilderness)
    trader = source.trader_agents[0]
    trader.cash = 1000.0
    trader.trade_good = Goods.wood
    trader.destination_region = route.dst
    trader.inv_set(Goods.wood, 0)
    route.dst.recipes[Goods.wood]['price'] = 12.0
    capacity = int(source.recipes[Goods.wood]['maxinv'])
    trader.inventory_export[Goods.wood] = capacity
    route.post(trader, Goods.wood, capacity, unit_cost=1.0)
    route.deliver_pending()
    assert route.holdings_of(trader)[Goods.wood] == capacity


def seed_emergency_food(tiles, levy=False):
    from goods import Goods

    tile = next(tile for tile in tiles if not tile.wilderness and tile.gov
                and any(a.output == Goods.food for a in tile.agents)
                and any(not a.is_corporation and not a.is_government for a in tile.agents))
    tile.gov.emergency_food_policy = True
    tile.gov.target_food_reserve = 0
    tile.gov.agent.cash = 0.0 if levy else 10000.0
    tile.gov.add_food(tile, 0)
    tile.granary_stock = 20 if levy else 0
    if levy:
        tile.granary_handling_capacity = 9
        tile.granary_emergency_reserve = 2
    residents = [a for a in tile.agents if not a.is_corporation and not a.is_government
                 and not getattr(a, 'military_unit_id', None)]
    for resident in residents:
        resident.inv_set(Goods.food, 0)
    farmer = next(a for a in tile.agents if a.output == Goods.food)
    farmer.inv_set(Goods.food, 120)


def seed_storage_overflow(tiles):
    from goods import Goods

    trader = next(agent for tile in tiles for agent in tile.agents if agent.is_trader)
    trader.inv_set(Goods.food, 500)
    trader.inv_set(Goods.prepared_food, 500)
    person = next(agent for tile in tiles for agent in tile.agents
                  if agent.alive and not agent.is_trader and not agent.is_corporation
                  and not agent.is_government and not agent.is_native_child and agent.output != Goods.food)
    person.inv_set(Goods.food, 500)
    person.inv_set(Goods.prepared_food, 500)
    company = next(agent for tile in tiles for agent in tile.agents
                   if agent.alive and agent.is_corporation)
    company.inv_set(Goods.food, 10000)
    company.inv_set(Goods.prepared_food, 10000)


def seed_wilderness_household(tiles):
    """Give the isolated wilderness profile a real adult/dependent household."""
    from agent import Agent
    from goods import Goods

    region = max((tile for tile in tiles if tile.wilderness and not tile.is_ocean
                  and tile.elevation >= 0), key=lambda tile: tile.commons_capacity)
    adult = Agent(-22)
    child = Agent(-5)
    adult.region = child.region = region.name
    adult.is_homesteader = child.is_homesteader = True
    adult.homestead_since = child.homestead_since = 0
    adult.last_forage_turn = child.last_forage_turn = 0
    adult.output = Goods.none
    adult.energy_reserve_kcal = child.energy_reserve_kcal = 40000.0
    adult.calorie_deficit_kcal = child.calorie_deficit_kcal = 0.0
    adult.inv_set(Goods.food, 0)
    child.inv_set(Goods.food, 2)
    child.is_native_child = True
    child.calorie_need_kcal = 1000.0
    child.parent = adult
    adult.descendants.append(child)
    region.commons_capacity = max(100.0, region.commons_capacity)
    region.commons_food_stock = 100.0
    region.agents.extend((adult, child))
    region._native_wilderness_fixture_ids = (adult.id, child.id)
    return adult.id, child.id


def seed_frontier_claim(tiles, *, repelled=False, displacement=False,
                        foreign_wallet=False, force_new_province=False,
                        multiple=False, capacity_race=False, nations=()):
    """Seed a successful claim or force the customary-defense branch."""
    from agent import Agent
    from agent import _agentid_counter
    from goods import Goods

    if multiple:
        candidates = []
        for tile in tiles:
            if not tile.wilderness or tile.is_ocean or tile.elevation < 0:
                continue
            host = next(((getattr(neighbor, 'owner_nation', None),
                          getattr(neighbor, 'province', None))
                         for neighbor in tile.neighbors.values()
                         if getattr(neighbor, 'owner_nation', None) is not None
                         and getattr(neighbor, 'province', None) is not None
                         and len(neighbor.province.tiles) < getattr(neighbor.province, 'max_tiles', 5)), None)
            if (host is None
                    or candidates and host[0] is not candidates[0][1]
                    or capacity_race and candidates and host[1] is not candidates[0][2]
                    or any(tile in prior.neighbors.values() for prior, _, _ in candidates)):
                continue
            candidates.append((tile, *host))
            if len(candidates) == 2:
                break
        if len(candidates) != 2:
            raise AssertionError('Frontier multi-claim fixture needs two nonadjacent eligible tiles')
        if capacity_race:
            shared_province = candidates[0][2]
            shared_province.max_tiles = len(shared_province.tiles) + 1
            for tile, _, _ in candidates:
                for neighbor in tile.neighbors.values():
                    province = getattr(neighbor, 'province', None)
                    if province is not None and province is not shared_province:
                        province.max_tiles = 0
        claimants = []
        for tile, nation, province in candidates:
            settler = Agent(-22)
            settler.region = tile.name
            settler.output = Goods.none
            settler.cash = 20.0
            settler.is_homesteader = True
            settler.homestead_since = 0
            settler.last_forage_turn = 0
            settler.origin_nation = nation.name
            settler.home_currency = nation.currency
            tile.wilderness_pop = 0
            tile.agents.append(settler)
            claimants.append(dict(tile=tile.name, settler_id=settler.id,
                                  nation=nation.name, initial_province=province.name,
                                  expected_fresh=capacity_race and len(claimants) == 1))
        first = claimants[0]
        first.update(multiple_claims=claimants[1:], multiple=True,
                     capacity_race=capacity_race)
        first.update(expected_claim=True, province=first['initial_province'],
                     initial_population=1, native_population=0,
                     homesteader_ids=[claim['settler_id'] for claim in claimants])
        return first

    for tile in tiles:
        if not tile.wilderness or tile.is_ocean or tile.elevation < 0:
            continue
        for neighbor in tile.neighbors.values():
            nation = getattr(neighbor, 'owner_nation', None)
            province = getattr(neighbor, 'province', None)
            if nation is None or province is None:
                continue
            if not force_new_province and len(province.tiles) >= getattr(province, 'max_tiles', 5):
                continue
            if force_new_province:
                for adjacent in tile.neighbors.values():
                    if getattr(adjacent, 'owner_nation', None) is nation:
                        adjacent.province.max_tiles = 0
            settler = Agent(-22)
            settler.region = tile.name
            settler.output = Goods.none
            settler.cash = 20.0
            settler.is_homesteader = True
            settler.homestead_since = 0
            settler.last_forage_turn = 0
            settler.origin_nation = nation.name
            settler.home_currency = nation.currency
            if foreign_wallet:
                foreign_currency = next((n.currency for n in nations
                                         if n.currency != nation.currency), None)
                if foreign_currency is None:
                    raise AssertionError('Frontier wallet fixture needs a second currency')
                if settler.wallets is None:
                    settler.wallets = {}
                settler.wallets[foreign_currency] = 25.0
                neighbor.bank.fx_pool = max(100.0, neighbor.bank.fx_pool)
            tile.wilderness_pop = 2 if repelled else 6 if displacement else 0
            tile.agents.append(settler)
            if repelled or displacement:
                settler.military_xp = 0.0 if repelled else 0.5
                extra_homesteaders = 2 if repelled else 6
                for _ in range(extra_homesteaders):
                    native = Agent(-22)
                    native.region = tile.name
                    native.output = Goods.none
                    native.is_homesteader = True
                    native.homestead_since = 0
                    native.last_forage_turn = 0
                    native.origin_nation = nation.name
                    native.home_currency = nation.currency
                    native.military_xp = 0.0 if repelled else 0.5
                    tile.agents.append(native)
            wilderness_neighbors = [neighbor for neighbor in tile.neighbors.values()
                                    if neighbor.wilderness and not neighbor.is_ocean
                                    and neighbor.elevation >= 0]
            displaced_start_id = _agentid_counter[0]
            displaced_count = max(1, tile.wilderness_pop // 2) if displacement else 0
            return dict(tile=tile.name, settler_id=settler.id,
                        homesteader_ids=[actor.id for actor in tile.agents if actor.is_homesteader],
                        nation=nation.name, province=province.name,
                        expected_claim=not repelled, initial_population=(1 + 2 * repelled + 6 * displacement),
                        native_population=tile.wilderness_pop,
                        displaced_start_id=displaced_start_id, displaced_count=displaced_count,
                        wilderness_neighbors=[dict(name=neighbor.name,
                                                   population=neighbor.wilderness_pop)
                                              for neighbor in wilderness_neighbors])
    raise AssertionError('Frontier fixture needs wilderness beside a province with room')


def seed_migration_credit_outlook(region, turn, *, profitable=True, sector='furniture'):
    """Create a funded vacancy with a controlled production-sector outlook."""
    from agent import Agent
    from goods import Goods
    output = getattr(Goods, sector)
    recipe = region.recipes.get(output)
    input_good = recipe.get('input') if recipe else None
    if not recipe or input_good not in (Goods.wood, Goods.wool):
        raise AssertionError(f'Migration outlook fixture has no supported recipe for {sector}')
    from career_transitions import working_adult
    from households import rebuild
    rebuild(region, turn)
    buyer = next((actor for row in region.households.values() if row.get('members')
                  for actor in region.agents if actor.id == row.get('buyer_id')
                  and working_adult(actor, turn)), None)
    if buyer is None:
        raise AssertionError('Migration outlook fixture needs a working adult household buyer')
    workers = [actor for actor in region.agents
               if actor.alive and not actor.is_government and not actor.is_corporation
               and not actor.is_trader and not actor.is_native_child and actor is not buyer
               and actor.employer is None and actor.output not in (Goods.food, Goods.gov, Goods.none)]
    if len(workers) < 3:
        raise AssertionError('Migration outlook fixture needs three unassigned employees')
    selected_workers = workers[:3]
    selected_ids = {worker.id for worker in selected_workers}
    for plot in getattr(getattr(region, 'tenure', None), 'plots', ()):
        plot.tenant_ids = [ident for ident in plot.tenant_ids if ident not in selected_ids]
    for worker in selected_workers:
        worker.assigned_plot_id = None
    firm = Agent(turn)
    firm.region = firm.home_region = region.name
    firm.home_currency = region.home_currency
    firm._bank_ref = region.bank
    firm.is_corporation = True
    firm.company_name = 'Migration Credit Outlook Works'
    firm.output = output
    firm.employees = selected_workers
    firm.max_employees = 4
    # Make the single vacancy cover a household meal as well as meet payroll;
    # otherwise the fixture forecasts profit but never reaches the funded-job
    # suppression branch in the migration planner.
    wage_multiple = 8.0 if profitable else 24.0
    firm.wage = max(8.0, region.recipes[Goods.food]['price'] * wage_multiple)
    firm.shift_hours = 8.0
    firm.machinery_level = 1.0
    firm.broken_machinery = 0.0
    # Keep the firm operating through this turn's existing payroll and input
    # bill. The added vacancy still requires bank financing after production.
    firm.cash = 30.0
    firm.business_closed = False
    firm.credit_loss_turns = 20
    firm.credit_unprofitable_borrow_turns = 20
    firm.credit_result_turn = 0
    firm.native_credit_history = []
    firm.inv_set(input_good, 1000)
    firm.inv_set(output, 0)
    for existing_firm in region.agents:
        if existing_firm.is_corporation:
            existing_firm.business_closed = True
    for worker in firm.employees:
        worker.employer = firm
        worker.work_fatigue = 0.0
        worker.is_striking = worker.in_revolt = False
    region.agents.append(firm)
    # Can buy only a fraction of the meal; this ensures the planner evaluates
    # the funded-job branch instead of concluding that food is already covered.
    buyer.cash = 0.25
    # Give this household no current profession so the seeded vacancy is
    # reachable without enabling the separate career-mobility gate.
    buyer.output = Goods.none
    buyer.primary_livelihood = None
    buyer.inv_set(Goods.food, 0)
    buyer_row = next(row for row in region.households.values()
                     if row.get('buyer_id') == buyer.id)
    target_members = set(buyer_row['members'])
    # Keep one subsistence-failing household in the decision fixture. Other
    # residents remain fed so the planner cannot consume its three-move cap
    # before it evaluates the buyer whose job offer we are testing.
    for resident in region.agents:
        if (resident.id in target_members or resident.is_government
                or resident.is_corporation or resident.is_trader):
            continue
        resident.inv_set(Goods.food, 400)
        resident.inv_set(Goods.prepared_food, 400)
        resident.energy_reserve_kcal = 160000.0
        resident.calorie_deficit_kcal = 0.0
        resident.hungry_steps = 0.0
    buyer.inv_set(input_good, 0)
    sale_buyer = next((actor for actor in region.agents if actor.is_trader), None)
    if sale_buyer is None:
        sale_buyer = next(actor for actor in region.agents if actor.is_government)
    sale_buyer.cash = 1000.0
    farmer = next(actor for actor in region.agents if actor.output == Goods.food)
    farmer.inv_set(Goods.food, 10000)
    sale_turn = max(0, turn - 1)
    region.native_market_sales = [{'turn': sale_turn, 'buyer': sale_buyer.id,
                                  'good': output.name, 'quantity': 100}]
    region.economic_events = [*region.economic_events, {
        'kind': 'spot_sale', 'turn': sale_turn, 'payer_id': sale_buyer.id,
        'good': output.name, 'quantity': 100,
    }]
    return {'region': region.name, 'firm_id': firm.id, 'buyer_id': buyer.id,
            'expected_outlook': 'positive' if profitable else 'negative',
            'firm_opening_cash': 30.0,
            'target_member_ids': sorted(target_members),
            'employee_ids': [worker.id for worker in firm.employees],
            'sale_buyer_id': sale_buyer.id, 'sector': output.name,
            'input_good': input_good.name}


def seed_birth_benefits(regions, turn, benefits_enabled=True):
    """Force one resident birth plus a leave payment in the benefits profile."""
    from agent import _agentid_counter
    from labor_choice import career_lifecycle_age
    from goods import Goods
    region = next(tile for tile in regions if not tile.wilderness and tile.gov)
    for tile in regions:
        for actor in tile.agents:
            if actor.alive and not actor.is_government and not actor.is_corporation \
                    and not actor.is_trader and not actor.is_native_child:
                actor.last_reproduction = turn
    adults = [actor for actor in region.agents if actor.alive and not actor.is_government
              and not actor.is_corporation and not actor.is_trader
              and not actor.is_native_child and career_lifecycle_age(actor, turn) >= 18]
    if not adults:
        raise AssertionError('Birth-benefit fixture needs a resident adult')
    parent = adults[0]
    for actor in adults:
        actor.last_reproduction = turn
    parent.last_reproduction = turn - 10
    parent.inv_set(Goods.food, 10)
    parent.energy_reserve_kcal = 160000.0
    parent.calorie_deficit_kcal = 0.0
    parent.cash = 0.0
    parent._parental_leave_turns_remaining = 2
    government = region.gov
    import econsim_states
    fertility_government = next((candidate for candidate in econsim_states.governments
                                 if candidate is not government
                                 and candidate.currency == region.home_currency), None)
    if fertility_government is None:
        raise AssertionError('Birth-benefit fixture needs a second government in the same currency')
    for candidate in econsim_states.governments:
        candidate.citizen_ids.discard(parent.id)
    fertility_government._add_citizen(parent)
    government.fertility_multiplier = 1.0
    government.baby_bonus_enabled = False
    government.parental_leave_enabled = False
    fertility_government.fertility_multiplier = 1000.0
    fertility_government.baby_bonus_enabled = True
    fertility_government.baby_bonus_amount = 50.0
    fertility_government.parental_leave_enabled = True
    fertility_government.parental_leave_duration = 10
    fertility_government.parental_leave_amount_per_turn = 3.0
    fertility_government.agent.cash = max(1000.0, fertility_government.agent.cash)
    return {'region': region.name, 'parent_id': parent.id,
            'beneficiary_id': parent.id, 'seeded_leave_turns': 2,
            'fertility_government': fertility_government.name,
            'local_government': government.name,
            'benefits_enabled': benefits_enabled,
            'bonus': fertility_government.baby_bonus_amount,
            'leave_per_turn': fertility_government.parental_leave_amount_per_turn,
            'first_newborn_id': _agentid_counter[0]}


def seed_chain_immigration(regions, turn, *, interval=1, per_interval=2,
                           single_sponsor=False):
    """Configure a repeatable sponsor and immigration schedule for gate checks."""
    from agent import _agentid_counter
    from labor_choice import career_lifecycle_age
    tile = next(tile for tile in regions if not tile.wilderness and tile.gov
                and any(not actor.is_government and not actor.is_corporation and actor.alive
                        and career_lifecycle_age(actor, turn) > 20 for actor in tile.agents))
    tile.gov.immigration_enabled = True
    tile.gov.immigration_interval = interval
    tile.gov._last_immigration_turn = turn
    tile.gov.immigration_per_interval = per_interval
    sponsor = next(actor for actor in tile.agents if not actor.is_government
                   and not actor.is_corporation and actor.alive and actor.cash > 40
                   and career_lifecycle_age(actor, turn) > 20)
    if single_sponsor:
        for actor in tile.agents:
            if actor is sponsor or actor.is_government or actor.is_corporation or actor.is_trader:
                continue
            actor.cash = 0.0
    sponsor.cash = max(100, sponsor.cash)
    from goods import Goods
    sponsor.inv_set(Goods.food, 20)
    return {'region': tile.name, 'sponsor_id': sponsor.id,
            'interval': tile.gov.immigration_interval,
            'per_interval': tile.gov.immigration_per_interval,
            'first_immigrant_id': _agentid_counter[0]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--turns', type=int, default=32)
    parser.add_argument('--rng-audit', action='store_true',
                        help='Compare Python and native RNG signatures around regional resident shuffles.')
    parser.add_argument('--institutions', action='store_true', help='Exercise resident loans, interest and stocked charities.')
    parser.add_argument('--empty-settlement', action='store_true', help='Leave a settled province seat empty while retaining its external treasury.')
    parser.add_argument('--observations', action='store_true', help='Seed nonzero frozen health, work, faction and history state.')
    parser.add_argument('--charters', action='store_true', help='Exercise charter petitions, bid restrictions and route leakage.')
    parser.add_argument('--cargo', action='store_true', help='Exercise local bids with a trader at in-transit capacity.')
    parser.add_argument('--emergency-food', action='store_true', help='Exercise emergency public food procurement, levy and aid.')
    parser.add_argument('--emergency-food-levy', action='store_true', help='Exercise emergency food levies and granary releases.')
    parser.add_argument('--storage-overflow', action='store_true', help='Exercise food and prepared-food storage limits.')
    native_profile = parser.add_mutually_exclusive_group()
    native_profile.add_argument('--local-market', action='store_true', help='Enable the local market only.')
    native_profile.add_argument('--market-trade', action='store_true', help='Enable local markets, regional trade and FX.')
    native_profile.add_argument('--production', action='store_true', help='Enable production and seed a corporate workshop.')
    native_profile.add_argument('--household-lifecycle', action='store_true',
                                help='Run the isolated household lifecycle profile for population parity.')
    native_profile.add_argument('--population-starvation-death', action='store_true',
                                help='Force one high-risk starvation death under household_lifecycle.')
    native_profile.add_argument('--population-starvation-death-off', action='store_true',
                                help='Seed the same high-risk household but keep lifecycle mortality disabled.')
    native_profile.add_argument('--population-estate-death', action='store_true',
                                help='Seed a death with cash and bank deposits for estate-settlement parity.')
    native_profile.add_argument('--population-heir-estate-death', action='store_true',
                                help='Seed a death whose remaining cash and deposits pass to one heir.')
    native_profile.add_argument('--population-multi-heir-estate-death', action='store_true',
                                help='Split estate cash, deposits, debt and wage claims across two heirs.')
    native_profile.add_argument('--population-multi-heir-estate-off', action='store_true',
                                help='Seed the same two-heir estate while lifecycle settlement is disabled.')
    native_profile.add_argument('--population-bankless-estate-death', action='store_true',
                                help='Force a wilderness death and verify its estate remains unclaimed.')
    native_profile.add_argument('--population-route-cargo-death', action='store_true',
                                help='Kill a resident with route cargo and verify cargo reclamation.')
    native_profile.add_argument('--population-route-cargo-off', action='store_true',
                                help='Keep the seeded resident and route cargo with lifecycle disabled.')
    native_profile.add_argument('--food-spoilage', action='store_true',
                                help='Run the isolated food-spoilage profile for account parity.')
    native_profile.add_argument('--foraging', action='store_true',
                                help='Run the isolated commons-foraging profile for food and work parity.')
    native_profile.add_argument('--disease', action='store_true',
                                help='Run only the existing disease gate for isolated disease parity.')
    native_profile.add_argument('--production-population', action='store_true',
                                help='Run production and household lifecycle together for agent parity.')
    native_profile.add_argument('--population-health', action='store_true',
                                help='Run household lifecycle with disease mortality modifiers enabled.')
    native_profile.add_argument('--population-health-trade', action='store_true',
                                help='Run disease, household lifecycle and trade-route disease transmission.')
    native_profile.add_argument('--population-benefits', action='store_true',
                                help='Run household lifecycle with baby bonuses and parental leave enabled.')
    native_profile.add_argument('--population-benefits-off', action='store_true',
                                help='Force a birth while keeping the birth-benefit gate disabled.')
    native_profile.add_argument('--population-infant-loss', action='store_true',
                                help='Force an infant loss from contaminated water under household_lifecycle.')
    native_profile.add_argument('--population-age-boundary', action='store_true',
                                help='Move one resident through the age-14 livelihood-entry threshold.')
    native_profile.add_argument('--population-immigration', action='store_true',
                                help='Run household lifecycle with chain immigration enabled.')
    native_profile.add_argument('--population-migration-immigration', action='store_true',
                                help='Run migration, chain immigration and lifecycle together.')
    native_profile.add_argument('--population-growth', action='store_true',
                                help='Run lifecycle, chain immigration, birth benefits, and frontier claims together.')
    native_profile.add_argument('--population-migration-immigration-cross-bank', action='store_true',
                                help='Combine immigration with a scheduled cross-bank household arrival.')
    native_profile.add_argument('--chain-immigration', action='store_true',
                                help='Isolate chain immigration with a seeded government interval.')
    native_profile.add_argument('--chain-immigration-off', action='store_true',
                                help='Configure immigration but keep the chain-immigration gate disabled.')
    native_profile.add_argument('--migration', action='store_true',
                                help='Isolate migration with a seeded scheduled household arrival.')
    native_profile.add_argument('--migration-off', action='store_true',
                                help='Seed a scheduled arrival while keeping the migration gate disabled.')
    native_profile.add_argument('--migration-cross-bank-arrival', action='store_true',
                                help='Seed a scheduled move between adjacent regions with separate banks.')
    native_profile.add_argument('--migration-planning', action='store_true',
                                help='Isolate migration with a seeded subsistence failure and open destination commons.')
    native_profile.add_argument('--frontier-claim', action='store_true',
                                help='Force a successful wilderness claim under frontier_claims.')
    native_profile.add_argument('--frontier-claim-repelled', action='store_true',
                                help='Force a claim attempt repelled by customary inhabitants.')
    native_profile.add_argument('--frontier-claim-repelled-off', action='store_true',
                                help='Seed the same defended claim while frontier_claims is disabled.')
    native_profile.add_argument('--frontier-claim-displacement', action='store_true',
                                help='Force a successful claim with native displacement and refugees.')
    native_profile.add_argument('--frontier-claim-displacement-off', action='store_true',
                                help='Seed the same population while frontier_claims is disabled.')
    native_profile.add_argument('--frontier-claim-off', action='store_true',
                                help='Seed the same claim candidate with frontier_claims disabled.')
    native_profile.add_argument('--frontier-claim-wallets', action='store_true',
                                help='Claim with a foreign-currency resident wallet to exercise immediate conversion.')
    native_profile.add_argument('--frontier-claim-wallets-off', action='store_true',
                                help='Seed a foreign-currency wallet while frontier claims are disabled.')
    native_profile.add_argument('--frontier-claim-foundation', action='store_true',
                                help='Force an adjacent claim to found a province with a new government seat.')
    native_profile.add_argument('--frontier-claim-foundation-off', action='store_true',
                                help='Force a foundation candidate while frontier claims are disabled.')
    native_profile.add_argument('--frontier-claim-multiple', action='store_true',
                                help='Seed two independent successful frontier claims in one turn.')
    native_profile.add_argument('--frontier-claim-multiple-off', action='store_true',
                                help='Seed two frontier claims while the claim gate is disabled.')
    native_profile.add_argument('--frontier-claim-capacity-race', action='store_true',
                                help='Seed two claims competing for one remaining province tile slot.')
    native_profile.add_argument('--frontier-claim-capacity-race-off', action='store_true',
                                help='Seed the same capacity race while frontier claims are disabled.')
    parser.add_argument('--migration-credit-outlook', action='store_true',
                        help='Seed profitable-company credit after the 20-turn loss window.')
    parser.add_argument('--migration-credit-outlook-negative', action='store_true',
                        help='Seed a vacancy whose operating outlook remains negative after the loss window.')
    parser.add_argument('--migration-outlook-sector', choices=('furniture', 'cloth'), default='furniture',
                        help='Production chain for the migration credit-outlook fixture.')
    parser.add_argument('--migration-payroll-shortfall', action='store_true',
                        help='Start the profitable credit fixture below its opening payroll requirement.')
    parser.add_argument('--migration-payroll-arrears', action='store_true',
                        help='Seed an unpaid worker claim for insolvent payroll closeout.')
    parser.add_argument('--migration-payroll-foreign-wallet', action='store_true',
                        help='Pay the insolvency claim into a worker wallet on another bank.')
    parser.add_argument('--migration-frozen-bank', action='store_true',
                        help='Check migration choices with the source bank frozen.')
    parser.add_argument('--migration-credit-capacity-exhausted', action='store_true',
                        help='Check a profitable vacancy when the source bank cannot lend.')
    parser.add_argument('--migration-cooldown', action='store_true',
                        help='Put the first household inside its migration cooldown.')
    parser.add_argument('--migration-destination-full', action='store_true',
                        help='Remove destination commons capacity before planning.')
    parser.add_argument('--chain-immigration-interval', type=int, default=1,
                        help='Configured turns between chain-immigration arrivals.')
    parser.add_argument('--chain-immigration-per-interval', type=int, default=2,
                        help='Configured arrivals per chain-immigration interval.')
    parser.add_argument('--chain-immigration-single-sponsor', action='store_true',
                        help='Make one resident the only eligible immigration sponsor.')
    native_profile.add_argument('--wilderness', action='store_true',
                                help='Run unclaimed regions with foraging, household food, and lifecycle.')
    native_profile.add_argument('--wilderness-arrival', action='store_true',
                                help='Combine wilderness dependencies with migration and arrive a household on wilderness.')
    native_profile.add_argument('--wilderness-arrival-off', action='store_true',
                                help='Seed the same household journey while the migration gate is disabled.')
    native_profile.add_argument('--native-preview', action='store_true',
                                help='Run all gameplay mechanisms currently integrated into the native turn loop.')
    parser.add_argument('--corporate-shift-hours', type=float, default=8.0,
                        help='Set the workshop shift length; requires --production.')
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    combined_population_migration_immigration = (
        args.population_migration_immigration
        or args.population_migration_immigration_cross_bank)
    if args.corporate_shift_hours <= 0:
        parser.error('--corporate-shift-hours must be positive')
    if args.chain_immigration_interval < 1 or args.chain_immigration_per_interval < 1:
        parser.error('chain immigration interval and arrival count must be positive')
    if (args.chain_immigration_interval != 1 or args.chain_immigration_per_interval != 2
            or args.chain_immigration_single_sponsor
            ) and not (args.chain_immigration or args.chain_immigration_off
                       or combined_population_migration_immigration):
        parser.error('chain immigration schedule options require a chain-immigration fixture')
    if (args.migration_credit_outlook or args.migration_credit_outlook_negative) and not args.migration_planning:
        parser.error('migration credit outlook fixtures require --migration-planning')
    if args.migration_outlook_sector != 'furniture' and not (
            args.migration_credit_outlook or args.migration_credit_outlook_negative):
        parser.error('--migration-outlook-sector requires a migration credit outlook fixture')
    if args.migration_credit_outlook and args.migration_credit_outlook_negative:
        parser.error('choose only one migration credit outlook fixture')
    if args.migration_payroll_shortfall and not args.migration_credit_outlook:
        parser.error('--migration-payroll-shortfall requires --migration-credit-outlook')
    if args.migration_payroll_arrears and not (args.migration_payroll_shortfall
                                                and args.migration_credit_capacity_exhausted):
        parser.error('--migration-payroll-arrears requires payroll shortfall and exhausted capacity')
    if args.migration_payroll_foreign_wallet and not args.migration_payroll_arrears:
        parser.error('--migration-payroll-foreign-wallet requires --migration-payroll-arrears')
    migration_guard_fixture = (args.migration_frozen_bank or args.migration_credit_capacity_exhausted
                               or args.migration_cooldown or args.migration_destination_full)
    if migration_guard_fixture and not args.migration_planning:
        parser.error('migration guard fixtures require --migration-planning')
    if args.migration_credit_capacity_exhausted and not (args.migration_credit_outlook or args.migration_credit_outlook_negative):
        parser.error('--migration-credit-capacity-exhausted requires a migration credit outlook fixture')
    if args.corporate_shift_hours != 8.0 and not (args.production or args.production_population or args.native_preview):
        parser.error('--corporate-shift-hours requires --production or --production-population')
    from sim_server.sim_server import SimServer
    from simulation_semantics import canonical_state
    from world_config import GAMEPLAY_FLAGS_VERSION, resolve_gameplay_flags
    from goods import Goods
    from check_native_trace import check
    profile = ('native_preview' if args.native_preview else
               'isolate:disease' if args.disease else
               'population_health_trade' if args.population_health_trade else
               'population_health' if args.population_health else
               'population_benefits' if args.population_benefits else
               'population_growth' if args.population_growth else
               'isolate:household_lifecycle' if args.population_benefits_off else
               'isolate:household_lifecycle' if args.population_infant_loss else
               'isolate:household_lifecycle' if args.population_age_boundary else
               'population_migration_immigration' if combined_population_migration_immigration else
               'population_immigration' if args.population_immigration else
               'isolate:chain_immigration' if args.chain_immigration else
               'isolate:household_lifecycle' if args.chain_immigration_off else
               'isolate:frontier_claims' if args.frontier_claim or args.frontier_claim_repelled
                   or args.frontier_claim_displacement or args.frontier_claim_wallets
                   or args.frontier_claim_foundation or args.frontier_claim_multiple
                   or args.frontier_claim_capacity_race else
               'isolate:wilderness' if args.population_bankless_estate_death else
               'population_wilderness_migration' if args.wilderness_arrival else
               'isolate:wilderness' if args.wilderness_arrival_off else
               'isolate:household_lifecycle' if args.population_starvation_death or args.population_estate_death or args.population_heir_estate_death or args.population_multi_heir_estate_death or args.population_route_cargo_death else
               'isolate:household_lifecycle' if args.migration_off else
               'isolate:migration' if args.migration or args.migration_cross_bank_arrival or args.migration_planning else
               'isolate:wilderness' if args.wilderness else
               'market_trade' if args.market_trade else 'isolate:local_market' if args.local_market
               else 'production_population' if args.production_population else
               'isolate:production' if args.production else
               'isolate:household_lifecycle' if args.household_lifecycle else
               'isolate:food_spoilage' if args.food_spoilage else
               'isolate:foraging' if args.foraging else 'core')
    production_enabled = args.production or args.production_population or args.native_preview
    lifecycle_enabled = (args.household_lifecycle or args.production_population or args.population_health
                         or args.population_health_trade
                         or args.population_benefits or args.population_benefits_off
                         or args.population_growth
                         or args.population_infant_loss
                         or args.population_age_boundary
                         or combined_population_migration_immigration
                         or args.population_route_cargo_death
                         or args.population_starvation_death or args.population_estate_death
                         or args.population_heir_estate_death
                         or args.population_multi_heir_estate_death
                         or args.population_bankless_estate_death
                         or args.migration_off or args.native_preview)
    lifecycle_enabled = (lifecycle_enabled or args.population_immigration or args.population_growth
                         or combined_population_migration_immigration or args.chain_immigration_off
                         or args.wilderness or args.wilderness_arrival
                         or args.wilderness_arrival_off)
    market_enabled = profile in ('isolate:local_market', 'market_trade', 'native_preview')
    gameplay_flags = resolve_gameplay_flags(profile=profile)
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology='hex', gameplay_profile=profile,
                       gameplay_flags=gameplay_flags, trace_enabled=False)
    # Preserve the planner's ordered transition decisions even after journeys
    # arrive and disappear from the final region snapshots.
    import sim_engine
    python_migration_plans = []
    original_run_migrations = sim_engine.run_migrations
    def audited_run_migrations(turn, regions):
        events = original_run_migrations(turn, regions)
        for event in events:
            if not event.get('planned'):
                continue
            source = next(region for region in regions if region.name == event['from'])
            journey = next(move for move in source.subsistence_journeys
                           if move['departure_turn'] == turn
                           and event['agent_id'] in move['member_ids'])
            python_migration_plans.append({
                'turn': turn, 'region': event['from'], 'actor_id': event['agent_id'],
                'destination': event['to'], 'member_ids': journey['member_ids']})
        return events
    sim_engine.run_migrations = audited_run_migrations
    repelled_claim_fixture = args.frontier_claim_repelled or args.frontier_claim_repelled_off
    displacement_claim_fixture = args.frontier_claim_displacement or args.frontier_claim_displacement_off
    wallet_claim_fixture = args.frontier_claim_wallets or args.frontier_claim_wallets_off
    foundation_claim_fixture = args.frontier_claim_foundation or args.frontier_claim_foundation_off
    multiple_claim_fixture = args.frontier_claim_multiple or args.frontier_claim_multiple_off
    capacity_race_fixture = (args.frontier_claim_capacity_race
                             or args.frontier_claim_capacity_race_off)
    frontier_claim_fixture = (seed_frontier_claim(server.tiles, repelled=repelled_claim_fixture,
                                                   displacement=displacement_claim_fixture,
                                                   foreign_wallet=wallet_claim_fixture,
                                                   force_new_province=foundation_claim_fixture,
                                                   multiple=multiple_claim_fixture or capacity_race_fixture,
                                                   capacity_race=capacity_race_fixture,
                                                   nations=server.nations)
                              if args.frontier_claim or repelled_claim_fixture or displacement_claim_fixture
                              or args.frontier_claim_off or wallet_claim_fixture or foundation_claim_fixture
                              or multiple_claim_fixture
                              or capacity_race_fixture
                              else None)
    if frontier_claim_fixture is not None:
        frontier_claim_fixture['population_total_before'] = sum(
            sum(1 for actor in tile.agents if actor.alive) + tile.wilderness_pop
            for tile in server.tiles)
    lifecycle_template = None
    if (lifecycle_enabled or args.chain_immigration or args.frontier_claim_displacement
            or args.frontier_claim_foundation or args.frontier_claim_capacity_race):
        from agent import Agent, _agentid_counter
        counter = _agentid_counter[0]
        lifecycle_template = Agent(0)
        _agentid_counter[0] = counter
        lifecycle_template.id = 0
        if lifecycle_enabled:
            for tile in server.tiles:
                if tile.wilderness and not (args.wilderness or args.wilderness_arrival):
                    continue
                for person in tile.agents:
                    if person.is_government or person.is_corporation:
                        continue
                    person.inv_set(Goods.food, 400)
                    person.energy_reserve_kcal = 160000.0
                    person.calorie_deficit_kcal = 0.0
                    person.hungry_steps = 0.0
    population_death_fixture = None
    population_death_person = None
    population_estate_fixture = None
    population_wage_claim_fixture = None
    population_cargo_fixture = None
    population_bankless_estate_fixture = None
    wilderness_arrival_fixture = None
    if args.population_route_cargo_death or args.population_route_cargo_off:
        candidates = [(region, actor) for region in server.tiles if not region.wilderness
                      and region.bank is not None
                      and any(not route.dst.wilderness for route in region.routes.values())
                      for actor in region.agents
                      if actor.alive and not actor.is_government and not actor.is_corporation
                      and not actor.is_trader and not actor.is_lord and actor.output == Goods.food]
        if not candidates:
            raise AssertionError('Route-cargo death fixture needs a resident in a route region')
        tile, person = candidates[0]
    elif (args.population_starvation_death or args.population_starvation_death_off
            or args.population_estate_death or args.population_heir_estate_death
            or args.population_multi_heir_estate_death
            or args.population_multi_heir_estate_off):
        candidates = [(tile, person) for tile in server.tiles if not tile.wilderness
                      for person in tile.agents if person.alive and not person.is_government
                      and not person.is_corporation and not person.is_trader and not person.is_lord
                      and not person.is_native_child and person.employer is None
                      and person.output == Goods.food]
        if not candidates:
            raise AssertionError('Starvation fixture needs an unassigned household food producer')
        tile, person = candidates[0]
        # Freeze out the one-time opening pantry and local relief so the
        # seeded hunger state survives until the life-cycle mortality phase.
        tile.food_economy_version = 2
        tile.food_initialization = {'mode': 'authored', 'turn': server.turn}
        for resident in tile.agents:
            if resident.is_government or resident.is_corporation or resident.is_trader:
                continue
            resident.inv_set(Goods.food, 0)
            resident.inv_set(Goods.prepared_food, 0)
            if tile.bank is not None:
                tile.bank.deposits[resident] = 0.0
        if tile.gov is not None:
            tile.gov.agent.cash = 0.0
            tile.gov.agent.inv_set(Goods.food, 0)
        if tile.charity is not None:
            tile.charity.agent.cash = 0.0
            tile.charity.agent.inv_set(Goods.food, 0)
        tile.granary_stock = 0.0
        if (args.population_estate_death or args.population_heir_estate_death
                or args.population_multi_heir_estate_death
                or args.population_multi_heir_estate_off):
            person.cash = 100.0
            if tile.bank is not None:
                tile.bank.Deposit(person, 50.0, trace_region=tile, t=server.turn,
                                  reason='population_estate_fixture')
            population_estate_fixture = dict(region=tile.name, actor_id=person.id,
                                             cash_before_deposit=100.0, deposit=50.0)
            if (args.population_estate_death or
                    args.population_multi_heir_estate_death
                    or args.population_multi_heir_estate_off):
                remote_account = next((candidate for candidate in server.tiles
                                       if candidate.bank is not None
                                       and candidate.bank is not tile.bank), None)
                if remote_account is None:
                    raise AssertionError('Multi-heir estate fixture needs a second bank')
                remote_account.bank.Deposit(
                    person, 20.0, trace_region=remote_account, t=server.turn,
                    reason='population_estate_remote_fixture')
                population_estate_fixture['remote_bank_region'] = remote_account.name
                population_estate_fixture['remote_deposit'] = 20.0
                if args.population_multi_heir_estate_death or args.population_multi_heir_estate_off:
                    from econsim_trade_money import Loan
                    remote_loan = Loan(remote_account.bank, person, 30.0,
                                       remote_account.bank.interest_rate)
                    person.loans.append(remote_loan)
                    remote_account.bank.loans.append(remote_loan)
                    remote_account.bank.total_liabilities += remote_loan.principle
                    population_estate_fixture['remote_loan_principal'] = \
                        remote_loan.principle
            if (args.population_heir_estate_death or args.population_multi_heir_estate_death
                    or args.population_multi_heir_estate_off):
                heir = next(actor for actor in tile.agents if actor is not person and actor.alive
                            and not actor.is_government and not actor.is_corporation
                            and not actor.is_trader)
                heirs = [heir]
                if args.population_multi_heir_estate_death or args.population_multi_heir_estate_off:
                    second_heir = next(actor for actor in tile.agents
                                       if actor is not person and actor is not heir and actor.alive
                                       and not actor.is_government and not actor.is_corporation
                                       and not actor.is_trader)
                    heirs.append(second_heir)
                person.descendants = heirs
                for descendant in heirs:
                    descendant.descendants = []
                # Include ordinary movable goods in the multi-heir estate.
                # Unlike route cargo, these units must be split to heirs by
                # the estate distribution rule and removed from the decedent.
                if args.population_multi_heir_estate_death or args.population_multi_heir_estate_off:
                    from goods import Goods
                    person.inv_set(Goods.wood, 7)
                    person.inv_set(Goods.furniture, 3)
                    population_estate_fixture['inventory_goods'] = {
                        'wood': 7, 'furniture': 3}
                population_estate_fixture['heir_id'] = heir.id
                population_estate_fixture['heir_ids'] = [descendant.id for descendant in heirs]
                population_estate_fixture['heir_count'] = len(heirs)
                from econsim_trade_money import Loan
                estate_loan = Loan(tile.bank, person, 200.0, tile.bank.interest_rate)
                person.loans.append(estate_loan)
                tile.bank.loans.append(estate_loan)
                tile.bank.total_liabilities += estate_loan.principle
                population_estate_fixture['loan_principal'] = estate_loan.principle
            firm = next((actor for region in server.tiles for actor in region.agents
                         if actor.alive and actor.is_corporation), None)
            if firm is None:
                excluded = {person.id, *population_estate_fixture.get('heir_ids', ())}
                firm = next(actor for region in server.tiles if not region.wilderness
                            for actor in region.agents if actor.alive and actor is not person
                            and actor.id not in excluded
                            and not actor.is_government and not actor.is_trader)
                firm.is_corporation = True
                firm.company_name = 'Population Estate Fixture Firm'
            employees = list(getattr(firm, 'employees', ()) or ())
            if not employees:
                heir_id = population_estate_fixture.get('heir_id')
                employee = next(actor for region in server.tiles if not region.wilderness
                                for actor in region.agents if actor.alive
                                and actor.id not in {person.id, firm.id, heir_id}
                                and not actor.is_government and not actor.is_trader
                                and not actor.is_corporation)
                employee.employer = firm
                firm.employees = [employee]
            previous_owner = getattr(firm, 'owner', None)
            if previous_owner is not None:
                previous_owner.company_owned = None
            firm.owner = person
            person.company_owned = firm
            firm.business_closed = True
            from economy.actor_accounts import accrue_wage_arrear
            claim = 8.0
            accrue_wage_arrear(firm, person.id, claim, worker=person)
            firm.wage_liabilities = list(getattr(firm, 'wage_liabilities', ()) or ()) + [
                {'worker_id': person.id, 'turn': server.turn, 'amount': claim, 'status': 'unpaid'}]
            population_wage_claim_fixture = dict(region=tile.name, firm_id=firm.id,
                                                 worker_id=person.id, amount=claim,
                                                 heir_id=population_estate_fixture.get('heir_id'))
            population_estate_fixture['company_id'] = firm.id
        person.cash = 0
        person.energy_reserve_kcal = 0.0
        person.calorie_deficit_kcal = 1_000_000.0
        person.hungry_steps = 100.0
        population_death_person = person
        population_death_fixture = dict(region=tile.name, actor_id=person.id,
                                        lifecycle_enabled=not (args.population_starvation_death_off
                                                               or args.population_multi_heir_estate_off),
                                        population_total_before=sum(
                                            sum(1 for actor in region.agents if actor.alive)
                                            + region.wilderness_pop for region in server.tiles))
    if args.population_route_cargo_death or args.population_route_cargo_off:
        from goods import Goods
        route = next(route for route in tile.routes.values() if not route.dst.wilderness)
        person.trade_good = Goods.wood
        person.destination_region = route.dst
        person.inv_set(Goods.food, 0)
        person.inv_set(Goods.prepared_food, 0)
        person.inv_set(Goods.wood, 7)
        person.inv_set(Goods.furniture, 3)
        person.cash = 0.0
        person.energy_reserve_kcal = 0.0
        person.calorie_deficit_kcal = 1_000_000.0
        person.hungry_steps = 100.0
        from econsim_trade_money import Loan
        estate_loan = Loan(tile.bank, person, 20.0, 0.01)
        person.loans.append(estate_loan)
        tile.bank.loans.append(estate_loan)
        tile.bank.total_liabilities += estate_loan.principle
        tile.food_economy_version = 2
        tile.food_initialization = {'mode': 'authored', 'turn': server.turn}
        for resident in tile.agents:
            if resident.is_government or resident.is_corporation or resident.is_trader:
                continue
            resident.inv_set(Goods.food, 0)
            resident.inv_set(Goods.prepared_food, 0)
            if tile.bank is not None:
                tile.bank.deposits[resident] = 0.0
        # Exercise all four stages of heirless bad-debt absorption: leave a
        # small capital cushion, one depositor balance, and treasury cash so
        # the $20 write-off reaches the residual-equity stage.
        depositor = next(resident for resident in tile.agents
                         if resident is not person and resident.alive
                         and not resident.is_government and not resident.is_corporation
                         and not resident.is_trader)
        tile.bank.capital = 5.0
        tile.bank.deposits[depositor] = 5.0
        tile.bank.total_deposits += 5.0
        if tile.gov is not None:
            tile.gov.agent.cash = 5.0
            tile.gov.agent.inv_set(Goods.food, 0)
        if tile.charity is not None:
            tile.charity.agent.cash = 0.0
            tile.charity.agent.inv_set(Goods.food, 0)
        tile.granary_stock = 0.0
        person.inventory_export[Goods.wood.value] = 20
        parked = [0] * len(Goods)
        parked[Goods.food.value] = 5
        parked[Goods.wood.value] = 3
        parked[Goods.furniture.value] = 2
        person.parked_foreign = {route.dst.name: parked}
        if route.post(person, Goods.wood, 20, unit_cost=1.0) != 20:
            raise AssertionError('Could not seed route cargo for dying trader')
        route.deliver_pending()
        population_death_person = person
        population_death_fixture = dict(region=tile.name, actor_id=person.id,
                                        lifecycle_enabled=not (args.population_route_cargo_off
                                                               or args.population_multi_heir_estate_off),
                                        population_total_before=sum(
                                            sum(1 for actor in region.agents if actor.alive)
                                            + region.wilderness_pop for region in server.tiles))
        population_cargo_fixture = dict(region=tile.name, route=route.name,
                                        actor_id=person.id, good=Goods.wood.value,
                                        units=20, parked_region=route.dst.name,
                                        loan_principal=estate_loan.principle,
                                        writeoff_waterfall={'capital': 5.0,
                                                            'depositor_pool': 5.0,
                                                            'treasury_cash': 5.0},
                                        inventory_goods={'wood': 7, 'furniture': 3},
                                        parked_goods={'food': 5, 'wood': 3, 'furniture': 2})
    birth_benefits_fixture = None
    if args.population_benefits or args.population_benefits_off:
        birth_benefits_fixture = seed_birth_benefits(
            server.tiles, server.turn, benefits_enabled=args.population_benefits)
    infant_loss_fixture = None
    if args.population_infant_loss:
        from labor_choice import career_lifecycle_age
        region = next(tile for tile in server.tiles if not tile.wilderness and tile.gov)
        adults = [actor for actor in region.agents if actor.alive and not actor.is_government
                  and not actor.is_corporation and not actor.is_trader
                  and not actor.is_native_child and career_lifecycle_age(actor, server.turn) >= 18]
        if not adults:
            raise AssertionError('Infant-loss fixture needs a resident adult')
        for tile in server.tiles:
            for actor in tile.agents:
                if actor.alive and not actor.is_government and not actor.is_corporation \
                        and not actor.is_trader and not actor.is_native_child:
                    actor.last_reproduction = server.turn
        for parent in adults:
            parent.last_reproduction = server.turn - 10
            parent.inv_set(Goods.food, 20)
            parent.energy_reserve_kcal = 160000.0
            parent.calorie_deficit_kcal = 0.0
        region.pollution_water = 1000.0
        region.buildings = [building for building in region.buildings
                            if getattr(building, 'name', '') != 'trunk_sewer']
        from government import find_government_for_agent
        government = find_government_for_agent(adults[0]) or region.gov
        government.fertility_multiplier = 1000.0
        infant_loss_fixture = dict(region=region.name, parent_ids=[actor.id for actor in adults],
                                   pollution_water=region.pollution_water)
    age_boundary_fixture = None
    if args.population_age_boundary:
        from goods import Goods
        region = next(tile for tile in server.tiles if not tile.wilderness and tile.agents)
        candidates = [person for person in region.agents if person.alive
                      and not person.is_government and not person.is_corporation
                      and not person.is_trader and not person.is_native_child
                      and not person.is_lord and person.employer is None
                      and getattr(person, 'assigned_plot_id', None) is None
                      and person.output not in (Goods.none, Goods.gov, Goods.food)]
        if len(candidates) < 2:
            raise AssertionError('Age-boundary fixture needs two unassigned residents')
        crossing, below = candidates[:2]
        for person, age in ((crossing, 14), (below, 13)):
            person.is_native_child = True
            person.birth_round = server.turn + 1 - age
            person.primary_livelihood = None
            person.last_reproduction = server.turn
        age_boundary_fixture = dict(region=region.name,
                                    crossing_id=crossing.id, crossing_age=14,
                                    crossing_livelihood=getattr(crossing.output, 'name', None),
                                    below_id=below.id, below_age=13)
    chain_immigration_fixture = None
    if (args.chain_immigration or args.chain_immigration_off
            or combined_population_migration_immigration):
        chain_immigration_fixture = seed_chain_immigration(
            server.tiles, server.turn,
            interval=args.chain_immigration_interval,
            per_interval=args.chain_immigration_per_interval,
            single_sponsor=args.chain_immigration_single_sponsor)
        chain_immigration_fixture['population_total_before'] = sum(
            sum(1 for actor in tile.agents if actor.alive) + tile.wilderness_pop
            for tile in server.tiles)
        chain_immigration_fixture['journeys_before'] = {
            tile.name: copy.deepcopy(getattr(tile, 'subsistence_journeys', []))
            for tile in server.tiles}
    migration_cross_bank_fixture = None
    if args.migration_cross_bank_arrival or args.population_migration_immigration_cross_bank:
        from households import rebuild
        from career_transitions import working_adult
        immigration_region = (chain_immigration_fixture['region']
                              if args.population_migration_immigration_cross_bank else None)
        bank_pair = next(((tile, neighbor) for tile in server.tiles
                          if not tile.wilderness and tile.gov and tile.bank is not None
                          and tile.name != immigration_region
                          for neighbor in tile.neighbors.values()
                          if not neighbor.is_ocean and neighbor.bank is not None
                          and neighbor.name != immigration_region
                          and neighbor.bank is not tile.bank
                          and tile.home_currency == neighbor.home_currency), None)
        if bank_pair is None:
            raise AssertionError('Could not find an adjacent same-currency cross-bank region pair')
        source, destination = bank_pair
        rebuild(source, server.turn)
        # Keep a same-turn charity donation from obscuring the migration
        # cash/deposit transfer under test.
        for region in (source, destination):
            if region.charity is not None:
                region.charity.wealth_donation_threshold = 1e20
        family = next((row for row in source.households.values()
                       if row['members'] and row['buyer_id']
                       and working_adult(next((a for a in source.agents if a.id == row['buyer_id']), None), server.turn)), None)
        if family is None:
            raise AssertionError('Could not seed a cross-bank household arrival')
        person = next(a for a in source.agents if a.id == family['buyer_id'])
        person.cash = 100.0
        source.bank.Deposit(person, 40.0, trace_region=source, t=server.turn,
                            reason='migration_cross_bank_fixture')
        journey = {'departure_turn': server.turn - 1, 'arrival_turn': server.turn + 1,
                   'destination': destination.name, 'member_ids': list(family['members']),
                   'meal_need': 0, 'reason': 'local_subsistence_failed'}
        source.subsistence_journeys = [journey]
        for member in source.agents:
            if member.id in journey['member_ids']:
                member.subsistence_journey = dict(journey)
        migration_cross_bank_fixture = dict(source=source.name, destination=destination.name,
            actor_id=person.id, amount=40.0, source_bank_total_at_start=source.bank.total_deposits,
            destination_bank_total_at_start=destination.bank.total_deposits,
            same_currency=source.home_currency == destination.home_currency,
            charity_threshold=1e20)
    migration_off_fixture = None
    if args.migration or args.migration_off:
        from households import rebuild
        from career_transitions import working_adult
        source = next(tile for tile in server.tiles if not tile.wilderness and tile.gov
                      and any(not neighbor.is_ocean for neighbor in tile.neighbors.values()))
        destination = next(neighbor for neighbor in source.neighbors.values()
                           if not neighbor.is_ocean and getattr(neighbor, 'elevation', 0) >= 0)
        rebuild(source, server.turn)
        family = next((row for row in source.households.values()
                       if row['members'] and row['buyer_id']
                       and working_adult(next((a for a in source.agents if a.id == row['buyer_id']), None), server.turn)), None)
        if family is None:
            raise AssertionError('Could not seed a household migration arrival')
        journey = {'departure_turn': server.turn - 1, 'arrival_turn': server.turn + 1,
                   'destination': destination.name, 'member_ids': list(family['members']),
                   'meal_need': 0, 'reason': 'local_subsistence_failed'}
        source.subsistence_journeys = [journey]
        for person in source.agents:
            if person.id in journey['member_ids']:
                person.subsistence_journey = dict(journey)
        if args.migration_off:
            migration_off_fixture = dict(region=source.name, destination=destination.name,
                                         actor_id=family['buyer_id'], journey=dict(journey))
    migration_credit_fixture = None
    if args.migration_planning or args.population_migration_immigration:
        immigration_region = (chain_immigration_fixture['region']
                              if args.population_migration_immigration else None)
        source = next(tile for tile in server.tiles if tile.name != immigration_region
                      and not tile.wilderness and tile.gov
                      and any(not neighbor.is_ocean for neighbor in tile.neighbors.values()))
        destination = next(neighbor for neighbor in source.neighbors.values()
                           if not neighbor.is_ocean and getattr(neighbor, 'elevation', 0) >= 0)
        source.commons_capacity = 0
        for actor in source.agents:
            if actor.is_government or actor.is_corporation or actor.is_trader:
                continue
            actor.inv_set(Goods.food, 0)
            actor.inv_set(Goods.prepared_food, 0)
            actor.cash = 0
            if source.bank is not None:
                source.bank.deposits[actor] = 0
        source.food_economy_version = 2
        source.food_initialization = {'mode': 'authored', 'turn': server.turn}
        destination.commons_capacity = max(10000, getattr(destination, 'commons_capacity', 0))
        if args.migration_frozen_bank and source.bank is not None:
            source.bank.is_frozen = True
        if args.migration_credit_capacity_exhausted and source.bank is not None:
            source.bank.total_liabilities = max(1_000_000_000,
                                               source.bank.total_liabilities + 1_000_000_000)
        if args.migration_cooldown:
            from households import rebuild
            rebuild(source, server.turn)
            from career_transitions import working_adult
            candidates = [next(actor for actor in source.agents if actor.id == row['buyer_id'])
                          for row in source.households.values()
                          if row.get('members') and any(actor.id == row['buyer_id']
                              and working_adult(actor, server.turn + 1) for actor in source.agents)]
            if len(candidates) < 2:
                raise AssertionError('Migration cooldown fixture needs two working adult households')
            person = candidates[1]
            person.last_migration_turn = server.turn + 2
        if args.migration_destination_full:
            destination.commons_capacity = 0
        if args.migration_credit_outlook or args.migration_credit_outlook_negative:
            migration_credit_fixture = seed_migration_credit_outlook(
                source, server.turn, profitable=args.migration_credit_outlook,
                sector=args.migration_outlook_sector)
            if args.migration_payroll_shortfall:
                firm = next(actor for actor in source.agents
                            if actor.id == migration_credit_fixture['firm_id'])
                firm.cash = 0.0
                migration_credit_fixture['payroll_shortfall'] = True
                migration_credit_fixture['firm_opening_cash'] = firm.cash
                if args.migration_payroll_arrears:
                    firm.cash = 2.0
                    migration_credit_fixture['firm_opening_cash'] = firm.cash
                    worker_id = migration_credit_fixture['employee_ids'][0]
                    worker = next(actor for actor in source.agents if actor.id == worker_id)
                    firm.wage_arrears_balance = 5.0
                    firm.wage_arrears_by_worker = {worker_id: 5.0}
                    firm.wage_arrears_claimants = {worker_id: worker}
                    firm.wage_liabilities = [{'worker_id': worker_id, 'turn': server.turn,
                                              'amount': 5.0, 'status': 'unpaid'}]
                    worker.wage_claim_creditors = {firm.id: firm}
                    migration_credit_fixture['wage_arrears_worker_id'] = worker_id
                    if args.migration_payroll_foreign_wallet:
                        foreign_bank = next(tile.bank for tile in server.tiles
                                            if tile.bank is not None and tile.bank is not source.bank)
                        worker._bank_ref = foreign_bank
    if (args.wilderness or args.population_bankless_estate_death or args.wilderness_arrival
            or args.wilderness_arrival_off):
        adult_id, child_id = seed_wilderness_household(server.tiles)
        if args.population_bankless_estate_death:
            region = next(tile for tile in server.tiles
                          if getattr(tile, '_native_wilderness_fixture_ids', None) == (adult_id, child_id))
            adult = next(actor for actor in region.agents if actor.id == adult_id)
            child = next(actor for actor in region.agents if actor.id == child_id)
            region.commons_capacity = 0
            region.commons_food_stock = 0
            region.food_economy_version = 2
            region.food_initialization = {'mode': 'authored', 'turn': server.turn}
            for member in (adult, child):
                member.inv_set(Goods.food, 0)
                member.inv_set(Goods.prepared_food, 0)
            adult.cash = 23.0
            adult.inv_set(Goods.wood, 5)
            adult.energy_reserve_kcal = 0
            adult.calorie_deficit_kcal = 1_000_000.0
            adult.hungry_steps = 100.0
            child.energy_reserve_kcal = 160000.0
            child.calorie_deficit_kcal = 0.0
            population_death_person = adult
            population_death_fixture = dict(region=region.name, actor_id=adult_id,
                                            lifecycle_enabled=True,
                                            population_total_before=sum(
                                                sum(1 for actor in tile.agents if actor.alive)
                                                + tile.wilderness_pop for tile in server.tiles))
            population_bankless_estate_fixture = dict(
                region=region.name, actor_id=adult_id, cash=23.0, wood=5.0,
                child_id=child_id)
    if args.wilderness_arrival or args.wilderness_arrival_off:
        from households import rebuild
        from career_transitions import working_adult
        candidates = [(tile, neighbor) for tile in server.tiles if not tile.wilderness
                      and tile.gov and any(neighbor.wilderness and not neighbor.is_ocean
                                           for neighbor in tile.neighbors.values())
                      for neighbor in tile.neighbors.values()
                      if neighbor.wilderness and not neighbor.is_ocean]
        if not candidates:
            raise AssertionError('Wilderness arrival needs a resident region adjacent to wilderness')
        source = destination = household = None
        for candidate_source, candidate_destination in candidates:
            rebuild(candidate_source, server.turn)
            candidate_household = next((row for row in candidate_source.households.values()
                                        if row['members'] and row['buyer_id']
                                        and working_adult(next((actor for actor in candidate_source.agents
                                                                if actor.id == row['buyer_id']), None),
                                                          server.turn)
                                        and next(actor for actor in candidate_source.agents
                                                 if actor.id == row['buyer_id']).output != Goods.food), None)
            if candidate_household is not None:
                source, destination, household = (candidate_source, candidate_destination,
                                                  candidate_household)
                break
        if household is None:
            raise AssertionError('Wilderness arrival needs a working non-farming adult')
        # Add a newborn dependent so household registration and food sharing
        # are exercised as the household crosses into wilderness.
        from agent import Agent
        from goods import Goods
        parent = next(actor for actor in source.agents if actor.id == household['buyer_id'])
        newborn = Agent(server.turn)
        newborn.is_native_child = True
        newborn.calorie_need_kcal = 1000.0
        newborn.parent = parent
        newborn.region = source.name
        newborn.inv_set(Goods.food, 2)
        source.agents.append(newborn)
        if source.gov is not None:
            source.gov._add_citizen(newborn)
        rebuild(source, server.turn)
        household = source.households[str(parent.id)]
        journey = {'departure_turn': server.turn - 1, 'arrival_turn': server.turn + 1,
                   'destination': destination.name, 'member_ids': list(household['members']),
                   'meal_need': 0, 'reason': 'local_subsistence_failed'}
        source.subsistence_journeys = [journey]
        for actor in source.agents:
            if actor.id in journey['member_ids']:
                actor.subsistence_journey = dict(journey)
        wilderness_arrival_fixture = dict(source=source.name, destination=destination.name,
                                          member_ids=list(journey['member_ids']),
                                          newborn_id=newborn.id,
                                          migration_enabled=args.wilderness_arrival,
                                          journey=journey,
                                          population_before=sum(
                                              sum(1 for actor in tile.agents if actor.alive)
                                              + tile.wilderness_pop for tile in server.tiles))
    if production_enabled:
        seed_corporate_workshop(server.tiles, args.corporate_shift_hours)
    if args.charters:
        seed_market_charters(server.tiles, args.market_trade)
    if args.cargo:
        seed_in_transit_inventory(server.tiles)
    if args.emergency_food:
        seed_emergency_food(server.tiles)
    if args.emergency_food_levy:
        seed_emergency_food(server.tiles, levy=True)
    if args.storage_overflow:
        seed_storage_overflow(server.tiles)
    if args.empty_settlement:
        empty = next(tile for tile in server.tiles if not tile.wilderness)
        empty.agents = []
        empty.trader_agents = []
    if args.observations:
        tile = next(tile for tile in server.tiles if not tile.wilderness and tile.agents)
        people = [a for a in tile.agents if not a.is_government and not a.is_corporation]
        people[0].diseases = ['respiratory', 'malnutrition']
        people[1].diseases = ['pestilence', 'respiratory']
        people[0].health_attrition = .4
        people[0].engineering_work_turn = 1
        people[0].engineering_work_share = .3
        people[0].subsistence_arrival_turn = 1
        people[0].subsistence_travel_work = .2
        people[1].in_workhouse = True
        people[2].is_striking = True
        tile.workday_cap = 6
        tile.infant_fatalities_this_turn = 2
        tile.disease_fatalities_this_turn = 3
        tile.avg_alienation_log[:] = [.3]
        tile.avg_health_attrition_log[:] = [.2]
        for faction in tile.factions.factions.values():
            faction.grievances = {'hunger': .3, 'custom': -.1}
            faction.support = .7
    if args.institutions:
        from econsim_trade_money import Loan
        banks = set()
        for tile in server.tiles:
            if tile.charity is not None:
                tile.charity.add_food(tile, 12.5)
            if tile.bank is None or tile.bank in banks:
                continue
            banks.add(tile.bank)
            people = [a for a in tile.agents if not a.is_government and not a.is_corporation]
            if not people:
                continue
            borrower = people[0]
            loan = Loan(tile.bank, borrower, 1000.0, .01)
            borrower.loans.append(loan)
            tile.bank.loans.append(loan)
            tile.bank.capital = 500.0
            tile.bank.base_deposit_interest_rate = .03
            for person in reversed(people[:4]):
                tile.bank.Deposit(person, min(person.cash, 20.0))
    def state_at(turn):
        extra = {'turn': turn}
        if lifecycle_template is not None:
            extra['native_agent_template'] = lifecycle_template
            from agent import _agentid_counter
            extra['native_agent_id_counter'] = _agentid_counter[0]
        if args.market_trade:
            extra.update(currencies=server.currencies, pair_orders=server.pair_orders,
                         nation_history=server._nation_history)
        return canonical_state(server.tiles, server.nations, extra=extra)

    snapshot = dict(schema_version=1, gameplay_flags_version=GAMEPLAY_FLAGS_VERSION,
                    seed=args.seed, turn=0, profile=profile, flags=server.gameplay_flags.as_dict(),
                    native_execution=execution_state(server.tiles),
                    goods=[dict(name=g.name, value=g.value) for g in Goods],
                    state=state_at(0))
    snapshot['migration_credit_fixture'] = migration_credit_fixture
    snapshot['population_death_fixture'] = population_death_fixture
    snapshot['population_infant_loss_fixture'] = infant_loss_fixture
    snapshot['population_age_boundary_fixture'] = age_boundary_fixture
    snapshot['population_wage_claim_fixture'] = population_wage_claim_fixture
    snapshot['population_cargo_fixture'] = population_cargo_fixture
    snapshot['wilderness_arrival_fixture'] = wilderness_arrival_fixture
    snapshot['chain_immigration_fixture'] = chain_immigration_fixture
    args.output.parent.mkdir(parents=True, exist_ok=True)
    source = args.output.with_suffix('.input.coc')
    target = args.output.with_suffix('.native.coc')
    write_snapshot(source, snapshot)
    mode = 'meal-market-preview' if market_enabled else 'core-preview'
    native_env = os.environ.copy()
    if args.rng_audit:
        native_env['COC_RNG_AUDIT'] = '1'
    native = subprocess.run([str(args.executable), mode, str(source), str(target), str(args.turns)],
                            text=True, capture_output=True, env=native_env)
    if native.returncode:
        parser.exit(native.returncode, native.stderr)
    started = time.perf_counter()
    python_shuffle_audit = []
    python_immigration_audit = []
    python_immigrants_created = []
    python_immigrant_births = {}
    immigration_methods = []
    if chain_immigration_fixture is not None:
        for tile in server.tiles:
            government = tile.gov
            if government is None or any(row[0] is government for row in immigration_methods):
                continue
            original_spawn = government.spawn_immigrants

            def capture_immigrants(turn, agents, _spawn=original_spawn):
                immigrants = _spawn(turn, agents)
                python_immigrants_created.extend(immigrants)
                for immigrant in immigrants:
                    python_immigrant_births[immigrant.id] = dict(
                        parent_id=immigrant.parent.id, cash=immigrant.cash,
                        food=immigrant.inv_get(Goods.food, 0))
                return immigrants

            government.spawn_immigrants = capture_immigrants
            immigration_methods.append((government, original_spawn))
    if args.rng_audit:
        original_shuffle = random.shuffle
        original_choice = random.choice

        def rng_signature():
            state = random.getstate()[1]
            value = 14695981039346656037
            for word in state:
                for shift in range(0, 32, 8):
                    value ^= (word >> shift) & 0xff
                    value = (value * 1099511628211) & 0xffffffffffffffff
            return str(value)

        def audited_shuffle(items):
            caller = inspect.currentframe().f_back
            track = (caller.f_globals.get('__name__') == 'econsim_live'
                     and caller.f_code.co_name == 'Live')
            before = rng_signature() if track else None
            original_shuffle(items)
            if track:
                actor_hash = 14695981039346656037
                actor_ids = []
                for actor in items:
                    actor_ids.append(actor.id)
                    for shift in range(0, 64, 8):
                        actor_hash ^= (actor.id >> shift) & 0xff
                        actor_hash = (actor_hash * 1099511628211) & 0xffffffffffffffff
                python_shuffle_audit.append({
                    'region': getattr(items[0], 'region', None), 'count': len(items),
                    'state_before': before, 'state_after': rng_signature(),
                    'actor_hash': str(actor_hash), 'actor_ids': actor_ids})

        def audited_choice(items):
            caller = inspect.currentframe().f_back
            track = caller.f_code.co_name == 'spawn_immigrants'
            before = rng_signature() if track else None
            selected = original_choice(items)
            if track:
                python_immigration_audit.append({
                    'eligible': [actor.id for actor in items],
                    'parent_id': selected.id,
                    'state_before': before,
                    'state_after': rng_signature()})
            return selected

        random.shuffle = audited_shuffle
        random.choice = audited_choice
    try:
        for _ in range(args.turns):
            server.step()
    finally:
        for government, original_spawn in immigration_methods:
            government.spawn_immigrants = original_spawn
        if args.rng_audit:
            random.shuffle = original_shuffle
            random.choice = original_choice
    python_seconds = time.perf_counter() - started
    expected_state = state_at(args.turns)
    write_snapshot(args.output.with_suffix('.python.coc'), dict(snapshot, turn=args.turns, state=expected_state))
    actual_state = read_snapshot(target)['state']
    graph = actual_state['graph']
    objects = graph['objects']
    root = dict(objects[graph['root']['ref']]['items'])
    fields = {o['fields']['id']: o['fields'] for o in objects if o['type'] == 'agent.Agent'}
    native_immigration_events = []
    records_path = Path(str(target) + '.records.jsonl')
    if records_path.exists():
        native_immigration_events = [
            row for line in records_path.read_text().splitlines()
            if (row := json.loads(line)).get('kind') == 'chain_immigration']
    mismatches = []
    counts = {}
    checked = 0
    def project(value):
        if isinstance(value, Enum):
            return value.name
        if isinstance(value, dict):
            return {project(k): project(v) for k, v in value.items()}
        if isinstance(value, (list, tuple, deque)):
            return [project(v) for v in value]
        if hasattr(value, 'id'):
            return value.id
        return value
    def compare(key, expected, actual):
        nonlocal checked
        checked += 1
        expected, actual = project(expected), project(actual)
        def equivalent(left, right):
            if isinstance(left, bool) or isinstance(right, bool):
                return left == right
            if isinstance(left, (int, float)) and isinstance(right, (int, float)):
                return math.isclose(left, right, rel_tol=1e-12, abs_tol=1e-9)
            if isinstance(left, dict) and isinstance(right, dict):
                return left.keys() == right.keys() and all(equivalent(left[k], right[k]) for k in left)
            if isinstance(left, list) and isinstance(right, list):
                return len(left) == len(right) and all(equivalent(a, b) for a, b in zip(left, right))
            return left == right
        if not equivalent(expected, actual):
            counts[key.split(':')[-1]] = counts.get(key.split(':')[-1], 0) + 1
            if len(mismatches) < 30:
                mismatches.append(dict(field=key, python=expected, native=actual))

    def actor_id(value):
        if value is None or value == {'enum': 'NoneType', 'name': 'None'}:
            return None
        if isinstance(value, dict) and set(value) == {'ref'}:
            return objects[value['ref']]['fields']['id']
        return None

    def employee_ids(value):
        rows = objects[value['ref']]['items']
        return [actor_id(item) for item in rows]

    def extra_field(row, name):
        if name in row:
            return row[name]
        extra = row.get('_extra_attrs')
        if not isinstance(extra, dict) or 'ref' not in extra:
            return None
        entries = objects[extra['ref']]['items']
        for key, value in entries:
            if key == name:
                return value
        return None

    if args.migration_payroll_shortfall:
        firm_id = migration_credit_fixture['firm_id']
        python_firm = next(actor for tile in server.tiles for actor in tile.agents
                           if actor.id == firm_id)
        native_firm = fields[firm_id]
        python_principal = sum(max(0.0, loan.principle - loan.principle_paid)
                               for loan in python_firm.loans if not loan.isPaid())
        native_loans_ref = native_firm.get('loans')
        native_loans = objects[native_loans_ref['ref']]['items'] if isinstance(native_loans_ref, dict) else []
        native_principal = 0.0
        for loan_ref in native_loans:
            loan_fields = objects[loan_ref['ref']]['fields']
            native_principal += max(0.0, loan_fields['principle'] - loan_fields['principle_paid'])
        if args.migration_credit_capacity_exhausted or args.migration_frozen_bank:
            if python_principal > 1e-9:
                raise AssertionError('Capacity-exhausted payroll fixture unexpectedly borrowed in Python')
        elif python_principal <= 0:
            raise AssertionError('Positive-outlook payroll shortfall did not borrow in Python')
        compare(f'{firm_id}:payroll_credit_principal', python_principal, native_principal)
        if args.migration_payroll_shortfall and (
                args.migration_credit_capacity_exhausted or args.migration_frozen_bank):
            if python_firm.max_employees != 0 or python_firm.employees:
                raise AssertionError('Capacity-exhausted payroll fixture did not close its insolvent firm')
            compare(f'{firm_id}:closed_max_employees', 0, native_firm['max_employees'])
            compare(f'{firm_id}:closed_employees', [], employee_ids(native_firm['employees']))

    for tile in server.tiles:
        for actor in tile.agents:
            row = fields.get(actor.id)
            if row is None:
                compare(f'{actor.id}:actor_presence', True, False)
                continue
            for name in ('cash', 'hungry_steps', 'energy_reserve_kcal', 'calorie_deficit_kcal',
                         'last_calories_eaten', 'consumption_multiplier', 'last_career_switch', 'livelihood_started_turn',
                         '_start_cash', '_start_deposits', '_delta_cash', '_delta_deposits'):
                compare(f'{actor.id}:{name}', getattr(actor, name), row[name])
            compare(f'{actor.id}:social_class', actor.social_class, row['social_class'])
            if getattr(actor, 'is_corporation', False):
                for name in ('machinery_level', 'broken_machinery', 'surplus_value_extracted',
                             'rate_of_exploitation', 'is_corporation', 'alive', 'last_reproduction',
                             'shift_hours', 'wage', 'safety_investment', 'max_employees'):
                    compare(f'{actor.id}:{name}', getattr(actor, name, None), row.get(name))
                actual_employees = employee_ids(row['employees'])
                compare(f'{actor.id}:employees', [worker.id for worker in actor.employees], actual_employees)
            if getattr(actor, 'employer', None) is not None:
                compare(f'{actor.id}:employer', actor.employer.id, actor_id(row.get('employer')))
            if hasattr(actor, 'work_fatigue'):
                compare(f'{actor.id}:work_fatigue', actor.work_fatigue,
                        extra_field(row, 'work_fatigue'))
            for wallet in ('inventory', 'inventory_foreign', 'inventory_export'):
                compare(f'{actor.id}:{wallet}', list(getattr(actor, wallet)), objects[row[wallet]['ref']]['items'])
    def decode(value):
        if isinstance(value, list):
            return [decode(item) for item in value]
        if not isinstance(value, dict):
            return value
        if 'enum' in value:
            return value['name']
        if 'tuple' in value:
            return [decode(item) for item in value['tuple']]
        if set(value) == {'ref'}:
            obj = objects[value['ref']]
            if obj['type'] == 'agent.Agent':
                return obj['fields']['id']
            if 'items' in obj:
                if obj['type'] in ('builtins.dict', 'collections.defaultdict'):
                    return {decode(k): decode(v) for k, v in obj['items']}
                return [decode(item) for item in obj['items']]
            if obj['type'] == 'supply_rights.WaterRight':
                return {k: decode(v) for k, v in obj['fields'].items()}
            raise AssertionError('Unsupported domain projection ' + obj['type'])
        return {k: decode(v) for k, v in value.items()}
    if args.migration_payroll_arrears:
        extra = decode(native_firm.get('_extra_attrs', {}))
        claims = {int(key): float(value) for key, value in
                  (getattr(python_firm, 'wage_arrears_by_worker', {}) or {}).items()}
        native_claims = {int(key): float(value) for key, value in
                         (extra.get('wage_arrears_by_worker', {}) or {}).items()}
        compare(f'{firm_id}:wage_arrears_balance', python_firm.wage_arrears_balance,
                extra.get('wage_arrears_balance'))
        compare(f'{firm_id}:wage_arrears_claims', claims, native_claims)
        compare(f'{firm_id}:wage_liabilities', python_firm.wage_liabilities,
                extra.get('wage_liabilities', []))
        worker_id = migration_credit_fixture['wage_arrears_worker_id']
        python_worker = next(actor for tile in server.tiles for actor in tile.agents
                             if actor.id == worker_id)
        native_worker = fields[worker_id]
        worker_extra = decode(native_worker.get('_extra_attrs', {}))
        compare(f'{worker_id}:wage_claim_creditors', python_worker.wage_claim_creditors,
                worker_extra.get('wage_claim_creditors', {}))
        compare(f'{worker_id}:wallets', getattr(python_worker, 'wallets', {}) or {},
                decode(native_worker.get('wallets', {})))
    native_regions = {obj['fields']['name']: obj['fields'] for obj in objects if obj['type'] == 'micro.region.core.Region'}
    birth_benefits_outcome = None
    if birth_benefits_fixture is not None:
        first_id = birth_benefits_fixture['first_newborn_id']
        python_newborns = sorted(
            (actor for region in server.tiles for actor in region.agents
             if actor.id >= first_id and actor.alive
             and getattr(actor, 'parent', None) is not None), key=lambda actor: actor.id)
        native_newborns = sorted(
            actor_id_value for actor_id_value, row in fields.items()
            if actor_id_value >= first_id and decode(row.get('alive'))
            and actor_id(row.get('parent')) is not None)
        compare('birth_benefits:newborn_ids',
                [actor.id for actor in python_newborns], native_newborns)
        newborn_by_id = {actor.id: actor for actor in python_newborns}
        for newborn_id in sorted(set(newborn_by_id) & set(native_newborns)):
            newborn = newborn_by_id[newborn_id]
            row = fields[newborn_id]
            compare(f'birth_benefits:{newborn_id}:parent', newborn.parent.id,
                    actor_id(row.get('parent')))
            for name in ('birth_round', 'origin_nation', 'home_currency', 'output',
                         'primary_livelihood', 'ambition', 'loyalty', 'charisma',
                         'risk_tolerance', 'productivity', 'fertility', 'religiousness',
                         'bigotry', 'assigned_plot_id'):
                compare(f'birth_benefits:{newborn_id}:{name}',
                        getattr(newborn, name, None), decode(extra_field(row, name)))
        python_governments = [tile.gov for tile in server.tiles if tile.gov is not None]
        python_governments.extend(nation.government for nation in server.nations)
        policy_government = next(
            government for government in python_governments
            if government.name == birth_benefits_fixture['fertility_government'])
        native_policy = next(
            obj['fields'] for obj in objects
            if obj.get('fields', {}).get('name') == policy_government.name
            and 'citizen_ids' in obj.get('fields', {}))
        python_citizens = policy_government.citizen_ids
        native_citizens = set(decode(native_policy['citizen_ids']))
        parent_id = birth_benefits_fixture['parent_id']
        local_government = next(tile.gov for tile in server.tiles
                                if tile.name == birth_benefits_fixture['region'])
        native_local_policy = next(
            obj['fields'] for obj in objects
            if obj.get('fields', {}).get('name') == local_government.name
            and 'citizen_ids' in obj.get('fields', {}))
        compare('birth_benefits:parent_policy_government_membership',
                parent_id in python_citizens,
                parent_id in set(decode(native_policy['citizen_ids'])))
        compare('birth_benefits:parent_not_local_government_member',
                parent_id not in local_government.citizen_ids,
                parent_id not in set(decode(native_local_policy['citizen_ids'])))
        for newborn_id in [actor.id for actor in python_newborns]:
            compare(f'birth_benefits:{newborn_id}:citizenship',
                    newborn_id in python_citizens, newborn_id in native_citizens)
        python_transfer_events = [event for tile in server.tiles
                                  for event in getattr(tile, 'economic_events', [])]
        native_transfer_events = [event for native_region in native_regions.values()
                                  for event in decode(native_region.get('economic_events', []))]
        beneficiary_id = birth_benefits_fixture['beneficiary_id']
        relevant = {'baby_bonus', 'parental_leave'}
        select_transfers = lambda events: [
            {'kind': event.get('kind'), 'payer_id': event.get('payer_id'),
             'recipient_id': event.get('recipient_id'), 'amount': event.get('amount')}
            for event in events if event.get('kind') in relevant
            and event.get('recipient_id') == beneficiary_id]
        python_transfers = select_transfers(python_transfer_events)
        native_transfers = select_transfers(native_transfer_events)
        compare('birth_benefits:cash_transfers', python_transfers, native_transfers)
        expected_bonus = birth_benefits_fixture['bonus'] if birth_benefits_fixture['benefits_enabled'] else 0
        expected_leave = (min(args.turns, 10) * birth_benefits_fixture['leave_per_turn']
                          if birth_benefits_fixture['benefits_enabled'] else 0)
        actual_bonus = sum(event['amount'] for event in python_transfers
                           if event['kind'] == 'baby_bonus')
        actual_leave = sum(event['amount'] for event in python_transfers
                           if event['kind'] == 'parental_leave')
        # Economic event journals are bounded in long runs, so assert fixture
        # totals only while the seeded events are still inside the retained
        # history window. Cross-runtime event parity is checked at every length.
        if args.turns <= 2:
            compare('birth_benefits:bonus_amount', expected_bonus, actual_bonus)
            compare('birth_benefits:leave_amount', expected_leave, actual_leave)
        birth_benefits_outcome = dict(
            newborn_ids=[actor.id for actor in python_newborns],
            native_newborn_ids=native_newborns,
            policy_government=policy_government.name,
            parent_transfers=python_transfers,
            expected_bonus=expected_bonus,
            actual_bonus=actual_bonus,
            expected_leave=expected_leave,
            actual_leave=actual_leave,
            transfer_history_complete=(args.turns <= 2),
            citizen_membership_matches=all(
                (actor.id in python_citizens) == (actor.id in native_citizens)
                for actor in python_newborns))
    frontier_claim_outcome = None
    if frontier_claim_fixture is not None:
        tile = next(tile for tile in server.tiles if tile.name == frontier_claim_fixture['tile'])
        native_tile = native_regions[tile.name]
        settler_id = frontier_claim_fixture['settler_id']
        native_settler = fields[settler_id]
        enabled = (args.frontier_claim or args.frontier_claim_repelled
                   or args.frontier_claim_displacement or args.frontier_claim_wallets
                   or args.frontier_claim_foundation or args.frontier_claim_multiple)
        enabled = enabled or args.frontier_claim_capacity_race
        expected_claim = bool(frontier_claim_fixture['expected_claim']) if enabled else False

        def graph_name(value):
            if not isinstance(value, dict) or 'ref' not in value:
                return None
            return objects[value['ref']].get('fields', {}).get('name')

        native_owner = graph_name(native_tile.get('owner_nation'))
        native_province = graph_name(native_tile.get('province'))
        native_nation = next(obj for obj in objects
                             if obj.get('type') == 'nation.Nation'
                             and obj.get('fields', {}).get('name') == frontier_claim_fixture['nation'])
        native_claim_log = decode(native_nation['fields'].get('claim_log', []))
        python_claim_log = getattr(next(n for n in server.nations
                                        if n.name == frontier_claim_fixture['nation']), 'claim_log', [])
        compare('frontier_claim:ordered_claim_log', python_claim_log, native_claim_log)
        compare('frontier_claim:wilderness', tile.wilderness, decode(native_tile.get('wilderness')))
        compare('frontier_claim:owner', getattr(tile.owner_nation, 'name', None), native_owner)
        compare('frontier_claim:province', getattr(tile.province, 'name', None), native_province)
        for claim in frontier_claim_fixture.get('multiple_claims', []):
            claimed_tile = next(region for region in server.tiles if region.name == claim['tile'])
            native_claimed_tile = native_regions[claim['tile']]
            python_claim_owner = getattr(getattr(claimed_tile, 'owner_nation', None), 'name', None)
            native_claim_owner = graph_name(native_claimed_tile.get('owner_nation'))
            python_claim_province = getattr(getattr(claimed_tile, 'province', None), 'name', None)
            native_claim_province = graph_name(native_claimed_tile.get('province'))
            compare(f"frontier_claim:{claim['tile']}:owner", python_claim_owner, native_claim_owner)
            compare(f"frontier_claim:{claim['tile']}:province", python_claim_province, native_claim_province)
            compare(f"frontier_claim:{claim['tile']}:homesteader",
                    next(actor for actor in claimed_tile.agents if actor.id == claim['settler_id']).is_homesteader,
                    decode(fields[claim['settler_id']].get('is_homesteader')))
            if claim.get('expected_fresh') and enabled:
                compare(f"frontier_claim:{claim['tile']}:fresh_province",
                        claimed_tile.province.name != claim['initial_province'],
                        native_claim_province != claim['initial_province'])
        compare('frontier_claim:settler_homesteader', tile.agents[
            next(i for i, actor in enumerate(tile.agents) if actor.id == settler_id)].is_homesteader,
            decode(native_settler.get('is_homesteader')))
        compare('frontier_claim:expected_gate_effect', expected_claim, not tile.wilderness)
        compare('frontier_claim:native_expected_gate_effect', expected_claim,
                not bool(decode(native_tile.get('wilderness'))))
        compare('frontier_claim:wilderness_population', tile.wilderness_pop,
                decode(native_tile.get('wilderness_pop')))
        if foundation_claim_fixture or capacity_race_fixture:
            python_nation = next(n for n in server.nations
                                 if n.name == frontier_claim_fixture['nation'])
            python_provinces = [province.name for province in python_nation.provinces]
            province_refs = native_nation['fields'].get('provinces', {}).get('ref')
            native_provinces = [objects[ref['ref']]['fields']['name'] for ref in objects[province_refs]['items']]
            compare('frontier_foundation:province_names', python_provinces, native_provinces)

            if expected_claim:
                python_bundle = getattr(tile.province, 'institutions', None)
                python_gov_agent = getattr(getattr(python_bundle, 'gov', None), 'agent', None)
                python_charity_agent = getattr(getattr(python_bundle, 'charity', None), 'agent', None)
                native_bundle_ref = native_tile.get('_institutions', {}).get('ref')
                native_bundle = objects[native_bundle_ref]['fields'] if native_bundle_ref is not None else {}

                def agent_id(reference):
                    if not isinstance(reference, dict) or 'ref' not in reference:
                        return None
                    return objects[reference['ref']]['fields'].get('id')

                native_gov_ref = native_bundle.get('gov', {}).get('ref')
                native_charity_ref = native_bundle.get('charity', {}).get('ref')
                native_government_agent = (agent_id(objects[native_gov_ref]['fields'].get('agent'))
                                           if native_gov_ref is not None else None)
                native_charity_agent = (agent_id(objects[native_charity_ref]['fields'].get('agent'))
                                        if native_charity_ref is not None else None)
                compare('frontier_foundation:government_agent',
                        getattr(python_gov_agent, 'id', None), native_government_agent)
                compare('frontier_foundation:charity_agent',
                        getattr(python_charity_agent, 'id', None), native_charity_agent)
                python_capital = getattr(getattr(python_bundle, 'bank', None), 'capital', None)
                native_bank_ref = native_bundle.get('bank', {}).get('ref')
                native_capital = (decode(objects[native_bank_ref]['fields'].get('capital'))
                                  if native_bank_ref is not None else None)
                compare('frontier_foundation:bank_capital', python_capital, native_capital)
        if wallet_claim_fixture:
            python_settler = next(actor for actor in tile.agents if actor.id == settler_id)
            compare('frontier_claim:wallet_conversion', python_settler.wallets,
                    decode(native_settler.get('wallets', {})))
            compare('frontier_claim:wallet_cash', python_settler.cash,
                    decode(native_settler.get('cash')))
        if repelled_claim_fixture:
            for actor_id in frontier_claim_fixture['homesteader_ids']:
                person = next(actor for actor in tile.agents if actor.id == actor_id)
                native_person = fields[actor_id]
                python_memories = {key: list(person.memory.get(key, ()))
                                   for key in ('mem_casualties', 'mem_promises')}
                native_memory = decode(native_person.get('memory', {}))
                native_memories = {key: list(native_memory.get(key, ()))
                                   for key in ('mem_casualties', 'mem_promises')}
                compare(f'frontier_claim:{actor_id}:defense_memories',
                        python_memories, native_memories)
        if args.frontier_claim_displacement:
            start_id = frontier_claim_fixture['displaced_start_id']
            count = frontier_claim_fixture['displaced_count'] if enabled else 0
            expected_ids = list(range(start_id, start_id + count))
            python_ids = sorted(actor.id for actor in tile.agents
                                if start_id <= actor.id < start_id + frontier_claim_fixture['displaced_count'])
            native_roster = decode(native_tile.get('agents', []))
            native_ids = sorted(actor_id for actor_id in native_roster
                                if start_id <= actor_id < start_id + frontier_claim_fixture['displaced_count'])
            compare('frontier_claim:displaced_actor_ids', expected_ids, python_ids)
            compare('frontier_claim:native_displaced_actor_ids', python_ids, native_ids)
            for actor_id in expected_ids:
                person = next(actor for actor in tile.agents if actor.id == actor_id)
                native_person = fields[actor_id]
                compare(f'frontier_claim:{actor_id}:displaced_class',
                        person.social_class, decode(native_person.get('social_class')))
                compare(f'frontier_claim:{actor_id}:displaced_region',
                        person.region, decode(native_person.get('region')))
            wilderness_populations = []
            for adjacent in frontier_claim_fixture['wilderness_neighbors']:
                neighbor = next(region for region in server.tiles if region.name == adjacent['name'])
                native_neighbor = native_regions[neighbor.name]
                compare(f'frontier_claim:{neighbor.name}:refugee_population',
                        neighbor.wilderness_pop, decode(native_neighbor.get('wilderness_pop')))
                wilderness_populations.append(dict(region=neighbor.name,
                                                   python=neighbor.wilderness_pop,
                                                   native=decode(native_neighbor.get('wilderness_pop'))))
            frontier_claim_fixture['displaced_ids'] = python_ids
            frontier_claim_fixture['refugee_populations'] = wilderness_populations
        python_population_after = sum(
            sum(1 for actor in region.agents if actor.alive) + region.wilderness_pop
            for region in server.tiles)
        native_population_after = 0
        for region in server.tiles:
            native_region = native_regions[region.name]
            native_population_after += decode(native_region.get('wilderness_pop', 0))
            native_population_after += sum(
                1 for resident_id in decode(native_region.get('agents', []))
                if resident_id in fields and decode(fields[resident_id].get('alive')))
        compare('frontier_population:python_native_conservation',
                python_population_after, native_population_after)
        if not repelled_claim_fixture and args.turns <= 2:
            compare('frontier_population:python_conservation',
                    frontier_claim_fixture['population_total_before'], python_population_after)
            compare('frontier_population:native_conservation',
                    frontier_claim_fixture['population_total_before'], native_population_after)
        frontier_claim_outcome = dict(
            enabled=enabled, tile=tile.name, settler_id=settler_id,
            python_wilderness=tile.wilderness,
            native_wilderness=decode(native_tile.get('wilderness')),
            python_owner=getattr(tile.owner_nation, 'name', None),
            native_owner=native_owner,
            python_province=getattr(tile.province, 'name', None),
            native_province=native_province,
            python_settler_homesteader=next(actor for actor in tile.agents if actor.id == settler_id).is_homesteader,
            native_settler_homesteader=decode(native_settler.get('is_homesteader')),
            python_claim_events=len(getattr(next(n for n in server.nations if n.name == frontier_claim_fixture['nation']), 'claim_log', [])),
            native_claim_events=len(native_claim_log))
        frontier_claim_outcome['population_total_before'] = frontier_claim_fixture['population_total_before']
        frontier_claim_outcome['python_population_after'] = python_population_after
        frontier_claim_outcome['native_population_after'] = native_population_after
    chain_immigration_outcome = None
    if chain_immigration_fixture is not None:
        first_id = chain_immigration_fixture['first_immigrant_id']
        python_immigrants = sorted(
            (actor for actor in python_immigrants_created
             if actor.id >= first_id and getattr(actor, 'parent', None) is not None
             and getattr(actor, 'founding_age_offset', 0) > 0), key=lambda actor: actor.id)
        native_immigrants = sorted(
            int(row['actor_id']) for row in native_immigration_events
            if int(row['actor_id']) >= first_id)
        native_immigration_by_id = {
            int(row['actor_id']): row for row in native_immigration_events
            if int(row['actor_id']) >= first_id}
        compare('chain_immigration:actor_ids',
                [actor.id for actor in python_immigrants], native_immigrants)
        if args.chain_immigration or combined_population_migration_immigration:
            expected_immigrants = (args.turns // chain_immigration_fixture['interval']) * \
                chain_immigration_fixture['per_interval']
            compare('chain_immigration:configured_arrival_count',
                    expected_immigrants, len(python_immigrants))
        else:
            compare('chain_immigration:gate_off_arrival_count', 0, len(python_immigrants))
        native_immigrant_set = set(native_immigrants)
        python_immigrant_by_id = {actor.id: actor for actor in python_immigrants}
        for immigrant_id in sorted(set(python_immigrant_by_id) & native_immigrant_set):
            immigrant = python_immigrant_by_id[immigrant_id]
            event = native_immigration_by_id[immigrant_id]
            compare(f'chain_immigration:{immigrant_id}:parent', immigrant.parent.id,
                    int(event['parent_id']))
            birth = python_immigrant_births[immigrant_id]
            compare(f'chain_immigration:{immigrant_id}:cash_at_creation',
                    birth['cash'], event['cash'])
            compare(f'chain_immigration:{immigrant_id}:food_at_creation',
                    birth['food'], event['food'])
            row = fields.get(immigrant_id)
            if row is not None:
                for name in ('origin_nation', 'home_currency', 'output', 'primary_livelihood',
                             'ambition', 'loyalty', 'charisma', 'risk_tolerance',
                             'productivity', 'fertility', 'religiousness', 'bigotry',
                             'assigned_plot_id'):
                    python_value = getattr(immigrant, name, None)
                    native_value = decode(extra_field(row, name))
                    compare(f'chain_immigration:{immigrant_id}:{name}', python_value, native_value)
        if args.chain_immigration_single_sponsor and args.chain_immigration:
            parents = [python_immigrant_by_id[immigrant_id].parent.id
                       for immigrant_id in sorted(python_immigrant_by_id)]
            compare('chain_immigration:single_sponsor_with_replacement',
                    [chain_immigration_fixture['sponsor_id']] * len(parents), parents)
        region = next(tile for tile in server.tiles
                      if tile.name == chain_immigration_fixture['region'])
        for tile in server.tiles:
            python_journeys = getattr(tile, 'subsistence_journeys', [])
            native_journeys = decode(native_regions[tile.name].get('subsistence_journeys', []))
            initial_journeys = chain_immigration_fixture['journeys_before'][tile.name]
            if not combined_population_migration_immigration:
                compare(f'chain_immigration:{tile.name}:journey_conservation',
                        initial_journeys, python_journeys)
            compare(f'chain_immigration:{tile.name}:native_journey_conservation',
                    python_journeys, native_journeys)
        native_region = native_regions[region.name]
        bundle_ref = native_region.get('_institutions', {}).get('ref')
        native_bundle = objects[bundle_ref]['fields'] if bundle_ref is not None else {}
        government_ref = native_bundle.get('gov', {}).get('ref')
        native_government = objects[government_ref]['fields'] if government_ref is not None else {}
        python_citizens = region.gov.citizen_ids
        native_citizens = set(decode(native_government.get('citizen_ids', [])))
        for immigrant_id in [actor.id for actor in python_immigrants]:
            compare(f'chain_immigration:{immigrant_id}:citizenship',
                    immigrant_id in python_citizens, immigrant_id in native_citizens)
        python_population_after = sum(
            sum(1 for actor in tile.agents if actor.alive) + tile.wilderness_pop
            for tile in server.tiles)
        native_population_after = 0
        for tile in server.tiles:
            native_tile = native_regions[tile.name]
            native_population_after += decode(native_tile.get('wilderness_pop', 0))
            native_population_after += sum(
                1 for resident_id in decode(native_tile.get('agents', []))
                if resident_id in fields and decode(fields[resident_id].get('alive')))
        if combined_population_migration_immigration:
            compare('chain_immigration:combined_population_parity',
                    python_population_after, native_population_after)
        elif args.chain_immigration:
            expected_population = (chain_immigration_fixture['population_total_before']
                                   + len(python_immigrants))
            compare('chain_immigration:python_population_conservation',
                    expected_population, python_population_after)
            compare('chain_immigration:native_population_conservation',
                    expected_population, native_population_after)
        else:
            # The gate-off control keeps household_lifecycle enabled, so births
            # remain legal even though immigration is disabled.
            compare('chain_immigration:population_control_parity',
                    python_population_after, native_population_after)
        chain_immigration_outcome = dict(
            immigrant_count=len(python_immigrants),
            immigrant_ids=[actor.id for actor in python_immigrants],
            native_immigrant_ids=native_immigrants,
            population_total_before=chain_immigration_fixture['population_total_before'],
            python_population_after=python_population_after,
            native_population_after=native_population_after,
            combined_population_parity=(python_population_after == native_population_after),
            citizen_ids_match=all((actor.id in python_citizens) ==
                                  (actor.id in native_citizens)
                                  for actor in python_immigrants),
            configured_interval=chain_immigration_fixture['interval'],
            configured_per_interval=chain_immigration_fixture['per_interval'],
            immigrant_parent_ids=[python_immigrant_by_id[i].parent.id
                                  for i in sorted(python_immigrant_by_id)])
    migration_cross_bank_outcome = None
    if migration_cross_bank_fixture is not None:
        actor_id = migration_cross_bank_fixture['actor_id']
        source = next(tile for tile in server.tiles if tile.name == migration_cross_bank_fixture['source'])
        destination = next(tile for tile in server.tiles if tile.name == migration_cross_bank_fixture['destination'])
        # The cross-bank fixture only constrains the seeded arrival. Over a
        # long continuation that household can migrate again, so resolve its
        # final location from the whole live roster rather than assuming it
        # remains in the original source/destination pair.
        person = next((actor for region in server.tiles for actor in region.agents
                       if actor.id == actor_id), None)
        native_actor = fields.get(actor_id)

        if (person is None) != (native_actor is None):
            compare('migration_cross_bank:live_roster_presence', person is not None,
                    native_actor is not None)
        if person is None or native_actor is None:
            # The seeded household can die during a long continuation. Its
            # estate is checked by the population lifecycle projection; this
            # fixture's final-state responsibility is to ensure both runtimes
            # agree that the actor is no longer live.
            migration_cross_bank_outcome = dict(
                actor_id=actor_id, python_region=None, native_region=None,
                python_cash=None, native_cash=None, cash_matches=True,
                bank_reference_matches=True, actor_survived=False)
        else:
            def native_bank_deposits(region_name):
                institutions_ref = native_regions[region_name]['_institutions']['ref']
                bank_ref = objects[institutions_ref]['fields']['bank']['ref']
                return decode(objects[bank_ref]['fields']['deposits'])

            python_source_balance = source.bank.deposits.get(person)
            native_source_balance = native_bank_deposits(source.name).get(actor_id)
            python_destination_balance = destination.bank.deposits.get(person)
            native_destination_balance = native_bank_deposits(destination.name).get(actor_id)
            python_region = person.region
            current_region = next((region for region in server.tiles
                                   if region.name == person.region), None)
            compare('migration_cross_bank:arrival_region', person.region, native_actor['region'])
            compare('migration_cross_bank:origin_zero_account', python_source_balance, native_source_balance)
            compare('migration_cross_bank:destination_account', python_destination_balance, native_destination_balance)
            compare('migration_cross_bank:cash', person.cash, native_actor['cash'])
            expected_bank_ref = (objects[native_regions[current_region.name]['_institutions']['ref']]
                                 ['fields']['bank'] if current_region is not None else None)
            if current_region is not None:
                compare('migration_cross_bank:bank_reference', expected_bank_ref, native_actor.get('_bank_ref'))
            migration_cross_bank_outcome = dict(
                actor_id=actor_id, python_region=python_region, native_region=native_actor['region'],
                python_cash=person.cash, native_cash=native_actor['cash'],
                python_origin_balance=python_source_balance, native_origin_balance=native_source_balance,
                python_destination_balance=python_destination_balance,
                native_destination_balance=native_destination_balance,
                cash_matches=person.cash == native_actor['cash'],
                bank_reference_matches=(current_region is not None
                                        and expected_bank_ref == native_actor.get('_bank_ref')),
                actor_survived=True)
    population_estate_outcome = None
    if population_estate_fixture is not None:
        from goods import Goods
        region = next(tile for tile in server.tiles if tile.name == population_estate_fixture['region'])
        institution_fields = objects[native_regions[region.name]['_institutions']['ref']]['fields']
        bank_fields = objects[institution_fields['bank']['ref']]['fields']
        native_deposits = decode(bank_fields['deposits'])
        native_gov = objects[institution_fields['gov']['ref']]['fields']
        native_charity = objects[institution_fields['charity']['ref']]['fields']
        native_gov_id = actor_id(native_gov['agent'])
        native_charity_id = actor_id(native_charity['agent'])
        deceased_id = population_estate_fixture['actor_id']
        python_gov_deposit = region.bank.deposits.get(region.gov.agent)
        native_gov_deposit = native_deposits.get(native_gov_id)
        python_charity_deposit = region.bank.deposits.get(region.charity.agent)
        native_charity_deposit = native_deposits.get(native_charity_id)
        python_deceased_deposit = region.bank.deposits.get(population_death_person)
        native_deceased_deposit = native_deposits.get(deceased_id)
        remote_deposit_balances = None
        if 'remote_bank_region' in population_estate_fixture:
            remote_region = next(tile for tile in server.tiles
                                 if tile.name == population_estate_fixture['remote_bank_region'])
            python_remote_deposit = remote_region.bank.deposits.get(population_death_person, 0.0)
            remote_institutions = objects[native_regions[remote_region.name]['_institutions']['ref']]['fields']
            remote_bank = objects[remote_institutions['bank']['ref']]['fields']
            native_remote_deposits = decode(remote_bank['deposits'])
            native_remote_deposit = native_remote_deposits.get(deceased_id, 0.0)
            compare('population_estate:remote_deceased_deposit', python_remote_deposit,
                    native_remote_deposit)
            compare('population_estate:remote_bank_total_deposits',
                    remote_region.bank.total_deposits, remote_bank['total_deposits'])
            compare('population_estate:remote_bank_total_liabilities',
                    remote_region.bank.total_liabilities,
                    remote_bank['total_liabilities'])
            remote_deposit_balances = dict(python=python_remote_deposit,
                                           native=native_remote_deposit)
        python_income = region.gov.income_log[-1]['inheritance']
        native_income = decode(native_gov['income_log'])[-1]['inheritance']
        compare('population_estate:bank_total_deposits', region.bank.total_deposits,
                bank_fields['total_deposits'])
        compare('population_estate:bank_total_liabilities', region.bank.total_liabilities,
                bank_fields['total_liabilities'])
        compare('population_estate:deceased_deposit_closed', python_deceased_deposit,
                native_deceased_deposit)
        compare('population_estate:government_deposit', python_gov_deposit, native_gov_deposit)
        compare('population_estate:charity_deposit', python_charity_deposit, native_charity_deposit)
        compare('population_estate:government_income', python_income, native_income)
        heir_ids = population_estate_fixture.get(
            'heir_ids', [population_estate_fixture['heir_id']]
            if population_estate_fixture.get('heir_id') is not None else [])
        python_heir_cash = native_heir_cash = None
        python_heir_principal = native_heir_principal = None
        if heir_ids:
            python_heir_cash = 0.0
            native_heir_cash = 0.0
            python_heir_principal = 0.0
            native_heir_principal = 0.0
            for heir_id in heir_ids:
                heir = next(actor for actor in region.agents if actor.id == heir_id)
                heir_python_cash = heir.cash
                heir_native_cash = fields[heir_id]['cash']
                compare(f'population_estate:heir:{heir_id}:cash',
                        heir_python_cash, heir_native_cash)
                python_heir_cash += heir_python_cash
                native_heir_cash += heir_native_cash
                python_principal = sum(
                    max(0.0, float(loan.principle) - float(loan.principle_paid))
                    for loan in heir.loans)
                heir_loan_refs = objects[fields[heir_id]['loans']['ref']]['items']
                native_principal = sum(
                    max(0.0, float(objects[loan_ref['ref']]['fields']['principle'])
                        - float(objects[loan_ref['ref']]['fields']['principle_paid']))
                    for loan_ref in heir_loan_refs)
                compare(f'population_estate:heir:{heir_id}:loan_principal',
                        python_principal, native_principal)
                python_heir_principal += python_principal
                native_heir_principal += native_principal
            compare('population_estate:heirs_cash_total', python_heir_cash, native_heir_cash)
            compare('population_estate:heirs_loan_principal_total', python_heir_principal,
                    native_heir_principal)
            if population_estate_fixture.get('inventory_goods') and not population_death_person.alive:
                deceased = population_death_person
                native_deceased = fields.get(deceased_id)
                deceased_inventory = (objects[native_deceased['inventory']['ref']]['items']
                                      if native_deceased is not None else [0] * len(Goods))
                for good_name in population_estate_fixture['inventory_goods']:
                    good_id = getattr(Goods, good_name).value
                    compare(f'population_estate:deceased_{good_name}',
                            deceased.inventory[good_id], deceased_inventory[good_id])
                    if population_death_fixture['lifecycle_enabled']:
                        compare(f'population_estate:deceased_{good_name}_cleared', 0,
                                deceased.inventory[good_id])
                    for heir_id in heir_ids:
                        heir = next(actor for tile in server.tiles for actor in tile.agents
                                    if actor.id == heir_id)
                        native_heir = fields[heir_id]
                        compare(f'population_estate:heir:{heir_id}:{good_name}',
                                heir.inventory[good_id],
                                objects[native_heir['inventory']['ref']]['items'][good_id])
                    heir_total = sum(
                        next(actor for tile in server.tiles for actor in tile.agents
                             if actor.id == heir_id).inventory[good_id]
                        for heir_id in heir_ids)
                    native_heir_total = sum(
                        objects[fields[heir_id]['inventory']['ref']]['items'][good_id]
                        for heir_id in heir_ids)
                    compare(f'population_estate:{good_name}_heirs_total',
                            heir_total, native_heir_total)
        population_estate_outcome = dict(
            actor_id=deceased_id,
            python_deceased_deposit=python_deceased_deposit,
            native_deceased_deposit=native_deceased_deposit,
            python_government_deposit=python_gov_deposit,
            native_government_deposit=native_gov_deposit,
            python_charity_deposit=python_charity_deposit,
            native_charity_deposit=native_charity_deposit,
            python_bank_total=region.bank.total_deposits,
            native_bank_total=bank_fields['total_deposits'],
            python_bank_liabilities=region.bank.total_liabilities,
            native_bank_liabilities=bank_fields['total_liabilities'],
            python_government_income=python_income,
            native_government_income=native_income,
            remote_deceased_deposit=remote_deposit_balances,
            heir_id=population_estate_fixture.get('heir_id'), heir_ids=heir_ids,
            python_heir_cash=python_heir_cash,
            native_heir_cash=native_heir_cash,
            python_heir_loan_principal=(python_heir_principal if heir_id is not None else None),
            native_heir_loan_principal=(native_heir_principal if heir_id is not None else None))
    population_wage_claim_outcome = None
    if population_wage_claim_fixture is not None:
        region = next(tile for tile in server.tiles if tile.name == population_wage_claim_fixture['region'])
        firm_id = population_wage_claim_fixture['firm_id']
        firm = next(actor for actor in region.agents if actor.id == firm_id)
        native_firm = fields[firm_id]
        native_extra = decode(native_firm.get('_extra_attrs', {}))
        def native_firm_value(name, fallback=None):
            return native_extra.get(name, native_firm.get(name, fallback))
        python_claims = {int(key): float(value)
                         for key, value in (getattr(firm, 'wage_arrears_by_worker', {}) or {}).items()}
        native_claims = {int(key): float(value)
                         for key, value in (native_firm_value('wage_arrears_by_worker', {}) or {}).items()}
        python_liabilities = list(getattr(firm, 'wage_liabilities', ()) or ())
        native_liabilities = native_firm_value('wage_liabilities', [])
        compare('population_wage_claim:firm_balance', firm.wage_arrears_balance,
                native_firm_value('wage_arrears_balance'))
        compare('population_wage_claim:claims_by_worker', python_claims, native_claims)
        compare('population_wage_claim:liability_details', python_liabilities, native_liabilities)
        python_owner = getattr(firm, 'owner', None)
        python_owner_id = python_owner.id if python_owner is not None else None
        native_owner_id = decode(native_firm.get('owner'))
        compare('population_company_succession:owner', python_owner_id, native_owner_id)
        compare('population_company_succession:corporation', firm.is_corporation,
                native_firm['is_corporation'])
        population_wage_claim_outcome = dict(
            firm_id=firm_id, worker_id=population_wage_claim_fixture['worker_id'],
            python_balance=firm.wage_arrears_balance,
            native_balance=native_firm_value('wage_arrears_balance'),
            python_claims=python_claims, native_claims=native_claims,
            python_liabilities=python_liabilities, native_liabilities=native_liabilities,
            python_company_owner=python_owner_id, native_company_owner=native_owner_id,
            python_is_corporation=firm.is_corporation,
            native_is_corporation=native_firm['is_corporation'])
    population_cargo_outcome = None
    if population_cargo_fixture is not None:
        from goods import Goods
        actor = population_death_person
        native_actor = fields.get(actor.id)
        good = population_cargo_fixture['good']
        python_export = actor.inventory_export[good]
        route = next(route for tile in server.tiles for route in tile.routes.values()
                     if route.name == population_cargo_fixture['route'])
        native_route = next(obj['fields'] for obj in objects
                            if obj['type'] == 'transporter.Route'
                            and obj['fields']['name'] == route.name)
        python_pending = [entry[0].id for entry in route.pending]
        python_in_transit = [entry[0].id for entry in route.in_transit]
        native_pending = [entry[0] for entry in decode(native_route['pending'])]
        native_in_transit = [entry[0] for entry in decode(native_route['in_transit'])]
        compare('population_cargo:pending_actor_ids', python_pending, native_pending)
        compare('population_cargo:in_transit_actor_ids', python_in_transit, native_in_transit)
        parked_region = next(tile for tile in server.tiles
                             if tile.name == population_cargo_fixture['parked_region'])
        native_parked_region = native_regions[parked_region.name]
        native_institutions = objects[native_parked_region['_institutions']['ref']]['fields']
        native_government = objects[native_institutions['gov']['ref']]['fields']
        native_food_sites = decode(native_government.get('food_by_site_milli', {})) or {}
        python_public_food = parked_region.gov.food_at(parked_region)
        native_public_food = native_food_sites.get(parked_region.name, 0) / 1000.0
        compare('population_cargo:parked_public_food', python_public_food, native_public_food)
        native_gov_agent = fields[actor_id(native_government['agent'])]
        source_region = next(tile for tile in server.tiles
                             if tile.name == population_cargo_fixture['region'])
        native_source_institutions = objects[native_regions[source_region.name]['_institutions']['ref']]['fields']
        native_source_government = objects[native_source_institutions['gov']['ref']]['fields']
        native_source_agent = fields[actor_id(native_source_government['agent'])]
        python_gov_goods = {}
        native_gov_goods = {}
        for good_name in ('wood', 'furniture'):
            good_id = getattr(Goods, good_name).value
            python_amount = parked_region.gov.agent.inventory[good_id]
            native_amount = objects[native_gov_agent['inventory']['ref']]['items'][good_id]
            python_gov_goods[good_name] = python_amount
            native_gov_goods[good_name] = native_amount
            compare(f'population_cargo:parked_{good_name}', python_amount, native_amount)
            python_estate_amount = source_region.gov.agent.inventory[good_id]
            native_estate_amount = objects[native_source_agent['inventory']['ref']]['items'][good_id]
            compare(f'population_cargo:estate_{good_name}',
                    python_estate_amount, native_estate_amount)
        population_cargo_outcome = dict(
            actor_id=actor.id, python_alive=actor.alive,
            native_alive=native_actor['alive'] if native_actor is not None else False,
            python_export_after_reclaim=python_export,
            native_actor_retained=native_actor is not None,
            python_pending=python_pending, native_pending=native_pending,
            python_in_transit=python_in_transit, native_in_transit=native_in_transit,
            parked_region=parked_region.name, python_public_food=python_public_food,
            native_public_food=native_public_food,
            python_government_goods=python_gov_goods,
            native_government_goods=native_gov_goods,
            python_estate_goods={good: source_region.gov.agent.inventory[getattr(Goods, good).value]
                                 for good in ('wood', 'furniture')},
            native_estate_goods={good: objects[native_source_agent['inventory']['ref']]['items'][
                getattr(Goods, good).value] for good in ('wood', 'furniture')})
    for tile in server.tiles:
        native_tile = native_regions[tile.name]
        compare(f'{tile.name}:agent_roster', [actor.id for actor in tile.agents],
                decode(native_tile['agents']))

    def market_totals(events):
        totals = {}
        observed = {'spot_sale', 'freight', 'shipment_departure', 'shipment_arrival',
                    'market_sale_cash_receipt', 'wallet_transfer_in', 'wallet_transfer_out',
                    'fx_conversion', 'fx_order_cash_transfer'}
        for event in events:
            if event['kind'] not in observed or event['turn'] <= 0:
                continue
            key = event['kind'], event.get('good') or ''
            row = totals.setdefault(key, [0, 0.0, 0.0])
            row[0] += 1
            row[1] += event['quantity']
            row[2] += event['amount']
        return [[*key, row[0], round(row[1], 9), round(row[2], 9)]
                for key, row in sorted(totals.items())]

    for tile in server.tiles:
        native_tile = native_regions[tile.name]
        histories = ('gdp_log', 'total_population', 'population_log', 'production_log', 'price_log', 'cash_log',
                     'inventory_log', 'per_capita_inventory', 'gini_log', 'gdp_by_profession_log', 'hungry_log',
                     'cost_of_living_log', 'bank_cash_log', 'total_cash_log', 'trader_cash_log',
                     'population_change_rate_log', 'tenure_log', 'social_class_log', 'unrest_log',
                     'disease_cases_log', 'tax_distribution_log', 'faction_support_log', 'faction_grievance_log', 'forage_log',
                     'surplus_value_log', 'rate_of_exploitation_log', 'protest_energy_log', 'medical_spending_private_log',
                     'medical_spending_public_log', 'trade_flow_log', 'workplace_accidents_log', 'sabotage_log',
                     'untreated_cases_log', 'avg_alienation_log', 'avg_health_attrition_log', 'avg_consciousness_log',
                     'strikers_log', 'broken_machinery_log', 'entertainment_log', 'soil_fertility_log',
                     'nutrition_density_log', 'pollution_air_log', 'pollution_water_log', 'pollution_soil_log',
                     'workday_cap_log', 'avg_shift_hours_log', 'rent_collected_log', 'rent_arrears_log',
                     'tribute_collected_log', 'export_value_log', 'import_value_log', 'net_trade_value_log')
        for name in ('farms', 'food_initialization', 'water_allocations', 'water_allocation_events', 'career_events', 'households', 'household_people', *histories):
            expected = getattr(tile, name, [] if name == 'career_events' else {})
            if name == 'household_people':
                expected = {ident: actor.id for ident, actor in expected.items()}
            compare(f'{tile.name}:{name}', expected, decode(native_tile[name]) if name in native_tile else ([] if name == 'career_events' else {}))
        for name in ('subsistence_journeys', 'subsistence_migration_log'):
            expected = getattr(tile, name, [])
            compare(f'{tile.name}:{name}', expected,
                    decode(native_tile.get(name, [])))
        if market_enabled:
            for name in ('sold_log', 'demand_log', 'supply_log', '_trade_prices'):
                compare(f'{tile.name}:{name}', getattr(tile, name, {}), decode(native_tile.get(name, {})))
            compare(f'{tile.name}:market_ledger_totals', market_totals(getattr(tile, 'economic_events', [])),
                    market_totals(decode(native_tile.get('economic_events', []))))
        for name in ('market_charters', 'concession_petitions', 'concession_events'):
            compare(f'{tile.name}:{name}', concession_state(getattr(tile, name, [])),
                    concession_state(decode(native_tile.get(name, []))))
        if not tile.wilderness:
            compare(f'{tile.name}:work_allocations', getattr(tile, 'work_allocations', []),
                    decode(native_tile.get('work_allocations', [])))
            for name in ('workhouse_inmates_log', 'dead_pop', 'dead_starved_population', 'infant_fatalities_log'):
                compare(f'{tile.name}:{name}', getattr(tile, name), decode(native_tile[name]))
        compare(f'{tile.name}:disease_fatalities_log', tile.disease_fatalities_log, decode(native_tile['disease_fatalities_log']))
        compare(f'{tile.name}:water_rights', [vars(right) for right in tile.water_rights], decode(native_tile['water_rights']))
        compare(f'{tile.name}:granary_stock', tile.granary_stock, native_tile.get('granary_stock'))
        institution_ref = native_tile.get('_institutions')
        institution = objects[institution_ref['ref']]['fields'] if isinstance(institution_ref, dict) and 'ref' in institution_ref else {}
        if tile.bank is not None and isinstance(institution.get('bank'), dict):
            bank = objects[institution['bank']['ref']]['fields']
            for name in ('capital', 'total_deposits', 'total_liabilities', 'total_deposit_interest_paid'):
                compare(f'{tile.name}:bank.{name}', getattr(tile.bank, name), bank[name])
            # Python retains zero-balance depositor keys after withdrawals and
            # death cleanup. Native stores only live deposit accounts; zero
            # entries cannot earn interest or fund a transaction, so compare
            # the monetary account state without treating an empty key as a
            # gameplay difference.
            python_deposits = {a.id: value for a, value in tile.bank.deposits.items()
                               if abs(value) > 1e-9}
            native_deposits = {int(actor_id): value for actor_id, value in decode(bank['deposits']).items()
                               if abs(value) > 1e-9}
            compare(f'{tile.name}:bank.deposits', python_deposits, native_deposits)
        if tile.charity is not None and isinstance(institution.get('charity'), dict):
            charity = objects[institution['charity']['ref']]['fields']
            compare(f'{tile.name}:charity_log', tile.charity.log, decode(charity['log']))
            compare(f'{tile.name}:charity_stocks', tile.charity.food_by_site_milli, decode(charity['food_by_site_milli']))
        if tile.gov is not None and isinstance(institution.get('gov'), dict):
            government = objects[institution['gov']['ref']]['fields']
            compare(f'{tile.name}:government_stocks', tile.gov.food_by_site_milli, decode(government['food_by_site_milli']))
            compare(f'{tile.name}:government_income', tile.gov.income_log, decode(government['income_log']))
            compare(f'{tile.name}:pending_government_income', tile.gov._income_pending, decode(government['_income_pending']))
            for name in ('borrow_log', 'tax_rate', 'tax_rate_log'):
                compare(f'{tile.name}:government.{name}', getattr(tile.gov, name), decode(government[name]))
        exchanges = dict(objects[native_tile['forex_desks']['ref']]['items'])
        for destination, desk in tile.forex_desks.items():
            native_desk = objects[exchanges[destination]['ref']]['fields'] if destination in exchanges else None
            compare(f'{tile.name}:{destination}:forex_log', desk.log,
                    decode(native_desk['log']) if native_desk is not None else None)
    for tile in server.tiles:
        for actor in tile.agents:
            row = fields.get(actor.id)
            if row is not None:
                compare(f'{actor.id}:output', getattr(actor.output, 'name', None), decode(row['output']))
                compare(f'{actor.id}:primary_livelihood', getattr(actor.primary_livelihood, 'name', None), decode(row['primary_livelihood']))
    population_death_outcome = None
    if population_death_person is not None:
        actor_id = population_death_person.id
        fixture_region = next(tile for tile in server.tiles if tile.name == population_death_fixture['region'])
        python_alive = bool(population_death_person.alive)
        native_actor = fields.get(actor_id)
        native_alive = bool(decode(native_actor['alive'])) if native_actor is not None else False
        python_roster = any(actor.id == actor_id for actor in fixture_region.agents)
        native_roster = actor_id in decode(native_regions[fixture_region.name]['agents'])
        compare('population_death:alive', python_alive, native_alive)
        compare('population_death:roster', python_roster, native_roster)
        expected_death = bool(args.population_starvation_death or args.population_estate_death
                              or args.population_heir_estate_death
                              or args.population_multi_heir_estate_death
                              or args.population_bankless_estate_death
                              or args.population_route_cargo_death)
        compare('population_death:fixture_expectation', expected_death, not python_alive)
        compare('population_death:native_fixture_expectation', expected_death, not native_alive)
        compare('population_death:death_history', list(fixture_region.dead_pop),
                decode(native_regions[fixture_region.name]['dead_pop']))
        compare('population_death:starvation_history', list(fixture_region.dead_starved_population),
                decode(native_regions[fixture_region.name]['dead_starved_population']))
        python_population_after = sum(
            sum(1 for actor in region.agents if actor.alive) + region.wilderness_pop
            for region in server.tiles)
        native_population_after = sum(
            decode(native_regions[region.name].get('wilderness_pop', 0))
            + sum(1 for ident in decode(native_regions[region.name].get('agents', []))
                  if ident in fields and decode(fields[ident].get('alive')))
            for region in server.tiles)
        if args.turns <= 2:
            compare('population_death:resident_plus_wilderness_total',
                    python_population_after, native_population_after)
        else:
            # Longer lifecycle runs can contain ordinary births and departures;
            # compare their full resident-plus-wilderness totals across runtimes.
            compare('population_death:population_total_parity',
                    python_population_after, native_population_after)
        population_death_outcome = dict(
            actor_id=actor_id,
            region=fixture_region.name,
            lifecycle_enabled=population_death_fixture['lifecycle_enabled'],
            expected_death=expected_death,
            python_alive=python_alive,
            native_alive=native_alive,
            python_in_roster=python_roster,
            native_in_roster=native_roster,
            python_dead_pop=list(fixture_region.dead_pop),
            native_dead_pop=decode(native_regions[fixture_region.name]['dead_pop']),
            python_starved_deaths=list(fixture_region.dead_starved_population),
            native_starved_deaths=decode(native_regions[fixture_region.name]['dead_starved_population']),
            population_total_before=population_death_fixture['population_total_before'],
            python_population_after=python_population_after,
            native_population_after=native_population_after,
            population_delta=python_population_after
            - population_death_fixture['population_total_before'])
    infant_loss_outcome = None
    if infant_loss_fixture is not None:
        region = next(tile for tile in server.tiles if tile.name == infant_loss_fixture['region'])
        native_region = native_regions[region.name]
        native_accounts = decode(native_region.get('food_accounts', {}))
        python_accounts = getattr(region, 'food_accounts', {})
        python_events = [row for row in python_accounts.get('events', [])
                         if row.get('kind') == 'birth_food_cost']
        native_events = [row for row in native_accounts.get('events', [])
                         if row.get('kind') == 'birth_food_cost']
        event_fields = ('turn', 'kind', 'good', 'units', 'source', 'destination',
                        'reason', 'trace_event_id')
        python_event_semantics = [{key: row.get(key) for key in event_fields}
                                  for row in python_events]
        native_event_semantics = [{key: row.get(key) for key in event_fields}
                                  for row in native_events]
        compare('population_infant_loss:recorded', len(python_events) > 0, True)
        compare('population_infant_loss:native_recorded', len(native_events) > 0, True)
        compare('population_infant_loss:food_account', python_event_semantics,
                native_event_semantics)
        compare('population_infant_loss:fatality_history', list(region.infant_fatalities_log),
                decode(native_region['infant_fatalities_log']))
        infant_loss_outcome = dict(region=region.name, parent_ids=infant_loss_fixture['parent_ids'],
                                   python_events=python_events, native_events=native_events,
                                   python_fatalities=list(region.infant_fatalities_log),
                                   native_fatalities=decode(native_region['infant_fatalities_log']))
    age_boundary_outcome = None
    if age_boundary_fixture is not None:
        region = next(tile for tile in server.tiles if tile.name == age_boundary_fixture['region'])
        crossing_id = age_boundary_fixture['crossing_id']
        crossing = next(person for person in region.agents if person.id == crossing_id)
        native_crossing = fields[crossing_id]
        below_id = age_boundary_fixture['below_id']
        below = next(person for person in region.agents if person.id == below_id)
        native_below = fields[below_id]
        python_events = [event for event in region.career_events
                         if event.get('person_id') == crossing_id]
        native_events = [event for event in decode(native_regions[region.name]['career_events'])
                         if event.get('person_id') == crossing_id]
        python_below_events = [event for event in region.career_events
                               if event.get('person_id') == below_id]
        native_below_events = [event for event in decode(native_regions[region.name]['career_events'])
                               if event.get('person_id') == below_id]
        event_fields = ('turn', 'person_id', 'old', 'new', 'reason', 'voluntary')
        python_event_semantics = [{key: event.get(key) for key in event_fields}
                                  for event in python_events]
        native_event_semantics = [{key: event.get(key) for key in event_fields}
                                  for event in native_events]
        compare('population_age_boundary:crossing_age', age_boundary_fixture['crossing_age'],
                crossing.age(server.turn))
        compare('population_age_boundary:below_age', age_boundary_fixture['below_age'],
                below.age(server.turn))
        compare('population_age_boundary:entry_event', len(python_events), 1)
        compare('population_age_boundary:native_entry_event', python_event_semantics,
                native_event_semantics)
        compare('population_age_boundary:below_entry_event', len(python_below_events), 0)
        compare('population_age_boundary:native_below_entry_event', python_below_events,
                native_below_events)
        compare('population_age_boundary:primary_livelihood',
                age_boundary_fixture['crossing_livelihood'],
                getattr(crossing.primary_livelihood, 'name', None))
        compare('population_age_boundary:native_primary_livelihood',
                getattr(crossing.primary_livelihood, 'name', None),
                decode(native_crossing['primary_livelihood']))
        compare('population_age_boundary:below_primary_livelihood', None,
                getattr(below.primary_livelihood, 'name', None))
        compare('population_age_boundary:native_below_primary_livelihood',
                getattr(below.primary_livelihood, 'name', None),
                decode(native_below['primary_livelihood']))
        age_boundary_outcome = dict(region=region.name,
                                    crossing_id=crossing_id, crossing_age=crossing.age(server.turn),
                                    python_events=python_event_semantics,
                                    native_events=native_event_semantics,
                                    below_id=below_id, below_age=below.age(server.turn),
                                    below_python_events=python_below_events,
                                    below_native_events=native_below_events,
                                    python_primary_livelihood=getattr(crossing.primary_livelihood, 'name', None),
                                    native_primary_livelihood=decode(native_crossing['primary_livelihood']),
                                    below_primary_livelihood=getattr(below.primary_livelihood, 'name', None),
                                    native_below_primary_livelihood=decode(native_below['primary_livelihood']))
    saved = root['python_rng']['tuple']
    rng_equal = (saved[0], tuple(saved[1]['tuple']), saved[2]) == random.getstate()
    trace = check(str(target) + '.records.jsonl')
    payroll_trace_outcome = None
    if migration_credit_fixture is not None and migration_credit_fixture.get('payroll_shortfall'):
        records_path = Path(str(target) + '.records.jsonl')
        native_records = [json.loads(line) for line in records_path.read_text().splitlines()]
        firm_id = migration_credit_fixture['firm_id']
        native_decisions = [row for row in native_records
                            if row.get('kind') == 'corporate_payroll_funding_decision'
                            and row.get('firm_id') == firm_id]
        if not native_decisions:
            raise AssertionError(f'Missing payroll funding evidence for firm {firm_id}')
        native_status = [row for row in native_records
                         if row.get('kind') == 'labor_status_change'
                         and row.get('employer_before') == firm_id]
        region = next(tile for tile in server.tiles
                      if tile.name == migration_credit_fixture['region'])
        python_status = [event for event in getattr(region, 'labor_status_events', ())
                         if event.get('reason') == 'payroll_layoff'
                         and event.get('employer_before') == firm_id]
        fields_to_compare = ('person_id', 'before', 'after', 'reason',
                             'employer_before', 'employer_after')
        compare('trace:payroll_layoff_events',
                [{key: event.get(key) for key in fields_to_compare} for event in python_status],
                [{key: event.get(key) for key in fields_to_compare} for event in native_status])
        payroll_trace_outcome = dict(
            decision_count=len(native_decisions),
            layoffs=[event['person_id'] for event in native_status],
            python_layoffs=[event['person_id'] for event in python_status])
    migration_outcomes = {'python': {}, 'native': {}}
    if (args.migration or args.migration_cross_bank_arrival or args.migration_planning
            or combined_population_migration_immigration):
        records_path = Path(str(target) + '.records.jsonl')
        native_migration_plans = []
        for line in records_path.read_text().splitlines():
            row = json.loads(line)
            if row.get('kind') != 'subsistence_migration_planned':
                continue
            native_migration_plans.append({
                'turn': row['turn'], 'region': server.tiles[int(row['region'])].name,
                'actor_id': row['actor_id'], 'destination': row['destination'],
                'member_ids': row['member_ids']})
        compare('trace:subsistence_migration_plans', python_migration_plans,
                native_migration_plans)
        for tile in server.tiles:
            python_moves = getattr(tile, 'subsistence_journeys', [])
            native_moves = decode(native_regions[tile.name].get('subsistence_journeys', []))
            if python_moves or native_moves:
                migration_outcomes['python'][tile.name] = python_moves
                migration_outcomes['native'][tile.name] = native_moves
    migration_off_outcome = None
    if migration_off_fixture is not None:
        actor_id = migration_off_fixture['actor_id']
        source = next(tile for tile in server.tiles if tile.name == migration_off_fixture['region'])
        person = next(actor for actor in source.agents if actor.id == actor_id)
        native_actor = fields[actor_id]
        python_journeys = source.subsistence_journeys
        native_journeys = decode(native_regions[source.name].get('subsistence_journeys', []))
        compare('migration_off:actor_region', source.name, native_actor['region'])
        compare('migration_off:actor_roster', True, actor_id in decode(native_regions[source.name]['agents']))
        compare('migration_off:journey_retained', [migration_off_fixture['journey']], python_journeys)
        compare('migration_off:native_journey_retained', python_journeys, native_journeys)
        migration_off_outcome = dict(
            actor_id=actor_id, expected_region=source.name,
            python_region=person.region, native_region=native_actor['region'],
            python_journeys=python_journeys, native_journeys=native_journeys)
    wilderness_arrival_outcome = None
    if wilderness_arrival_fixture is not None:
        source = next(tile for tile in server.tiles
                      if tile.name == wilderness_arrival_fixture['source'])
        destination = next(tile for tile in server.tiles
                           if tile.name == wilderness_arrival_fixture['destination'])
        member_ids = wilderness_arrival_fixture['member_ids']
        migration_enabled = wilderness_arrival_fixture['migration_enabled']
        expected_arrived = sorted(member_ids) if migration_enabled else []
        python_arrived = sorted(actor.id for actor in destination.agents
                                if actor.id in member_ids)
        native_arrived = sorted(actor_id for actor_id in member_ids
                                if fields.get(actor_id, {}).get('region') == destination.name
                                and actor_id in decode(native_regions[destination.name]['agents']))
        compare('wilderness_arrival:member_ids', expected_arrived, python_arrived)
        compare('wilderness_arrival:native_member_ids', python_arrived, native_arrived)
        python_source_members = sorted(actor.id for actor in source.agents
                                       if actor.id in member_ids)
        native_source_members = sorted(actor_id for actor_id in member_ids
                                       if actor_id in decode(native_regions[source.name]['agents']))
        expected_source_members = [] if migration_enabled else sorted(member_ids)
        compare('wilderness_arrival:source_members', expected_source_members, python_source_members)
        compare('wilderness_arrival:native_source_cleared', python_source_members,
                native_source_members)
        python_journeys = decode(source.subsistence_journeys)
        native_journeys = decode(native_regions[source.name].get('subsistence_journeys', []))
        expected_journeys = [] if migration_enabled else [wilderness_arrival_fixture['journey']]
        compare('wilderness_arrival:journeys', expected_journeys, python_journeys)
        compare('wilderness_arrival:native_journeys', python_journeys, native_journeys)
        python_population = sum(sum(1 for actor in tile.agents if actor.alive)
                                + tile.wilderness_pop for tile in server.tiles)
        native_population = sum(len([actor_id for actor_id in decode(native_regions[tile.name]['agents'])
                                     if fields.get(actor_id, {}).get('alive')])
                                + decode(native_regions[tile.name].get('wilderness_pop', 0))
                                for tile in server.tiles)
        compare('wilderness_arrival:resident_plus_wilderness_total',
                python_population, native_population)
        wilderness_arrival_outcome = dict(
            source=source.name, destination=destination.name, member_ids=member_ids,
            migration_enabled=migration_enabled,
            python_arrived=python_arrived, native_arrived=native_arrived,
            python_source_members=python_source_members,
            expected_source_members=expected_source_members,
            native_source_members=native_source_members,
            python_journeys=python_journeys, native_journeys=native_journeys,
            python_population=python_population, native_population=native_population)
    population_bankless_estate_outcome = None
    if population_bankless_estate_fixture is not None:
        region_name = population_bankless_estate_fixture['region']
        region = next(tile for tile in server.tiles if tile.name == region_name)
        python_estates = [agent.id for agent in getattr(region, 'unclaimed_estates', [])]
        native_estates = decode(native_regions[region_name].get('unclaimed_estates', []))
        actor_id = population_bankless_estate_fixture['actor_id']
        person = population_death_person
        native_actor = fields[actor_id]
        python_roster = any(actor.id == actor_id for actor in region.agents)
        native_roster = actor_id in decode(native_regions[region_name]['agents'])
        compare('population_bankless_estate:retained', [actor_id], python_estates)
        compare('population_bankless_estate:native_retained', python_estates, native_estates)
        compare('population_bankless_estate:actor_absent_roster', False, python_roster)
        compare('population_bankless_estate:native_actor_absent_roster', python_roster, native_roster)
        compare('population_bankless_estate:cash_retained', person.cash, native_actor['cash'])
        compare('population_bankless_estate:wood_retained',
                person.inventory[Goods.wood.value],
                objects[native_actor['inventory']['ref']]['items'][Goods.wood.value])
        population_bankless_estate_outcome = dict(
            actor_id=actor_id, python_estates=python_estates,
            native_estates=native_estates, python_in_roster=python_roster,
            native_in_roster=native_roster, python_cash=person.cash,
            native_cash=native_actor['cash'],
            python_wood=person.inventory[Goods.wood.value],
            native_wood=objects[native_actor['inventory']['ref']]['items'][Goods.wood.value])
    rng_audit = None
    if args.rng_audit:
        records_path = Path(str(target) + '.records.jsonl')
        native_shuffle_audit = [json.loads(line) for line in records_path.read_text().splitlines()
                                if '"kind":"rng_shuffle_audit"' in line]
        native_immigration_audit = [json.loads(line) for line in records_path.read_text().splitlines()
                                    if '"kind":"immigration_choice_audit"' in line]
        rng_audit = {'python_shuffles': python_shuffle_audit,
                     'native_shuffles': native_shuffle_audit,
                     'python_immigration': python_immigration_audit,
                     'native_immigration': native_immigration_audit}
    from native_state_diff import graph_differences
    complete_state = graph_differences(expected_state, actual_state)
    report = dict(seed=args.seed, turns=args.turns, profile=profile, institutions_fixture=args.institutions,
                  empty_settlement_fixture=args.empty_settlement, native=json.loads(native.stdout),
                  observations_fixture=args.observations,
                  charters_fixture=args.charters,
                  cargo_fixture=args.cargo,
                  emergency_food_fixture=args.emergency_food,
                  emergency_food_levy_fixture=args.emergency_food_levy,
                  storage_overflow_fixture=args.storage_overflow,
                  corporate_workshop_fixture=production_enabled,
                  corporate_shift_hours=args.corporate_shift_hours if production_enabled else None,
                  migration_credit_fixture=migration_credit_fixture,
                  migration_cross_bank_fixture=migration_cross_bank_fixture,
                  migration_cross_bank_outcome=migration_cross_bank_outcome,
                  migration_off_fixture=migration_off_fixture,
                  migration_off_outcome=migration_off_outcome,
                  migration_outcomes=migration_outcomes,
                  population_death_fixture=population_death_fixture,
                  population_death_outcome=population_death_outcome,
                  population_estate_fixture=population_estate_fixture,
                  population_estate_outcome=population_estate_outcome,
                  population_wage_claim_fixture=population_wage_claim_fixture,
                  population_wage_claim_outcome=population_wage_claim_outcome,
                  population_cargo_fixture=population_cargo_fixture,
                  population_cargo_outcome=population_cargo_outcome,
                  population_bankless_estate_fixture=population_bankless_estate_fixture,
                  population_bankless_estate_outcome=population_bankless_estate_outcome,
                  wilderness_arrival_fixture=wilderness_arrival_fixture,
                  wilderness_arrival_outcome=wilderness_arrival_outcome,
                  frontier_claim_fixture=frontier_claim_fixture,
                  frontier_claim_outcome=frontier_claim_outcome,
                  chain_immigration_fixture=chain_immigration_fixture,
                  chain_immigration_outcome=chain_immigration_outcome,
                  birth_benefits_fixture=birth_benefits_fixture,
                  birth_benefits_outcome=birth_benefits_outcome,
                  population_infant_loss_fixture=infant_loss_fixture,
                  population_infant_loss_outcome=infant_loss_outcome,
                  population_age_boundary_fixture=age_boundary_fixture,
                  population_age_boundary_outcome=age_boundary_outcome,
                  python_immigration_audit=python_immigration_audit,
                  payroll_trace_outcome=payroll_trace_outcome,
                  python_seconds=python_seconds, compared_domain_fields_equal=not counts,
                  rng_shuffle_audit=rng_audit,
                  domain_comparisons=checked, executable_sha256=hashlib.sha256(args.executable.read_bytes()).hexdigest(),
                  python_rng_equal=rng_equal, mismatch_counts=counts, first_mismatches=mismatches,
                  trace=trace, coverage='Integration preview. Complete state and game-event parity pending.')
    report['complete_state'] = complete_state
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({**report, 'complete_state': {key: value for key, value in complete_state.items()
                                                  if key != 'fields'}}, indent=2))
    if counts or not rng_equal:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
