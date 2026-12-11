"""Shared fixtures of the kit-tool host tests (review of 11 Dec 2026, work plan steps 1-3). No USB, no phone.

  build_gpt(layout, disk_sectors)   a primary AND a backup partition table with valid checksums for a mini eMMC
  mini_model(layout, disk_sectors)  the model table (RomModelLayoutV1 format) that describes exactly that layout
  make_phone(path, serial=, guid_seed=, disk_sectors=, layout=)
                                    a fake phone: a virtual eMMC file plus the identity record a transport would read
                                    from it. Other serials, other GUIDs, another size or a moved partition give the
                                    second and third phone the refusal tests need
  identity(serial)                  the record of a phone with that (made-up) eMMC serial
  writes(dev)                       how many programs reached a device: "refused" is asserted as "zero writes"
Serials in tests are made up (a61e0001, a61e0002, ...; A6LTEST0001 for adb rows). Geometry of the mini eMMC: 128 entry
slots in sectors 2..33, usable area 34..disk-34, backup entries at disk-33, backup header in the last sector; the
layout module's tail region (the last 44 sectors) therefore starts with 10 usable sectors, as on the phone, where they
are the `grow` partition.
"""
import random
import struct
import uuid
import zlib

SLOTS = 128
ENTRY = 128
PRIMARY_SECTORS = 2048
TAIL_SECTORS = 44
TYPE_RAW = b'T' * 16
SERIAL_A, SERIAL_B, SERIAL_C = 'a61e0001', 'a61e0002', 'a61e0003'


def _crc(data):
    return zlib.crc32(bytes(data)) & 0xffffffff


def build_gpt(layout, disk_sectors, guid_seed=None, backup=True):
    """layout: [(name, start, sectors)] in slot order (None = an empty slot). guid_seed None: the fixed identifiers the
    tests always had; anything else: other disk and partition identifiers (another unit of the same model).
    -> (primary region bytes, tail region bytes). backup=False leaves the tail region empty (a phone without a backup
    table)."""
    r = random.Random(guid_seed) if guid_seed is not None else None
    disk_guid = r.randbytes(16) if r else b'G' * 16
    ents = bytearray(SLOTS * ENTRY)
    for i, row in enumerate(layout):
        if row is None:
            continue
        name, start, sectors = row
        unique = r.randbytes(16) if r else bytes([i + 1]) * 16
        ents[i * ENTRY:(i + 1) * ENTRY] = (struct.pack('<16s16sQQQ', TYPE_RAW, unique, start, start + sectors - 1, 0)
                                           + name.encode('utf-16-le').ljust(72, b'\0'))
    ecrc = _crc(ents)

    def header(my_lba, other_lba, entries_lba):
        h = bytearray(struct.pack('<8sIII4sQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, b'\0' * 4, my_lba, other_lba, 34,
                                  disk_sectors - 34, disk_guid, entries_lba, SLOTS, ENTRY, ecrc))
        struct.pack_into('<I', h, 16, _crc(h))
        return bytes(h)

    primary = bytearray(PRIMARY_SECTORS * 512)
    primary[512:512 + 92] = header(1, disk_sectors - 1, 2)
    primary[1024:1024 + len(ents)] = ents
    tail = bytearray(TAIL_SECTORS * 512)
    if backup:
        offset = (TAIL_SECTORS - 33) * 512             # backup entries start at sector disk-33
        tail[offset:offset + len(ents)] = ents
        tail[-512:-512 + 92] = header(disk_sectors - 1, 1, disk_sectors - 33)
    return bytes(primary), bytes(tail)


def mini_model(layout, disk_sectors, name='MINI-TEST'):
    """The model table for exactly this layout (what layouts/hlte730t-125074145280.json is for the real phone)."""
    return {'model': name, 'storage': 'mini eMMC of the host tests', 'sector_bytes': 512, 'disk_bytes': disk_sectors * 512,
            'entry_slots': SLOTS, 'entry_bytes': ENTRY, 'first_usable_lba': 34, 'last_usable_lba': disk_sectors - 34,
            'primary_entries_lba': 2, 'backup_entries_lba': disk_sectors - 33,
            'partitions': [{'slot': i, 'name': row[0], 'start': row[1], 'sectors': row[2],
                            'type_guid': str(uuid.UUID(bytes_le=TYPE_RAW))}
                           for i, row in enumerate(layout) if row is not None]}


def identity(serial=SERIAL_A):
    import RomIdentityV1 as I
    return I.record('file-device', emmc=serial)


def make_phone(path, serial=SERIAL_A, guid_seed=None, disk_sectors=None, layout=None, content_seed=1, zero=('misc',),
               backup=True):
    """Write the virtual eMMC of a fake phone to `path`: both partition tables, every partition of `layout` filled from
    content_seed (the ones in `zero` with zeroes). -> {'path', 'serial', 'identity', 'layout', 'disk_sectors', 'kit'}
    where kit = {'primary', 'tail'}: this phone's own table regions, as a kit made from THIS phone would expect them."""
    primary, tail = build_gpt(layout, disk_sectors, guid_seed=guid_seed, backup=backup)
    r = random.Random(content_seed)
    tail_start = disk_sectors - TAIL_SECTORS
    with open(path, 'wb') as f:
        f.truncate(disk_sectors * 512)
        f.write(primary)
        for row in layout:
            if row is None or row[1] + row[2] > tail_start:       # nothing is written into the tail region
                continue
            f.seek(row[1] * 512)
            f.write(bytes(row[2] * 512) if row[0] in zero else r.randbytes(row[2] * 512))
        f.seek(tail_start * 512)
        f.write(tail)
    return {'path': path, 'serial': serial, 'identity': identity(serial), 'layout': list(layout),
            'disk_sectors': disk_sectors, 'kit': {'primary': primary, 'tail': tail}}


def writes(dev):
    """Programs that reached the device. FileDevice counts them (writes, written_bytes); AdbRecoveryDevice counts the
    chunks it sent; an older FileDevice (frozen kit base) only has its log."""
    logged = len([x for x in getattr(dev, 'log', []) if x[0] == 'program'])
    return max(logged, getattr(dev, 'writes', 0), 1 if getattr(dev, 'written_bytes', 0) else 0)
