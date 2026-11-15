"""Data-only plan intents replace ordinary input bids; the market settles them."""
from world_config import elite_planning_for
from economy.firm_economics import cash_reserve, scheduled_obligations
from read_observations import observed


def active_plan(region, actor):
    planner = getattr(region, 'elite_planner', None)
    plan = getattr(planner, '_active_plans', {}).get(actor.id)
    if not plan:
        return None
    from economy.elite_plan_execution import planning_enabled
    if elite_planning_for(region).mode != 'active' or not planning_enabled(region):
        return None
    return plan if (plan and plan.get('kind') in ('production_chain', 'production_hold')
                    and plan['status'] not in ('completed', 'cancelled')
                    and plan['deadline'] >= getattr(region, '_last_turn', 0)) else None


def spendable_cash(region, actor):
    plan = active_plan(region, actor)
    reserve = cash_reserve(actor, region) if plan else 0
    return max(0, actor.cash - reserve)


def input_bid(region, actor, good, *, submitted=False):
    plan = active_plan(region, actor)
    if not plan or getattr(good, 'name', str(good)) != plan['input_good']:
        return None
    turn = getattr(region, '_last_turn', 0)
    if plan['kind'] == 'production_hold':
        return 0
    if (plan['deadline'] < turn or plan.get('signature') != current_signature(actor, region)
            or plan['status'] not in ('ready', 'submitted', 'waiting_input')
            or (plan.get('submission_turn') == turn and not submitted)):
        return 0
    missing = max(0, plan['target_stock'] - actor.inv_get(good, 0))
    quantity = min(plan['purchase_quantity'] - plan['input_filled'], missing)
    cash = min(max(0, getattr(actor, 'remainingCash', actor.cash)), spendable_cash(region, actor))
    return max(0, int(min(quantity, cash // plan['limit_price'])))


@observed
def current_signature(actor, region):
    recipe = region.recipes.get(actor.output, {})
    workers = tuple(w.id for w in actor.employees if getattr(w, 'alive', True)
                    and not w.is_striking and not w.in_revolt
                    and w.id not in getattr(region, 'pollution_revolt_ids', ()))
    return (actor.output.name, getattr(recipe.get('input'), 'name', None), recipe.get('numInput'),
            recipe.get('production'), workers,
            max(0, getattr(actor, 'machinery_level', 1) - getattr(actor, 'broken_machinery', 0)),
            tuple(sorted(a.id for a in region.agents if getattr(a, 'company_owned', None) is actor)),
            getattr(actor, 'wage', 0), getattr(actor, 'shift_hours', 8))


def attach_order(region, actor, good, row, turn):
    row['order_id'] = f'{region.name}:{turn}:{actor.id}:{good.name}:buy'
    plan = active_plan(region, actor)
    if plan and good.name == plan['input_good']:
        row.update(plan_id=plan['plan_id'], step_id=plan.get('cursor', 0))
        plan.update(submission_turn=turn, status='waiting_input', pending_order=row['order_id'])


def cap_limit(region, actor, good, quantity, limit):
    plan = active_plan(region, actor)
    if not plan or not quantity:
        return limit
    limit = min(limit, spendable_cash(region, actor) / quantity)
    return min(limit, plan['limit_price']) if good.name == plan['input_good'] else limit
