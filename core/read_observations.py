"""Short-lived observations with explicit economic input lifetimes.

Full read stages freeze every input. Financing stages may move money while
physical facts stay fixed; each nested assessment gets fresh wallet observations.
Inventory, roster, rights, work or price writers end both kinds of observation.
Context-local storage keeps these caches outside saved game objects.
"""
from contextlib import contextmanager
from contextvars import ContextVar
from functools import wraps
from native_acceleration import backend

_current = ContextVar('economic_read_observations', default=None)


class _Window:
    __slots__ = ('physical', 'financial')

    def __init__(self, physical, financial):
        self.physical = physical
        self.financial = financial


def observing():
    return _current.get() is not None


@contextmanager
def read_scope():
    previous = _current.get()
    if previous is not None and previous.financial is not None:
        yield
        return
    token = _current.set(_Window(previous.physical if previous else {}, {}))
    try:
        yield
    finally:
        _current.reset(token)


@contextmanager
def physical_scope():
    """Share physical facts while cash/debt may change; wallets stay live."""
    if _current.get() is not None:
        yield
        return
    token = _current.set(_Window({}, None))
    try:
        yield
    finally:
        _current.reset(token)


def fixed_physical_state(function):
    """A stage that keeps people, inventories, rights, work and prices fixed."""
    @wraps(function)
    def read(*args, **kwargs):
        with physical_scope():
            return function(*args, **kwargs)
    return read


def read_only(function):
    """Declare a stage whose economic inputs stay fixed until it returns."""
    @wraps(function)
    def read(*args, **kwargs):
        with read_scope():
            return function(*args, **kwargs)
    return read


def observed(function):
    """Reuse a physical query while its physical inputs remain fixed."""
    return _observed(function, financial=False)


def financial_observed(function):
    """Reuse a wallet-sensitive query only inside a full read-only stage."""
    return _observed(function, financial=True)


def _observed(function, *, financial):
    """Reuse a pure query only inside a stage that freezes its inputs.

    Arguments must be hashable (game actors and regions have identity hashes).
    Unhashable test/compatibility objects fall back to uncached evaluation.
    Callers must treat the query's returned collections as read-only.
    """
    native = backend()
    if native is not None:
        return wraps(function)(native.observer(_current, function, financial))
    @wraps(function)
    def read(*args, **kwargs):
        window = _current.get()
        if window is None:
            return function(*args, **kwargs)
        cache = window.financial if financial else window.physical
        if cache is None:
            return function(*args, **kwargs)
        key = function, args, tuple(kwargs.items())
        try:
            return cache[key]
        except KeyError:
            value = function(*args, **kwargs)
            cache[key] = value
            return value
        except TypeError:
            return function(*args, **kwargs)
    return read
