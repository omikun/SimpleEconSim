"""Replay identical stored events through alternative immutable capture paths."""
import argparse
import itertools
import json
from pathlib import Path
import tempfile
import time

from trace_codec import CompactTraceWriter, iter_storage_records


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('trace',type=Path)
    p.add_argument('--rows',type=int,default=20000)
    p.add_argument('--output',type=Path,required=True)
    args = p.parse_args()
    rows = [r.row if r.row is not None else json.loads(r.payload)
            for r in itertools.islice(iter_storage_records(args.trace),args.rows)]
    results = []
    with tempfile.TemporaryDirectory(prefix='trace-capture-') as directory:
        for mode, level in (('columns',6),('json',6),('json',1)):
            path = Path(directory)/f'{mode}-{level}.ctr'
            start = time.perf_counter()
            with_close = CompactTraceWriter(path,level=level,version=5,capture_mode=mode)
            try:
                for row in rows: with_close.append(row)
            finally:
                with_close.close()
            seconds = time.perf_counter()-start
            assert [r.row if r.row is not None else json.loads(r.payload)
                    for r in iter_storage_records(path)] == rows
            results.append(dict(capture_mode=mode,level=level,seconds=seconds,bytes=path.stat().st_size,equal=True))
    report = dict(source=str(args.trace),rows=len(rows),results=results)
    args.output.write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report))


if __name__ == '__main__':
    main()
