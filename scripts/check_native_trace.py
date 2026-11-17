"""Verify native compressed causal evidence through the existing game reader."""
import json
from pathlib import Path
from run_trace import verify
from trace_codec import iter_records


def check(records_path):
    records_path = Path(records_path)
    trace_path = Path(str(records_path) + '.ctr')
    result = verify(trace_path)
    plain = [json.loads(line) for line in records_path.read_text().splitlines()]
    recorded = []
    for record in iter_records(trace_path):
        row = record.row if record.row is not None else json.loads(record.payload)
        if row.get('kind') == 'native_phase_record':
            recorded.append(row['inputs'])
    if recorded != plain:
        raise AssertionError('Compressed native records differ from the diagnostic stream')
    return result
