"""Coming-of-age entry into the existing household livelihood."""
from goods import Goods

def handle_career_switching(ctx, t, agent, agents,
                            choices_list, bottleneck_weights, number_of_switches):
    """Demographics shares the earlier career decision; it never rolls another move."""
    region = getattr(ctx, 'source_region', None)
    # Coming of age commits the existing household trade; this is an initial
    # livelihood record, not a second opportunity to depart a profession.
    from labor_choice import career_lifecycle_age, apply_career_switch
    if (career_lifecycle_age(agent, t) >= 14
            and getattr(agent, 'primary_livelihood', None) is None
            and agent.output not in (Goods.none, Goods.gov)
            and not getattr(agent, 'military_unit_id', None)):
        apply_career_switch(region, agent, agent.output, t,
                            kind='youth_livelihood_entry', reason='adult_entry',
                            record_class='outcome')
    return 0, number_of_switches
