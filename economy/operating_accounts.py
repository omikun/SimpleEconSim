"""Operating income from posted flows; financing and principal are excluded."""


def operating_result(events, actor):
    income = costs = 0.0
    company = getattr(actor, 'is_corporation', False)
    for event in events:
        kind, amount = event['kind'], event['amount']
        detail = event.get('detail', {})
        if event['recipient_id'] == actor.id:
            if kind in ('spot_sale', 'contract_delivery', 'market_sale_cash_receipt'):
                seller_tile = detail.get('seller_account_tile')
                if kind != 'spot_sale' or seller_tile is None or seller_tile == event.get('tile'):
                    income += detail.get('cash_receipt', detail.get('seller_receipt', amount))
            elif kind in ('wage', 'rent', 'crop_share_rent', 'owner_salary', 'dividend'):
                income += amount
        if event['payer_id'] != actor.id:
            continue
        if kind in ('freight', 'petition_fee', 'rent', 'tax', 'cash_tax'):
            costs += amount
        elif kind == 'bank_loan_repayment':
            costs += max(0, detail.get('interest_paid', 0))
        elif company and kind in ('wage', 'scrip_wage', 'wage_arrears_accrued', 'input_consumed', 'owner_salary'):
            costs += amount
        elif not company and kind in ('spot_sale', 'contract_delivery', 'crop_share_rent'):
            costs += amount
    return income - costs
