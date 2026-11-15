"""Temporary, accounted meal funding; unused dependent money returns to its owner."""
import math

from households import buyer, demand, members, rebuild
from food_access import MEAL_BID_MULTIPLIER
from market_order_purpose import OrderPurpose
from state_handler import transfer_cash
from world_config import gameplay_flags_for


class HouseholdMealFunds:
    def __init__(self, region, turn):
        self.region, self.turn, self.advances = region, turn, []
        self.enabled = gameplay_flags_for(region).household_food

    def __enter__(self):
        if self.enabled:
            rebuild(self.region, self.turn)
        return self

    def transfer(self, payer, payee, amount, kind, guardian, event_ids=None):
        detail = dict(purpose=OrderPurpose.CONSUMPTION.value, household_buyer_id=guardian.id,
                      operation_id=f'household-meal:{self.region.name}:{self.turn}:{payer.id}:{payee.id}:{kind}')
        payer_before, payee_before = payer.cash, payee.cash
        moved = transfer_cash(payer, payee, amount, region=self.region, kind=kind,
            record_event_kind=kind, turn=self.turn, currency=self.region.home_currency,
            event_detail=detail, trace_inputs=detail, cap_at_payer_cash=True)
        if moved:
            from run_trace import emit
            ident = emit(self.region, kind=kind, record_class='transfer',
                subject={'type': 'household', 'id': str(guardian.id)},
                metric_id='finance.household_meal_funding', unit=self.region.home_currency,
                before=0, after=moved, inputs=dict(detail, payer_id=payer.id, recipient_id=payee.id,
                    payer_before=payer_before, payer_after=payer.cash,
                    recipient_before=payee_before, recipient_after=payee.cash))
            if ident is not None and event_ids is not None:
                event_ids.append(ident)
        return moved

    def prepare(self, order, price, event_ids):
        guardian = order['agent']
        if not self.enabled or guardian.cash < 0 or not buyer(guardian, self.region):
            return
        unit = getattr(guardian, 'home_currency', None) or self.region.home_currency
        if unit != self.region.home_currency:
            return
        meal = demand(guardian, self.region, reserve_turns=0)['meal_gap']
        required = math.ceil(meal) * max(0, price) * MEAL_BID_MULTIPLIER
        pledges = []
        self.advances.append((order, pledges))
        for member in sorted(members(guardian, self.region), key=lambda p: p.id):
            missing = max(0, required - guardian.cash)
            currency = getattr(member, 'home_currency', None) or self.region.home_currency
            if (missing <= 0 or member is guardian or currency != unit
                    or not member.is_native_child or member.age(self.turn) >= 14):
                continue
            # Existing bank withdrawal limits still apply; never borrow on a
            # child's behalf or spend a foreign-currency balance as local cash.
            bank = self.region.bank
            deposit = max(0, bank.deposits.get(member, 0))
            if member.cash < missing and deposit:
                bank.Withdraw(member, min(deposit, missing - member.cash), trace_region=self.region,
                    t=self.turn, reason='dependent_meal_budget', trace_event_ids=event_ids)
            amount = min(max(0, member.cash), missing)
            if amount:
                moved = self.transfer(member, guardian, amount, 'household_food_advance', guardian, event_ids)
                pledges.append((member, moved))

    def __exit__(self, *exception):
        for order, pledges in self.advances:
            guardian = order['agent']
            total = sum(amount for _, amount in pledges)
            if total <= 0:
                continue
            spent = order.get('spent_cash', 0)
            own_funds = max(0, guardian.cash + spent - total)
            charged = min(total, max(0, spent - own_funds))
            # Guardian pays first, including receipts earned in this auction.
            # Dependents share only the remaining actual cost, never an unfilled bid.
            for member, amount in pledges:
                refund = amount * (1 - charged / total)
                if refund > 0:
                    self.transfer(guardian, member, refund, 'household_food_refund', guardian)
