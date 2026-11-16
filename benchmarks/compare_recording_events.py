"""Compare every logical event in two fixed benchmark recording prefixes.

Digest chains and checkpoints are verified independently before comparing the
decoded events. Only declared recording, treaty, construction and intent
identities and checkpoint hashes are normalized. Causal sequence suffixes and
all decision evidence stay exact.
"""
import argparse
import hashlib
import itertools
import json
from pathlib import Path
import re
import tempfile

from run_trace import verify
from trace_codec import iter_records
from trace_packing import canonical


def prefix(report, destination):
    recording = report['recording']
    remaining = recording['bytes']
    with Path(recording['path']).open('rb') as source, destination.open('wb') as output:
        while remaining:
            chunk = source.read(min(1024 * 1024, remaining))
            if not chunk:
                raise ValueError('Recording is shorter than its declared boundary')
            output.write(chunk)
            remaining -= len(chunk)
    result = verify(destination)
    if (result['event_records'] != recording['events']
            or result['rows'] != recording['expanded_events']
            or result['sha256'] != recording['digest']):
        raise ValueError('Recording differs from its benchmark report')
    return result


class Identities:
    def __init__(self):
        self.run_id = None
        self.treaties = {}
        self.operations = {}

    def normalize(self, row):
        row = dict(row)
        if row.get('record_class') == 'metadata':
            self.run_id = row['run_id']
        if self.run_id is None:
            raise ValueError('Recording metadata must precede events')
        if row.get('kind') == 'turn_checkpoint':
            row.pop('sha256_before')  # Already checked against this file's chain.
        if row.get('kind') == 'diplomacy_treaty_signed':
            inputs = row['inputs']
            self.treaties[inputs['treaty_id']] = 'treaty:' + canonical([
                inputs['parties'], inputs['treaty_type'], inputs['signed_turn']])
        if row.get('kind') == 'construction_funding_plan':
            identity = row['operation_id']
            replacement = 'construction:' + str(row['sequence'])
            self.operations[identity] = replacement
            self.operations['proj_' + identity] = 'project:' + str(row['sequence'])
        if (row.get('kind') == 'intent_execution'
                and row.get('operation_id') not in self.operations):
            self.operations[row['operation_id']] = 'intent:' + str(row['sequence'])
        text = canonical(row)
        escaped = json.dumps(self.run_id)[1:-1]
        text = text.replace(escaped + ':', 'recorded-run:').replace(
            '"' + escaped + '"', '"recorded-run"')
        for identity, replacement in (self.treaties | self.operations).items():
            if identity not in text:
                continue
            # Rename only whole references to an identity declared in this run.
            text = re.sub(r'(?<![A-Za-z0-9_])' + re.escape(identity) +
                          r'(?![A-Za-z0-9_])',
                          lambda match: json.dumps(replacement)[1:-1], text)
        return text


def compare(left, right):
    reports = [json.loads((path / 'report.json').read_text()) for path in (left, right)]
    with tempfile.TemporaryDirectory(prefix='recorded-event-proof-') as directory:
        paths = [Path(directory) / name for name in ('left.ctr', 'right.ctr')]
        verified = [prefix(report, path) for report, path in zip(reports, paths)]
        identities = [Identities(), Identities()]
        digest = hashlib.sha256()
        count = 0
        for index, pair in enumerate(itertools.zip_longest(*(iter_records(p) for p in paths))):
            if any(record is None for record in pair):
                raise ValueError('Logical event count differs')
            rows = [record.row if record.row is not None else json.loads(record.payload)
                    for record in pair]
            normalized = [identity.normalize(row) for identity, row in zip(identities, rows)]
            if normalized[0] != normalized[1]:
                raise ValueError(f'Event differs at {index}: {rows[0].get("kind")}: '
                                 + repr(normalized)[:3000])
            digest.update(normalized[0].encode())
            digest.update(b'\n')
            count += 1
    return dict(equal=True, logical_events=count, sha256=digest.hexdigest(),
                verified=verified, declared_treaties=[i.treaties for i in identities],
                declared_operations=[i.operations for i in identities],
                rule=__doc__)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('left', type=Path)
    parser.add_argument('right', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = compare(args.left, args.right)
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
