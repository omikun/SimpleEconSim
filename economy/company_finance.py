"""One company founding/equity writer, shared by ordinary and elite policies."""
from economy.credit_policy import fund_cash, lending_capacity
from state_handler import transfer_cash


def contribute_equity(region, owner, company, amount, turn, *, kind, decision_id=None):
    """Equity changes ownership funding, never the company's operating income."""
    from economy.elite_treasury_trace import _trace_government_company_equity
    owner_before, company_before = owner.cash, company.cash
    transfer_cash(owner, company, amount, region=region, kind=kind,
                  record_event_kind='owner_financing', turn=turn)
    _trace_government_company_equity(region, founder=owner, company=company, turn=turn,
        amount=amount, founder_cash_before=owner_before, founder_cash_after=owner.cash,
        company_cash_before=company_before, company_cash_after=company.cash,
        public_write_event_ids=[], investment_event_id=decision_id, investment_kind=kind)


def found_company(region, owner, output, turn, *, equity, target, wage, capacity,
                  transfer_inventory=False, decision_id=None):
    """Commit validated startup terms; a failed bank-capacity check is read-only."""
    if (getattr(owner, 'company_owned', None) is not None or equity < 0 or owner.cash < equity
            or max(0, target - equity) > lending_capacity(region.bank)):
        return None
    from agent import Agent, seed_traits
    company = Agent(turn)
    company.is_corporation = True
    seed_traits(company)
    company.output, company.owner = output, owner
    company._bank_ref, company.home_currency = region.bank, region.home_currency
    company.region = region.name
    company.wage, company.max_employees = wage, capacity
    company.safety_investment = getattr(region, 'safety_mandate', 0)
    contribute_equity(region, owner, company, equity, turn, kind='company_incorporation',
                      decision_id=decision_id)
    if not fund_cash(region, company, target, turn, reason='company_startup'):
        raise RuntimeError('Startup funding changed during an atomic company commitment')
    if transfer_inventory:
        for good in region.goods:
            held = owner.inv_get(good, 0)
            company.inv_set(good, held)
            company.cost_set(good, owner.cost_get(good, 0))
            owner.inv_set(good, 0)
    owner.company_owned = company
    return company
