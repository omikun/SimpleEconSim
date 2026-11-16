"""Immutable JSON event capture and self-contained version-3 event packets.

Serialization validates and captures mutable caller inputs once. Shared census
inputs retain column packing. The optional native encoder never substitutes
null for non-finite numbers or serializes arbitrary application objects.
"""
from dataclasses import dataclass
from functools import partial
import json
from trace_packing import canonical, freeze

JSON_ROWS = 1024

try:
    import rjson
except ImportError:
    rjson = None


def _unsupported(value):
    raise TypeError(f'Object of type {type(value).__name__} is not JSON serializable')


JSON_ENCODER_NAME = 'pyrjson' if rjson is not None else 'stdlib'
_encode = (partial(rjson.dumps_str, ensure_ascii=True, allow_nan=False,
           passthrough=(rjson.PASSTHROUGH_DATETIME | rjson.PASSTHROUGH_UUID |
                        rjson.PASSTHROUGH_DATACLASS | rjson.PASSTHROUGH_ENUM),
           default=_unsupported) if rjson is not None else None)
_subject_encode = (partial(rjson.dumps_str, ensure_ascii=True, sort_keys=True,
                          separators=(', ', ': ')) if rjson is not None else None)


def subject_json(subject):
    """Match stdlib subject keys exactly; floats and nested values stay there."""
    if (_subject_encode is not None and type(subject) is dict
            and all(type(k) is str and type(v) in (str, int, bool, type(None))
                    for k, v in subject.items())):
        return _subject_encode(subject)
    return json.dumps(subject, sort_keys=True)


def capture_json(row):
    if _encode is not None:
        try:
            return _encode(row)
        except (TypeError, OverflowError, UnicodeError):
            pass  # Preserve older compatible tuples, keys and native scalars.
        except RecursionError as error:
            raise ValueError('Circular or excessively nested JSON data') from error
    try:
        return canonical(freeze(row, [0]))
    except RecursionError as error:
        raise ValueError('Circular or excessively nested JSON data') from error


@dataclass(frozen=True, slots=True)
class EncodedEvent:
    text: str
    snapshot: bool

    @classmethod
    def capture(cls, row):
        return cls(capture_json(row), row.get('kind') == 'metric_snapshot')


def encoded_payload(rows, digest, count):
    """Compose a hashable JSON envelope without decoding captured event JSON."""
    return ('{"count_before":'+str(count)+',"packet":{"covered_observations":0,"rows":['
            + ','.join(row.text for row in rows)
            + '],"version":3},"previous_digest":'+canonical(digest)+'}')


def unpack_json(packet):
    rows = packet.get('rows')
    if (set(packet) != {'version', 'rows', 'covered_observations'}
            or type(packet['version']) is not int or packet['version'] != 3
            or type(packet['covered_observations']) is not int or packet['covered_observations'] != 0
            or not isinstance(rows, list) or not 1 <= len(rows) <= JSON_ROWS
            or not all(isinstance(row, dict) for row in rows)):
        raise ValueError('invalid captured JSON event packet')
    return rows
