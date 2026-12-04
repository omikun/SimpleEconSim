"""Anti-involution horizontal M&A (corporate buyouts) in oversupplied sectors.

When a sector has >= 2 competing corporations and local demand/supply < 0.95,
a profitable dominant firm can acquire a distressed or smaller rival to prevent
cutthroat involution (price wars), absorbing inventory/partial machinery and
mothballing excess capacity while preserving strict cash conservation.
"""
from __future__ import annotations


def run_horizontal_buyouts(region, t: int) -> list[dict]:
    """Execute up to one horizontal buyout per oversupplied sector on *region*."""
    agents = getattr(region, 'agents', ()) or ()
    by_good: dict = {}
    for a in agents:
        if (getattr(a, 'alive', True) and getattr(a, 'is_corporation', False)
                and not getattr(a, 'business_closed', False)):
            by_good.setdefault(a.output, []).append(a)

    events: list[dict] = []
    dr_log = getattr(region, 'demand_ratio_log', {}) or {}
    recipes = getattr(region, 'recipes', {}) or {}
    bank = getattr(region, 'bank', None)
    gov_agent = getattr(getattr(region, 'gov', None), 'agent', None)

    for good, firms in by_good.items():
        if len(firms) < 2:
            continue
        series = dr_log.get(good) or ()
        if not series:
            continue
        last_ds = float(series[-1])
        if last_ds <= 0.0 or last_ds >= 0.95:
            continue

        # Sort deterministically: largest workforce, then highest cash, then lowest id
        firms.sort(key=lambda f: (-len(getattr(f, 'employees', ()) or ()), -float(f.cash), f.id))
        acquirer = firms[0]
        if int(getattr(acquirer, 'consecutive_loss_turns', 0) or 0) > 0:
            continue

        acq_emp = len(getattr(acquirer, 'employees', ()) or ())
        acq_payroll = acq_emp * float(getattr(acquirer, 'wage', 1.0) or 1.0)
        acq_dep = bank.deposit_balance(acquirer) if (bank is not None and hasattr(bank, 'deposit_balance')) else 0.0
        acq_liquid = float(acquirer.cash) + float(acq_dep)

        # Find first eligible distressed or small rival target
        target = None
        for cand in firms[1:]:
            c_emp = len(getattr(cand, 'employees', ()) or ())
            c_payroll = c_emp * float(getattr(cand, 'wage', 1.0) or 1.0)
            c_loss = int(getattr(cand, 'consecutive_loss_turns', 0) or 0)
            distressed = (c_loss >= 2) or (float(cand.cash) < 2.0 * c_payroll)
            small_in_glut = (last_ds < 0.85) and (c_emp <= max(1, acq_emp // 2))
            if distressed or small_in_glut:
                target = cand
                break
        if target is None:
            continue

        # Valuation: physical machinery + 50% of inventory market value, discounted if distressed
        t_mach = max(0.0, float(getattr(target, 'machinery_level', 1.0) or 0.0)
                     - float(getattr(target, 'broken_machinery', 0.0) or 0.0))
        inv_val = 0.0
        for g_key, rec in recipes.items():
            q = float(target.inv_get(g_key, 0))
            if q > 0:
                inv_val += q * float(rec.get('price', 1.0) or 1.0)
        distress_mult = 0.75 if int(getattr(target, 'consecutive_loss_turns', 0) or 0) >= 2 else 1.0
        equity_price = round(max(10.0, (t_mach * 25.0 + inv_val * 0.5) * distress_mult), 2)

        # Require acquirer to retain >= 2 turns of payroll after funding buyout
        if acq_liquid - equity_price < 2.0 * acq_payroll:
            continue

        # Withdraw acquirer deposit if needed
        if float(acquirer.cash) < equity_price and bank is not None and acq_dep > 0:
            need = min(float(acq_dep), equity_price - float(acquirer.cash))
            if need > 0 and hasattr(bank, 'withdraw'):
                bank.withdraw(acquirer, need, t=t, reason='corporate_buyout')
        if float(acquirer.cash) + 1e-9 < equity_price:
            continue

        # Recipient of buyout proceeds & target's remaining cash (strict cash conservation)
        owner = getattr(target, 'owner', None)
        recipient = owner if (owner is not None and getattr(owner, 'alive', False)) else gov_agent
        if recipient is None:
            continue

        # 1. Pay equity_price from acquirer -> target owner
        acquirer.cash -= equity_price
        recipient.cash += equity_price

        # 2. Withdraw target deposits and transfer target's remaining cash -> target owner
        if bank is not None and hasattr(bank, 'deposit_balance'):
            t_dep = float(bank.deposit_balance(target))
            if t_dep > 0 and hasattr(bank, 'withdraw'):
                bank.withdraw(target, t_dep, t=t, reason='buyout_liquidation')
        t_cash = max(0.0, float(target.cash))
        if t_cash > 0:
            target.cash -= t_cash
            recipient.cash += t_cash

        # 3. Transfer target physical inventory -> acquirer
        for g_key in recipes.keys():
            q = target.inv_get(g_key, 0)
            if q > 0:
                target.inv_add(g_key, -q)
                acquirer.inv_add(g_key, q)

        # 4. Absorb 50% of working machinery; mothball 50% to reduce industry oversupply
        absorbed_mach = round(t_mach * 0.5, 3)
        mothballed_mach = round(t_mach - absorbed_mach, 3)
        acquirer.machinery_level = float(getattr(acquirer, 'machinery_level', 1.0) or 1.0) + absorbed_mach

        # 5. Transfer employees up to acquirer's max_employees; release redundant workers
        acq_max = int(getattr(acquirer, 'max_employees', 10) or 10)
        absorbed_w = 0
        released_w = 0
        for emp in list(getattr(target, 'employees', ()) or ()):
            if len(acquirer.employees) < acq_max:
                emp.employer = acquirer
                acquirer.employees.append(emp)
                absorbed_w += 1
            else:
                emp.employer = None
                la = getattr(emp, 'labor_agreement', None)
                if la is not None:
                    la.active = False
                released_w += 1
        target.employees.clear()

        # 6. Close target firm
        target.business_closed = True
        target.is_corporation = False
        target.alive = False

        events.append({
            'turn': t,
            'kind': 'corporate_buyout',
            'acquirer_id': acquirer.id,
            'target_id': target.id,
            'good': getattr(good, 'name', str(good)),
            'price_paid': equity_price,
            'demand_ratio': round(last_ds, 3),
            'workers_absorbed': absorbed_w,
            'workers_released': released_w,
            'machinery_mothballed': mothballed_mach,
        })
    return events
