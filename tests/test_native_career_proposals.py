"""The whole native proposal phase retains choices, evidence and stable ties."""
import copy
import random
import unittest
from unittest.mock import patch

from goods import Goods
from native_acceleration import kernels
from read_observations import read_scope
from career_transitions import _collect_proposals_python, populations, working_adult, step_careers
from career_proposal_batch import collect
from tests.test_career_transitions import fixture, firm


def normalized(result):
    proposals, gains, market = result
    return ([(a, b, c, d, person.id, good, employer.id if employer else None,
              decision, current, value, reason, penalty)
             for a, b, c, d, person, good, employer, decision, current, value, reason, penalty in proposals], gains, market)


@unittest.skipUnless(kernels(), 'Optional C++ kernels are not built')
class NativeCareerProposalTests(unittest.TestCase):
    def compare(self, region, *, independent=True, turn=3):
        states = []
        for native in (False, True):
            world = copy.deepcopy(region)
            counts = populations(world, turn)
            people = sorted((p for p in world.agents if working_adult(p, turn)), key=lambda p: p.id)
            firms = sorted((p for p in world.agents if p.is_corporation), key=lambda p: p.id)
            events = []
            def emit(*args, **kwargs): events.append(copy.deepcopy(kwargs))
            with read_scope(), patch('run_trace.emit', side_effect=emit):
                result = (collect if native else _collect_proposals_python)(world, turn, counts, people, firms, independent)
            self.assertIsNot(result, NotImplemented)
            states.append((normalized(result), getattr(world, 'career_choice_log', []),
                           getattr(world, 'labor_decision_log', []), events,
                           [getattr(p, 'livelihood_viability', None) for p in people]))
        self.assertEqual(*states)

    def test_hungry_workers_funded_and_unfunded_vacancies(self):
        region, people = fixture(16)
        for p in people:
            p.calorie_deficit_kcal = 500
            p.cash = 0
        for wage, cash, slots in ((30, 100000, 5), (30, 0, 5), (50, 100000, 0), (0, 100000, 5)):
            firm(region, wage=wage, cash=cash, slots=slots)
        self.compare(region)

    def test_stable_workers_empty_firms_and_disabled_independence(self):
        region, _ = fixture(8)
        self.compare(region)
        self.compare(region, independent=False)
        self.compare(fixture(0)[0])

    def test_existing_employers_quit_penalties_and_food_contracts(self):
        region, people = fixture(12)
        employers = [firm(region, good=Goods.wood, wage=1), firm(region, good=Goods.food, wage=10)]
        employers[1].contracted_food_units = 2
        employers[1].inv_set(Goods.food, 20)
        region.labor_laws = {'quit_penalty': 'enacted'}
        for i, person in enumerate(people):
            employer = employers[i % 2]
            person.employer = employer
            person.output = person.primary_livelihood = employer.output
            person.calorie_deficit_kcal = 500
            employer.employees.append(person)
        self.compare(region)
        self.compare(region, independent=False)

    def test_seeded_mixed_workers_and_firm_ties(self):
        rng = random.Random(7104)
        for _ in range(12):
            region, people = fixture(10)
            region.commons_capacity = rng.choice([0, 10, 100])
            for p in people:
                p.calorie_deficit_kcal = rng.choice([0, 100, 500])
                p.cash = rng.choice([0, 5, 100, 10000])
                p.output = p.primary_livelihood = rng.choice([Goods.food, Goods.wood, Goods.wool])
                p.inv_set(Goods.food, rng.choice([0, 2, 10]))
                p.hungry_steps = rng.randrange(5)
            for wage in (10, 10, 20):
                firm(region, good=rng.choice([Goods.wood, Goods.food]), wage=wage, slots=rng.choice([0, 3, 20]))
            self.compare(region)

    def test_patched_forecasts_retain_original_sequence(self):
        region, people = fixture(4)
        with patch('career_transitions._returns', return_value=(1, 'custom')):
            self.assertIs(collect(region, 1, {}, people, [], True), NotImplemented)

    def test_preparing_a_frame_does_not_persist_viability(self):
        from career_proposal_frame import prepare
        region, people = fixture(4)
        for person in people: person.calorie_deficit_kcal = 500
        with read_scope():
            frame = prepare(region, 3, populations(region, 3), people, [], True)
        self.assertIsNotNone(frame)
        self.assertTrue(all(row.viability['seeking'] for row in frame.workers))
        self.assertTrue(all(getattr(person, 'livelihood_viability', None) is None for person in people))

    def test_large_integer_prices_decline_before_losing_precision(self):
        from career_proposal_frame import prepare
        region, people = fixture(4)
        region.recipes = copy.deepcopy(region.recipes)
        region.recipes[Goods.food]['price'] = (1 << 54) + 1
        with read_scope():
            self.assertIsNone(prepare(region, 3, populations(region, 3), people, [], True))
        self.assertTrue(all(getattr(person, 'livelihood_viability', None) is None for person in people))

    def test_duplicate_rosters_and_subclasses_keep_reference(self):
        region, people = fixture(4)
        employer = firm(region)
        self.assertIs(collect(region, 1, {}, people, [employer, employer], True), NotImplemented)

    def test_equal_offers_keep_the_first_firm_and_live_vacancies_are_rechecked(self):
        region, people = fixture(16)
        for p in people: p.calorie_deficit_kcal = 500
        employers = [firm(region, wage=100), firm(region, wage=100)]
        with read_scope():
            result = collect(region, 3, populations(region, 3), people, employers, False)
        self.assertTrue(result[0])
        self.assertTrue(all(row[6] is employers[0] for row in result[0]))
        import career_transitions as careers
        prepare = careers.prepare_budgets
        def remove_vacancies(*args):
            result = prepare(*args)
            for employer in employers: employer.max_employees = 0
            return result
        with patch('career_transitions.prepare_budgets', side_effect=remove_vacancies):
            result = step_careers(region, 3, independent=False)
        self.assertEqual(result['hired'], 0)
        self.assertTrue(all(person.employer is None for person in people))

    def test_borrowable_payroll_is_not_rejected_for_zero_cash(self):
        from economy.credit_policy import funding_quote
        region, people = fixture(4)
        for p in people: p.calorie_deficit_kcal = 500
        employer = firm(region, wage=100, cash=0)
        region.bank.capital = 100000
        employer.credit_loss_turns = 19
        self.assertTrue(funding_quote(region, employer, 100, 3)['funded'])
        with read_scope():
            result = collect(region, 3, populations(region, 3), people, [employer], False)
        self.assertTrue(any(row[6] is employer for row in result[0]))
        employer.credit_loss_turns = 20
        with patch('economy.credit_policy.expected_result', return_value=1000):
            self.assertTrue(funding_quote(region, employer, 100, 3)['funded'])
            self.compare(region, independent=False)

    def test_bad_column_shapes_and_nonfinite_values_decline(self):
        from array import array
        native = kernels()
        columns = tuple(array('d', [0]) for _ in range(9))
        ids = tuple(array('q', [-1]) for _ in range(3))
        args = (columns, ids, array('d'), bytearray(), array('d'), bytearray(),
                array('d'), array('q'), bytearray(), array('d', [1, 0, 1, 1e-9, .001]))
        self.assertIsNone(native.career_proposals(*args))  # Normal food cannot be zero.
        columns[2][0] = 1
        self.assertIsNotNone(native.career_proposals(*args))
        columns[0][0] = float('nan')
        self.assertIsNone(native.career_proposals(*args))
