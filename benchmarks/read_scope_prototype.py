"""Benchmark-only snapshots inside audited read scopes; no gameplay code changes.

Migration plans future journeys but does not move people or change food/cash.
Career proposals are read-only until prepare_budgets starts commitment.
Food outlook is a read-only query. Caches never survive those boundaries.
"""
from collections import Counter
from contextlib import contextmanager
from functools import wraps
from unittest.mock import patch


@contextmanager
def observations(counts, *, surplus=False):
    import foraging
    import food_access
    from nutrition import basic_food_units
    original_potential, original_surplus = foraging.potential, food_access.food_surplus
    eligible_counts, capacities, potentials, surpluses = {}, {}, {}, {}
    active = [True]

    def potential(person, region):
        if not active[0]:
            return original_potential(person, region)
        key = id(person), id(region)
        counts['potential_requests'] += 1
        if key not in potentials:
            counts['potential_computations'] += 1
            if not foraging.can_forage(person, region):
                potentials[key] = 0.0
            else:
                if id(region) not in eligible_counts:
                    eligible_counts[id(region)] = sum(foraging.can_forage(a, region) for a in region.agents)
                    capacities[id(region)] = foraging.capacity(region)
                    counts['eligibility_population_scans'] += 1
                potentials[key] = min(basic_food_units(person),
                    capacities[id(region)] / max(1, eligible_counts[id(region)]), foraging.BASE_FORAGE_YIELD)
        return potentials[key]

    def food_surplus(person, region, *, emergency=False):
        if not active[0]:
            return original_surplus(person, region, emergency=emergency)
        key = id(person), id(region), emergency
        counts['surplus_requests'] += 1
        if key not in surpluses:
            counts['surplus_computations'] += 1
            surpluses[key] = original_surplus(person, region, emergency=emergency)
        return surpluses[key]

    with patch.object(foraging, 'potential', potential):
        if surplus:
            with patch.object(food_access, 'food_surplus', food_surplus):
                yield active
        else:
            yield active


@contextmanager
def prototype(mode):
    counts = Counter()
    if mode == 'baseline':
        yield counts
        return
    import sim_engine
    import career_transitions
    import food_outlook
    original_migration = sim_engine.run_migrations
    original_careers = career_transitions.step_careers
    original_budgets = career_transitions.prepare_budgets
    original_outlook = food_outlook.snapshot

    @wraps(original_migration)
    def migration(*args, **kwargs):
        with observations(counts, surplus=True):
            return original_migration(*args, **kwargs)

    @wraps(original_careers)
    def careers(*args, **kwargs):
        with observations(counts) as active:
            def budgets(*a, **kw):
                active[0] = False  # proposals end; re-read live state for commitments
                return original_budgets(*a, **kw)
            with patch.object(career_transitions, 'prepare_budgets', budgets):
                return original_careers(*args, **kwargs)

    @wraps(original_outlook)
    def outlook(*args, **kwargs):
        with observations(counts):
            return original_outlook(*args, **kwargs)

    with patch.object(sim_engine, 'run_migrations', migration):
        if mode == 'migration':
            yield counts
        else:
            with patch.object(career_transitions, 'step_careers', careers), patch.object(food_outlook, 'snapshot', outlook):
                yield counts
