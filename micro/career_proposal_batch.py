"""Batch numeric choice work; materialize evidence in the original actor order."""
from native_acceleration import kernels
from career_proposal_frame import eligible, prepare

def collect(region, turn, counts, people, firms, independent):
    native = kernels()
    if native is None or not eligible(region, turn, people, firms):
        return NotImplemented
    try:
        frame = prepare(region, turn, counts, people, firms, independent)
    except (AttributeError, KeyError, TypeError, ValueError, OverflowError):
        # Replaying through the reference keeps compatibility failure points
        # and preceding evidence. Preparation has not persisted viability.
        return NotImplemented
    if frame is None:
        return NotImplemented
    result = native.career_proposals(frame.columns, frame.identities, frame.values,
        frame.present, frame.wages, frame.reasons, frame.meals, frame.good_ids, frame.flags, frame.context)
    if result is None:
        return NotImplemented
    selected, metrics, statuses = (memoryview(data).cast(kind) for data, kind in zip(result, ('q', 'd', 'B')))
    return materialize(region, turn, frame, selected, metrics, statuses)


def decision(row, firm, turn, wage, reason):
    from labor_choice import LaborDecision
    terms = row.terms
    return LaborDecision(worker_id=int(row.person.id), firm_id=int(firm.id), turn=int(turn),
        accepted=reason == 'accepted', reason=reason, reservation_wage=terms[0],
        offered_wage=wage, outside_food_estimate=terms[1], cash_due_estimate=terms[2])


def materialize(region, turn, frame, selected, metrics, statuses):
    from run_trace import emit
    from region_labor import _record_labor_decision
    proposals, gains = [], {}
    reasons = ('accepted', 'unavailable', 'no_vacancy', 'unfunded')
    recipes, firms = len(frame.goods), len(frame.firms)
    for i, row in enumerate(frame.workers):
        person, old = row.person, row.old
        if row.write_viability:
            person.livelihood_viability = row.viability
        record = {'turn': turn, 'person_id': person.id, 'current_return': row.current,
                  'current_profession': old.name if old else None, 'options': [], 'viability': row.viability}
        if row.viability['seeking']:
            assessed = record['options']
            for j, good in enumerate(frame.goods):
                if frame.present[i * recipes + j]:
                    assessed.append({'profession': good.name,
                        'return': frame.values[i * recipes + j] - row.penalty,
                        'feasibility': row.explanations[j]})
            for j, firm in enumerate(frame.firms):
                status = statuses[i * firms + j]
                if status == 0: continue  # The person's current employer.
                reason = reasons[status] if status < 4 else 'accepted'
                if status < 5:
                    reported = reason if status < 4 else 'lower_feasible_return'
                    _record_labor_decision(region, decision(row, firm, turn, frame.wages[j], reported))
                assessed.append({'profession': firm.output.name, 'firm_id': firm.id,
                                 'return': frame.wages[j] - row.penalty, 'feasibility': reason})
            choice = selected[i]
            if choice >= 0:
                firm = frame.firms[choice - recipes] if choice >= recipes else None
                good = firm.output if firm is not None else frame.goods[choice]
                chosen = decision(row, firm, turn, frame.wages[choice - recipes], 'accepted') if firm is not None else None
                explanation = 'funded wage' if firm is not None else row.explanations[choice]
                gain, delta, value = metrics[3 * i:3 * i + 3]
                proposals.append((gain, delta, person.id, good.value, person,
                                  good, firm, chosen, row.current, value, explanation, row.penalty))
                if old is not None and old != good:
                    gains[old.name] = max(gains.get(old.name, 0.0), gain)
            record['secured_meal_units'] = row.current_food
        region.career_choice_log = [*getattr(region, 'career_choice_log', []), record][-500:]
        emit(region, kind='worker_livelihood_options' if row.viability['seeking'] else 'worker_livelihood_stay',
             record_class='decision', phase='labor', subject={'type': 'agent', 'id': person.id, 'tile': region.name},
             metric_id='labor.career_options' if row.viability['seeking'] else 'labor.career_choice',
             unit='return' if row.viability['seeking'] else 'occupation', inputs=record)
    return proposals, gains, frame.market
