"""A6L model partition table and the checks of the phone's two table copies (review of 11 Dec 2026, work plan step 3).
Pure data + checks: no USB, no adb, no phone.

The table of the model is DATA: layouts/hlte730t-125074145280.json lists all 59 partitions of an HLTE730T with the
125,074,145,280-byte eMMC (slot, name, first sector, length, partition type identifier), taken from the one table read
so far (the spare, 14 Sep 2026). It holds nothing that is unique to a phone: no disk identifier, no per-partition
identifiers.

check_tables(primary, tail) is applied IN ADDITION to the byte-for-byte comparison with the kit's expected-primary.bin
and expected-tail.bin (RomFlashEngineV1.check_disk_identity) and to RomFlashLayoutV1.check_layout_against_gpt (the 15
partitions the tools use). It never replaces them. It refuses, before any write:
  1. tables that are not self-consistent: a header or entry checksum that is wrong in either copy, copies that do not
     describe the same entries, a backup that does not sit in the last sector of the model's disk (another disk size),
     entries outside the usable area, overlapping or with a repeated name;
  2. a table that is not the model's: any of the 59 partitions missing, moved, resized, in another slot or of another
     type, any extra partition, another number of entry slots;
  3. a model file that disagrees with the layout module (RomFlashLayoutV1.PARTITIONS, DISK_BYTES, GPT_TAIL).
All geometry of the layout module is read at call time (the mini-eMMC tests scale it down and replace MODEL).
"""
import json
import struct
import uuid
import zlib
from pathlib import Path

import RomFlashLayoutV1 as L

MODEL_FILE = Path(__file__).resolve().parent / 'layouts' / 'hlte730t-125074145280.json'
MODEL_KEYS = ('model', 'sector_bytes', 'disk_bytes', 'entry_slots', 'entry_bytes', 'first_usable_lba', 'last_usable_lba',
              'primary_entries_lba', 'backup_entries_lba', 'partitions')
PARTITION_KEYS = ('slot', 'name', 'start', 'sectors', 'type_guid')
MODEL = None          # loaded from MODEL_FILE at first use; the mini-eMMC tests put their own table here


def guid_text(raw):
    """16 bytes as stored in a table entry -> the usual text form."""
    return str(uuid.UUID(bytes_le=bytes(raw)))


def validate_model(m, where='model table'):
    """Shape and inner consistency of a model table (the data file or a test's own). Raises ValueError."""
    if not isinstance(m, dict) or any(k not in m for k in MODEL_KEYS):
        raise ValueError('%s: not a model table (keys %s)' % (where, ', '.join(MODEL_KEYS)))
    for k in MODEL_KEYS[1:-1]:
        if type(m[k]) is not int or m[k] <= 0:
            raise ValueError('%s: %s is not a positive whole number' % (where, k))
    parts = m['partitions']
    if not isinstance(parts, list) or not parts or len(parts) > m['entry_slots']:
        raise ValueError('%s: no partitions, or more partitions than entry slots' % where)
    for p in parts:
        if not isinstance(p, dict) or set(p) != set(PARTITION_KEYS):
            raise ValueError('%s: a partition needs exactly %s' % (where, ', '.join(PARTITION_KEYS)))
        if (type(p['slot']) is not int or type(p['start']) is not int or type(p['sectors']) is not int
                or not isinstance(p['name'], str) or not p['name'] or not isinstance(p['type_guid'], str)):
            raise ValueError('%s: partition %r has a field of the wrong kind' % (where, p.get('name')))
        if str(uuid.UUID(p['type_guid'])) != p['type_guid']:
            raise ValueError('%s: partition %s: type identifier is not in the usual lower-case form' % (where, p['name']))
        if not 0 <= p['slot'] < m['entry_slots'] or p['sectors'] <= 0:
            raise ValueError('%s: partition %s: slot or length out of range' % (where, p['name']))
        if p['start'] < m['first_usable_lba'] or p['start'] + p['sectors'] - 1 > m['last_usable_lba']:
            raise ValueError('%s: partition %s lies outside the usable area' % (where, p['name']))
    if len({p['name'] for p in parts}) != len(parts) or len({p['slot'] for p in parts}) != len(parts):
        raise ValueError('%s: a partition name or slot is listed twice' % where)
    end = 0
    for p in sorted(parts, key=lambda x: x['start']):
        if p['start'] < end:
            raise ValueError('%s: partition %s overlaps the one before it' % (where, p['name']))
        end = p['start'] + p['sectors']
    return m


def load_model(path=None):
    path = Path(path or MODEL_FILE)
    try:
        m = json.loads(path.read_text())
    except OSError as e:
        raise ValueError('model partition table file is missing or unreadable: %s (%s)' % (path, e.strerror))
    except ValueError as e:
        raise ValueError('model partition table file is not valid JSON: %s (%s)' % (path, e))
    return validate_model(m, path.name)


def model():
    global MODEL
    if MODEL is None:
        MODEL = load_model()
    return MODEL


