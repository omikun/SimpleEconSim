"""One causal-record shape, with an optional native construction boundary."""
from functools import lru_cache
from native_acceleration import kernels


@lru_cache(maxsize=1)
def _keys():
    return ('schema_version', 'run_id', 'branch_id', 'event_id', 'sequence', 'turn',
            'epoch', 'phase', 'kind', 'record_class', 'confidence', 'subject',
            'metric_id', 'value_before', 'value_after', 'delta', 'unit', 'inputs',
            'formula_id', 'constraints', 'cause_event_ids', 'exact', 'unknown')


def python_row(schema, run_id, branch_id, sequence, clock, phase, kind, record_class,
               subject, metric_id, before, after, unit, inputs, formula_id,
               constraints, cause_event_ids, extra):
    row = {'schema_version': schema, 'run_id': run_id, 'branch_id': branch_id,
           'event_id': (f'{run_id}:{sequence}' if branch_id == 'main'
                        else f'{run_id}:{branch_id}:{sequence}'),
           'sequence': sequence, 'turn': clock.get('turn', 0), 'epoch': clock.get('epoch', 0),
           'phase': phase or clock.get('phase', 'unknown'), 'kind': kind,
           'record_class': record_class,
           'confidence': 'exact' if record_class in ('calculation', 'transfer', 'outcome') else 'unknown'}
    if subject is not None:
        row['subject'] = subject
    if metric_id is not None:
        row['metric_id'] = metric_id
    if before is not None:
        row['value_before'] = before
    if after is not None:
        row['value_after'] = after
    if isinstance(before, (int, float)) and isinstance(after, (int, float)):
        row['delta'] = after - before
    if unit is not None:
        row['unit'] = unit
    if inputs is not None:
        row['inputs'] = inputs
    if formula_id is not None:
        row['formula_id'] = formula_id
    if constraints is not None:
        row['constraints'] = constraints
    if cause_event_ids is not None:
        row['cause_event_ids'] = cause_event_ids
    row.update(extra)
    return row


def _builder():
    native = kernels()
    return native.make_trace_row_builder(_keys(), python_row) if native is not None else python_row


# Bind once: an extra Python wrapper and repeated loader/schema calls erased
# most of the native construction benefit in the matched boundary benchmark.
build_row = _builder()
