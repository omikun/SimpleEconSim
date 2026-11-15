"""Short-lived observations for explicitly read-only planning stages.

Never wrap a stage that changes cash, inventory, people, rights or prices.
Nested readers share observations; leaving the outer stage discards everything.
Context-local storage avoids putting disposable caches in saved game objects.
"""
from contextlib import contextmanager
from contextvars import ContextVar
from functools import wraps

_current = ContextVar('economic_read_observations', default=None)


def observing():
    return _current.get() is not None


@contextmanager
def read_scope():
    if _current.get() is not None:
        yield
        return
    token = _current.set({})
    try:
        yield
    finally:
        _current.reset(token)


def read_only(function):
    """Declare a stage whose economic inputs stay fixed until it returns."""
    @wraps(function)
    def read(*args, **kwargs):
        with read_scope():
            return function(*args, **kwargs)
    return read


def observed(function):
    """Reuse a pure query only inside a declared read-only stage.

    Arguments must be hashable (game actors and regions have identity hashes).
    Unhashable test/compatibility objects fall back to uncached evaluation.
    Callers must treat the query's returned collections as read-only.
    """
    @wraps(function)
    def read(*args, **kwargs):
        cache = _current.get()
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
