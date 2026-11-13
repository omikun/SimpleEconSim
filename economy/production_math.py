"""Deterministic corporate production arithmetic shared by execution and forecasts."""


def active_slots(workers, available, input_units):
    return int(min(workers, available // input_units)) if input_units > 0 else int(workers)


def production_per_slot(base, workers, terrain, shift, practice, machinery):
    synergy = 1.0 + (.15 if workers < 4 else .20 if workers < 8 else .25 if workers < 12 else .30) * workers
    units = base * synergy * terrain * shift * practice
    if machinery < 1:
        units *= .5
    elif machinery > 1:
        units *= 1.0 + .40 * min(3, machinery - 1)
    return units


def success_probability(hungry_steps, stock, maximum, resource_factor=1.0):
    chance = 1.0
    if hungry_steps > 0:
        chance *= 1 / (1 + hungry_steps * .2)
    chance *= resource_factor
    return chance * max(0, 1 - stock / maximum)


def output_units(successful_slots, units_per_slot):
    return int(successful_slots * units_per_slot)


def workshop_units(throughput, inputs, input_ratio, protected, room):
    return min(max(0, int(throughput)), max(0, int((inputs - protected) / input_ratio)),
               max(0, int(room)))


def forecast_output(workers, units, inputs, input_units, chance, stock, maximum,
                    workshop_ratio=0, protected=0):
    """Expected output and consumed inputs, with the live rounding rules."""
    from math import ceil, comb
    if workshop_ratio:
        made = workshop_units(workers * units, inputs, workshop_ratio, protected, maximum - stock)
        return made, ceil(made * workshop_ratio)
    slots = active_slots(workers, inputs, input_units)
    chance = min(1, max(0, chance * max(0, 1 - stock / maximum)))
    outcomes = [(k, comb(slots, k) * chance ** k * (1 - chance) ** (slots - k))
                for k in range(slots + 1)]
    return (sum(prob * output_units(k, units) for k, prob in outcomes),
            sum(prob * k * input_units for k, prob in outcomes if output_units(k, units) > 0))
