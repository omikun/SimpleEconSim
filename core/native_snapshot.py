"""Version-one interchange for native world import and semantic round trips."""
import struct
from pathlib import Path


def execution_state(tiles):
    """Preserve decision-sensitive caches omitted by the semantic graph.

    Wealth is cached until regional opening, so its sampling point affects
    province-level donations. Cache entries use public IDs across row reorders.
    """
    actors = sorted((actor for tile in tiles for actor in tile.agents), key=lambda actor: actor.id)
    return dict(version=1, wealth_cache_by_id=[[actor.id, actor._cached_wealth] for actor in actors])


def write_value(stream, value):
    if value is None:
        stream.write(b'n')
    elif type(value) is bool:
        stream.write(b't' if value else b'f')
    elif type(value) is int:
        write_text(stream, b'i', str(value))
    elif type(value) is float:
        stream.write(b'd' + struct.pack('<d', value))
    elif type(value) is str:
        write_text(stream, b's', value)
    elif type(value) in (list, tuple):
        stream.write(b'l' + struct.pack('<I', len(value)))
        for item in value:
            write_value(stream, item)
    elif type(value) is dict:
        stream.write(b'o' + struct.pack('<I', len(value)))
        for key, item in value.items():
            if type(key) is not str:
                raise TypeError('Snapshot envelope keys must be strings')
            write_value(stream, key)
            write_value(stream, item)
    else:
        raise TypeError(f'Unsupported interchange value {type(value)}')


def write_text(stream, tag, value):
    encoded = value.encode('utf-8')
    stream.write(tag + struct.pack('<I', len(encoded)) + encoded)


def write_snapshot(path, envelope):
    with Path(path).open('wb') as stream:
        stream.write(b'COCWORLD' + struct.pack('<I', 1))
        write_value(stream, envelope)


def read_snapshot(path):
    with Path(path).open('rb') as stream:
        if stream.read(12) != b'COCWORLD' + struct.pack('<I', 1):
            raise ValueError('Unsupported native snapshot')
        value = read_value(stream)
        if stream.read(1):
            raise ValueError('Trailing snapshot data')
        return value


def read_value(stream):
    tag = stream.read(1)
    if tag in (b'n', b'f', b't'):
        return {b'n': None, b'f': False, b't': True}[tag]
    if tag == b'd':
        return struct.unpack('<d', stream.read(8))[0]
    if tag in (b'i', b's'):
        size = struct.unpack('<I', stream.read(4))[0]
        value = stream.read(size)
        if len(value) != size:
            raise ValueError('Truncated text')
        return int(value) if tag == b'i' else value.decode('utf-8')
    if tag in (b'l', b'o'):
        size = struct.unpack('<I', stream.read(4))[0]
        if tag == b'l':
            return [read_value(stream) for _ in range(size)]
        return {read_value(stream): read_value(stream) for _ in range(size)}
    raise ValueError(f'Invalid snapshot tag {tag!r}')
