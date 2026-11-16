"""Ordered account reductions: one policy schema, Python reference, C++ batch."""
from enum import IntEnum
from functools import lru_cache
from native_acceleration import kernels


class Field(IntEnum):
    receipts = 0
    crop_value = 1
    purchases = 2
    wages = 3
    wage_extras = 4
    wage_income = 5
    other_costs = 6
    input_used = 7
    bank_interest_paid = 8
    crop_share_rent_paid = 9
    crop_share_rent_received = 10
    financing = 11
    fx_received = 12
    fx_paid = 13
    bank_deposit_fx_converted_out = 14
    bank_loan_repayment = 15
    company_debt_written_off = 16
    company_receivable_written_off = 17
    tax_arrears_written_off = 18
    tax_receivable_written_off = 19
    cash_obligation_written_off = 20
    obligation_receivable_written_off = 21
    crop_lien_debt_settled = 22
    crop_lien_receivable_settled = 23
    crop_lien_goods_paid = 24
    crop_lien_goods_received = 25
    crop_share_goods_paid = 26
    crop_share_goods_received = 27
    bank_deposit_loss = 28
    bank_cash_deposited = 29
    bank_cash_withdrawn = 30
    owner_loan_repaid = 31


@lru_cache(maxsize=1)
def rules():
    # stream: 0 local, 1 opening-filtered cash; party: 0 payer, 1 recipient.
    # value: 0 amount, 1 spot receipt, 2 amount+debt credit, 3 interest, 4 units.
    # Keep policies here; native code only executes this typed reduction schema.
    return (
        (0, 1, ('spot_sale', 'contract_delivery', 'market_sale_cash_receipt'), 1),
        (0, 1, ('spot_sale', 'contract_delivery'), 2),
        (0, 0, ('spot_sale', 'contract_delivery'), 0),
        (0, 0, ('wage',), 0),
        (0, 0, ('scrip_wage', 'wage_arrears_accrued'), 0),
        (1, 1, ('wage',), 0),
        (0, 0, ('freight', 'petition_fee', 'rent', 'tax', 'cash_tax'), 0),
        (0, 0, ('input_consumed',), 0),
        (0, 0, ('bank_loan_repayment',), 3),
        (0, 0, ('crop_share_rent',), 0),
        (0, 1, ('crop_share_rent',), 0),
        (1, 1, ('owner_financing',), 0),
        (1, 1, ('fx_conversion',), 0),
        (1, 0, ('fx_conversion', 'bank_fx_deposit_conversion'), 0),
        (1, 0, ('bank_fx_deposit_conversion',), 0),
        (1, 0, ('bank_loan_repayment',), 0),
        (0, 0, ('company_debt_writeoff',), 0),
        (0, 1, ('company_debt_writeoff',), 0),
        (0, 0, ('tax_arrears_writeoff',), 0),
        (0, 1, ('tax_arrears_writeoff',), 0),
        (0, 0, ('cash_obligation_writeoff',), 0),
        (0, 1, ('cash_obligation_writeoff',), 0),
        (0, 0, ('crop_lien_settlement',), 0),
        (0, 1, ('crop_lien_settlement',), 0),
        (0, 0, ('crop_lien_settlement',), 4),
        (0, 1, ('crop_lien_settlement',), 4),
        (0, 0, ('crop_share_rent',), 4),
        (0, 1, ('crop_share_rent',), 4),
        (0, 0, ('bank_deposit_haircut',), 0),
        (1, 0, ('bank_deposit',), 0),
        (1, 1, ('bank_withdrawal',), 0),
        (1, 0, ('owner_loan_repayment',), 0),
    )


def value(event, column):
    if column == 1 and event['kind'] == 'spot_sale':
        detail = event['detail']
        return detail.get('cash_receipt', detail.get('seller_receipt', event['amount']))
    if column == 2:
        return event['amount'] + event['debt_credit']
    if column == 3:
        return max(0.0, float(event['detail'].get('interest_paid', 0.0)))
    return event['quantity'] if column == 4 else event['amount']


def python_totals(actor_id, own, cash_own):
    streams = own, cash_own
    return tuple(sum(value(event, column) for event in streams[stream]
                     if event['kind'] in kinds
                     and event['recipient_id' if recipient else 'payer_id'] == actor_id)
                 for stream, recipient, kinds, column in rules())


@lru_cache(maxsize=1)
def _schema():
    return kernels().compile_account_rules(rules())


def batch_totals(actors, events, cash_events):
    if type(actors) not in (list, tuple):
        return None
    native = kernels()
    if native is None:
        return None
    return native.account_totals(_schema(), [a.id for a in actors], events, cash_events)
