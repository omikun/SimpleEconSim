"""Run the pre-conversion scalar policies without adding helper-call overhead."""
import ast
from contextlib import contextmanager
from functools import lru_cache
import importlib
import subprocess

REVISION = '4d14ceb'


@lru_cache(maxsize=1)
def originals():
    functions = []
    for module_name, path, name in (
            ('labor_choice', 'micro/labor_choice.py', 'evaluate_offer'),
            ('economy.labor_mobility', 'economy/labor_mobility.py', 'independent_return')):
        module = importlib.import_module(module_name)
        source = subprocess.check_output(['git', 'show', REVISION + ':' + path], text=True)
        node = next(n for n in ast.parse(source).body if isinstance(n, ast.FunctionDef) and n.name == name)
        scope = dict(vars(module))
        exec(compile(ast.Module(body=[node], type_ignores=[]), str(path), 'exec'), scope)
        functions.append((module, name, scope[name]))
    return tuple(functions)


@contextmanager
def scalar_policies():
    saved = []
    try:
        for module, name, function in originals():
            saved.append((module, name, getattr(module, name)))
            setattr(module, name, function)
        yield
    finally:
        for module, name, function in reversed(saved): setattr(module, name, function)