def check_model_against_layout(m=None):
    """The model table and the layout module must describe the same disk: same sector and disk size, every partition
    of RomFlashLayoutV1.PARTITIONS in the model at the same place, the tail region ending at the end of the disk and
    holding the backup entries. Raises ValueError."""
    m = validate_model(m or model())
    if m['sector_bytes'] != L.SECTOR or m['disk_bytes'] != L.DISK_BYTES:
        raise ValueError('model table is for another disk than the layout module (%d bytes, sector %d; layout %d, %d)'
                         % (m['disk_bytes'], m['sector_bytes'], L.DISK_BYTES, L.SECTOR))
    by_name = {p['name']: (p['start'], p['sectors']) for p in m['partitions']}
    for name, geometry in L.PARTITIONS.items():
        if by_name.get(name) != tuple(geometry):
            raise ValueError('model table and layout module differ for %s: %s != %s' % (name, by_name.get(name), tuple(geometry)))
    disk_sectors = L.DISK_BYTES // L.SECTOR
    if L.DISK_BYTES % L.SECTOR or sum(L.GPT_TAIL) != disk_sectors or L.GPT_PRIMARY[0] != 0:
        raise ValueError('layout module: the table regions do not start at sector 0 and end at the end of the disk')
    entry_sectors = -(-m['entry_slots'] * m['entry_bytes'] // L.SECTOR)
    if m['primary_entries_lba'] < 2 or m['primary_entries_lba'] + entry_sectors > sum(L.GPT_PRIMARY):
        raise ValueError('model table: the primary entries are not inside the primary table region')
    if (m['backup_entries_lba'] < L.GPT_TAIL[0] or m['backup_entries_lba'] <= m['last_usable_lba']
            or m['backup_entries_lba'] + entry_sectors > disk_sectors - 1):
        raise ValueError('model table: the backup entries are not inside the tail region')
    return True


def _header(sector, where):
    if len(sector) != L.SECTOR or sector[:8] != b'EFI PART':
        raise ValueError('no partition table header in the %s copy' % where)
    revision, size, crc = struct.unpack_from('<III', sector, 8)
    if revision != 0x00010000 or not 92 <= size <= L.SECTOR:
        raise ValueError('%s table header: unknown revision or size' % where)
    h = bytearray(sector[:size])
    h[16:20] = bytes(4)
    if zlib.crc32(bytes(h)) & 0xffffffff != crc:
        raise ValueError('%s table header checksum is wrong' % where)
    my_lba, other_lba, first_usable, last_usable = struct.unpack_from('<QQQQ', sector, 24)
    entries_lba, count, entry_bytes, entries_crc = struct.unpack_from('<QIII', sector, 72)
    return {'my_lba': my_lba, 'other_lba': other_lba, 'first_usable': first_usable, 'last_usable': last_usable,
            'disk_guid': bytes(sector[56:72]), 'entries_lba': entries_lba, 'count': count, 'entry_bytes': entry_bytes,
            'entries_crc': entries_crc}


def check_self_consistency(primary, tail):
    """primary = the bytes of RomFlashLayoutV1.GPT_PRIMARY, tail = the bytes of GPT_TAIL, as read from the phone.
    -> {'header': the primary header fields, 'entries': [{'slot','name','start','sectors','type_guid'}]} (used slots).
    Raises ValueError unless both copies are valid and describe the same table at the end of the layout's disk."""
    if len(primary) != L.GPT_PRIMARY[1] * L.SECTOR or len(tail) != L.GPT_TAIL[1] * L.SECTOR:
        raise ValueError('partition table regions have the wrong length')
    disk_sectors = L.DISK_BYTES // L.SECTOR
    if L.DISK_BYTES % L.SECTOR or sum(L.GPT_TAIL) != disk_sectors:
        raise ValueError('layout module: the tail region does not end at the end of the disk')
    p = _header(primary[L.SECTOR:2 * L.SECTOR], 'primary')
    if p['my_lba'] != 1:
        raise ValueError('primary table header does not sit in sector 1')
    if p['other_lba'] != disk_sectors - 1:
        raise ValueError('the phone\'s table puts its backup in sector %d, the model\'s disk ends at sector %d: another '
                         'disk size than %d bytes' % (p['other_lba'], disk_sectors - 1, L.DISK_BYTES))
    b = _header(tail[-L.SECTOR:], 'backup')
    if b['my_lba'] != disk_sectors - 1 or b['other_lba'] != 1:
        raise ValueError('backup table header does not sit in the last sector, or does not point at sector 1')
    for k, text in (('first_usable', 'usable area'), ('last_usable', 'usable area'), ('disk_guid', 'disk identifier'),
                    ('count', 'number of entry slots'), ('entry_bytes', 'entry size'), ('entries_crc', 'entries checksum')):
        if p[k] != b[k]:
            raise ValueError('primary and backup table differ: ' + text)
    if p['entry_bytes'] != 128 or not 0 < p['count'] <= 1024:
        raise ValueError('table has an unexpected entry size or number of entry slots')
    size = p['count'] * p['entry_bytes']
    start = p['entries_lba'] * L.SECTOR
    if p['entries_lba'] < 2 or start + size > len(primary) or p['first_usable'] * L.SECTOR < start + size:
        raise ValueError('primary table entries are not inside the primary table region, before the usable area')
    offset = (b['entries_lba'] - L.GPT_TAIL[0]) * L.SECTOR
    if b['entries_lba'] <= p['last_usable'] or offset < 0 or offset + size > len(tail) - L.SECTOR:
        raise ValueError('backup table entries are not inside the tail region, after the usable area')
    if not p['first_usable'] <= p['last_usable'] < disk_sectors - 1:
        raise ValueError('table has an impossible usable area')
    table, copy = primary[start:start + size], tail[offset:offset + size]
    if zlib.crc32(table) & 0xffffffff != p['entries_crc']:
        raise ValueError('primary table entries checksum is wrong')
    if zlib.crc32(copy) & 0xffffffff != b['entries_crc']:
        raise ValueError('backup table entries checksum is wrong')
    if table != copy:
        raise ValueError('primary and backup table do not hold the same entries')
    entries, n = [], p['entry_bytes']
    for slot in range(p['count']):
        e = table[slot * n:(slot + 1) * n]
        if e[:16] == bytes(16):
            if e != bytes(n):
                raise ValueError('unused table slot %d is not empty' % slot)
            continue
        first, last = struct.unpack_from('<QQ', e, 32)
        try:
            name = e[56:128].decode('utf-16-le').rstrip('\0')
        except UnicodeDecodeError:
            raise ValueError('table slot %d has an unreadable name' % slot)
        if not name or first > last or first < p['first_usable'] or last > p['last_usable']:
            raise ValueError('table slot %d (%s) is empty-named or lies outside the usable area' % (slot, name))
        entries.append({'slot': slot, 'name': name, 'start': first, 'sectors': last - first + 1, 'type_guid': guid_text(e[:16])})
    if len({e['name'] for e in entries}) != len(entries):
        raise ValueError('a partition name appears twice in the table')
    end = 0
    for e in sorted(entries, key=lambda x: x['start']):
        if e['start'] < end:
            raise ValueError('partition %s overlaps the one before it' % e['name'])
        end = e['start'] + e['sectors']
    header = dict(p, backup_entries_lba=b['entries_lba'])
    del header['disk_guid']
    return {'header': header, 'entries': entries}


def check_against_model(table, m=None):
    """table = check_self_consistency() result. Every partition of the model must be in the phone's table in the same
    slot, at the same place, with the same length and type, and the phone's table must hold nothing else."""
    m = validate_model(m or model())
    h = table['header']
    for field, key in (('count', 'entry_slots'), ('entry_bytes', 'entry_bytes'), ('first_usable', 'first_usable_lba'),
                       ('last_usable', 'last_usable_lba'), ('entries_lba', 'primary_entries_lba'),
                       ('backup_entries_lba', 'backup_entries_lba')):
        if h[field] != m[key]:
            raise ValueError('partition table is not the %s model table: %s is %d, the model has %d'
                             % (m['model'], key, h[field], m[key]))
    want = {p['name']: p for p in m['partitions']}
    have = {e['name']: e for e in table['entries']}
    problems = ['missing: ' + n for n in want if n not in have]
    problems += ['extra: %s (%d+%d)' % (n, have[n]['start'], have[n]['sectors']) for n in have if n not in want]
    for n in want:
        if n not in have:
            continue
        w, g = want[n], have[n]
        if (g['start'], g['sectors']) != (w['start'], w['sectors']):
            problems.append('moved or resized: %s (%d+%d, the model has %d+%d)' % (n, g['start'], g['sectors'], w['start'], w['sectors']))
        elif g['slot'] != w['slot']:
            problems.append('other slot: %s (slot %d, the model has %d)' % (n, g['slot'], w['slot']))
        elif g['type_guid'] != w['type_guid']:
            problems.append('other type: %s' % n)
    if problems:
        raise ValueError('partition table is not the %s model table (%d partitions expected, %d found): %s%s'
                         % (m['model'], len(want), len(have), '; '.join(problems[:6]),
                            '; and %d more' % (len(problems) - 6) if len(problems) > 6 else ''))
    return True


def check_tables(primary, tail):
    """All of step 3 on the two table regions read from a phone (or kept in a kit). Raises ValueError; otherwise
    -> a small summary for the report."""
    m = model()
    check_model_against_layout(m)
    table = check_self_consistency(primary, tail)
    check_against_model(table, m)
    return {'model': m['model'], 'disk_bytes': m['disk_bytes'], 'partitions': len(table['entries']),
            'entry_slots': table['header']['count'], 'self_consistent': True, 'matches_model': True}
