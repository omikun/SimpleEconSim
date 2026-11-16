"""Sparse farm-major work observations; production and learning stay ordered."""
import math
from native_acceleration import kernels


def index_work(region, people, work_rows, *, needs_practice=False):
    native = kernels()
    if native is None or type(region.farms) is not dict:
        return None
    if needs_practice:
        from agent import Agent
        # Skipping zero-work terms is valid for the ordinary finite proficiency
        # rule. Custom actors/readers or malformed practice keep the full scan,
        # including its original error timing and getter behavior.
        if (Agent.__getattribute__ is not object.__getattribute__
                or 'productive_practice' in vars(Agent)):
            return None
        for person in people.values():
            if type(person) is not Agent:
                return None
            practice = getattr(person, 'productive_practice', {})
            if type(practice) is not dict:
                return None
            value = practice.get('food', 0.0)
            if type(value) is int:
                if abs(value) > 1 << 26:
                    return None
            elif type(value) is not float or not math.isfinite(value):
                return None
    return native.index_farm_work(tuple(region.farms), work_rows, people)
