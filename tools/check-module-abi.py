#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check that kernel modules belong to one kernel build (review 20 Nov 2026).

usage: check-module-abi.py --vermagic '<string>' --symvers <vmlinux.symvers|Module.symvers> [--symvers ...] <module.ko>...

For every module: modinfo vermagic must equal --vermagic; every import in __versions (MODVERSIONS) must be exported with
the SAME CRC by the kernel (--symvers files) or by another module given on the command line (its __crc_<sym> symbols);
every name in depends= must be one of the given modules. A module without __versions is refused when --vermagic says
modversions. Pure Python (ELF64 little-endian), no binutils needed. Prints one line per problem, then
MODULE_ABI PASS|FAIL <n modules> <n imports checked>; exit status 0 only on PASS.
"""
import argparse
import os
import struct
import sys


def sections(data):
    if data[:4] != b'\x7fELF' or data[4] != 2 or data[5] != 1:
        raise ValueError('not an ELF64 little-endian file')
    shoff, = struct.unpack_from('<Q', data, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 0x3a)
    hdrs = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * shentsize) for i in range(shnum)]
    names_off = hdrs[shstrndx][4]
    out = {}
    for i, h in enumerate(hdrs):
        name = data[names_off + h[0]:data.index(b'\0', names_off + h[0])].decode()
        out.setdefault(name, (i, h))
    return out, hdrs


def modinfo(data, secs):
    if '.modinfo' not in secs:
        return {}
    h = secs['.modinfo'][1]
    info = {}
    for item in data[h[4]:h[4] + h[5]].split(b'\0'):
        if b'=' in item:
            k, v = item.split(b'=', 1)
            info.setdefault(k.decode(), v.decode(errors='replace'))
    return info


def versions(data, secs):
    if '__versions' not in secs:
        return None
    h = secs['__versions'][1]
    blob = data[h[4]:h[4] + h[5]]
    out = {}
    for i in range(0, len(blob) - 63, 64):   # struct modversion_info { unsigned long crc; char name[56]; }
        crc, = struct.unpack_from('<Q', blob, i)
        out[blob[i + 8:i + 64].split(b'\0')[0].decode()] = crc & 0xffffffff
    return out


def exported_crcs(data, secs, hdrs):
    """__crc_<sym> symbols: value = offset of the 32-bit CRC inside its section (relocatable .ko)."""
    if '.symtab' not in secs:
        return {}
    sh = secs['.symtab'][1]
    strtab = hdrs[sh[6]]
    out = {}
    for off in range(sh[4], sh[4] + sh[5], 24):
        st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from('<IBBHQQ', data, off)
        name = data[strtab[4] + st_name:data.index(b'\0', strtab[4] + st_name)]
        if not name.startswith(b'__crc_') or st_shndx == 0 or st_shndx >= len(hdrs):
            continue
        sec = hdrs[st_shndx]
        out[name[6:].decode()], = struct.unpack_from('<I', data, sec[4] + st_value)
    return out


def load_symvers(path):
    out = {}
    with open(path) as f:
        for line in f:
            p = line.split('\t')
            if len(p) >= 2 and p[0].startswith('0x'):
                out.setdefault(p[1], int(p[0], 16))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--vermagic', required=True)
    ap.add_argument('--symvers', action='append', default=[])
    ap.add_argument('modules', nargs='+')
    a = ap.parse_args()
    kernel = {}
    for s in a.symvers:
        kernel.update({k: v for k, v in load_symvers(s).items() if k not in kernel})
    mods = {}
    for path in a.modules:
        data = open(path, 'rb').read()
        secs, hdrs = sections(data)
        mods[path] = (modinfo(data, secs), versions(data, secs), exported_crcs(data, secs, hdrs))
    names = {(i.get('name') or os.path.basename(p)[:-3]).replace('-', '_') for p, (i, _, _) in mods.items()}
    from_set = {}
    for p, (_, _, exp) in mods.items():
        for k, v in exp.items():
            from_set.setdefault(k, (v, os.path.basename(p)))
    bad = checked = 0
    for p, (info, vers, _) in mods.items():
        n = os.path.basename(p)
        if info.get('vermagic') != a.vermagic:
            print(f'VERMAGIC {n}: {info.get("vermagic")!r}'); bad += 1
        for d in [x for x in info.get('depends', '').split(',') if x]:
            if d.replace('-', '_') not in names:
                print(f'DEPENDS {n}: needs {d}, not in this module set'); bad += 1
        if vers is None:
            if ' modversions ' in a.vermagic:
                print(f'NO_VERSIONS {n}: no __versions section'); bad += 1
            continue
        for sym, crc in vers.items():
            checked += 1
            # a module of the set replaces the in-tree build of the same module, so its exports win over Module.symvers
            if sym in from_set:
                if from_set[sym][0] != crc:
                    print(f'CRC {n}: {sym} import {crc:08x} {from_set[sym][1]} {from_set[sym][0]:08x}'); bad += 1
            elif sym in kernel:
                if kernel[sym] != crc:
                    print(f'CRC {n}: {sym} import {crc:08x} kernel {kernel[sym]:08x}'); bad += 1
            else:
                print(f'UNRESOLVED {n}: {sym}'); bad += 1
    print('MODULE_ABI', 'PASS' if not bad else 'FAIL', len(mods), checked)
    return 0 if not bad else 1


if __name__ == '__main__':
    sys.exit(main())
