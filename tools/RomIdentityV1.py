"""A6L phone identity for the kit tools (review of 11 Dec 2026, work plan steps 1 and 2). Shared by every entry point:
the coordinators (Run-LaptopRom*-v1.py), the workers (Write-LaptopRom*V1.py), the adb transport and both engines.
Standard library only. Its own device access is `adb devices` (adb_devices) and ONE read-only shell line in the
diagnostic recovery (recovery_emmc_serial).

Why: each entry point compared the phone with a constant in its own way; a generated shell script let an empty serial
through; a keep-data update did not check which phone was in the recovery at all (the recovery's adb serial is the
same on every phone); and captures carried no identity, so a restore, a rollback or a resume could not tell whose
bytes it was about to write. The restore writes the modem calibration partitions.

The rules, in one place:
  1. a serial that is missing, empty or a known placeholder is a refusal (require_serial);
  2. exactly one phone is attached, in every mode: adb rows, EDL and fastboot devices are counted together
     (require_one_phone);
  3. in the diagnostic recovery the phone is identified by the eMMC's own serial number, read from sysfs
     (recovery_emmc_serial). That kernel has NO eMMC device until /sdhci-msm.ko is loaded, so the read comes after the
     transport's preflight has loaded the driver and found the disk. The value is required, and it must equal the
     serial the caller expects (require_expected). The bootloader's serial (adb serial, ro.serialno, fastboot
     serialno) is that same number in hexadecimal: checked on one phone (docs/review-20261211/flashing-tools-generic.md);
  4. every report and manifest carries an identity record (record). Restore, rollback and resume compare the capture's
     record with the connected phone (check_capture) and refuse another phone's capture. A capture without a record
     (made by older tools), and one whose record shares no serial with the connected phone (recovery capture, EDL
     rollback), is used only with the explicit option LEGACY_OPTION naming the serial of the connected phone.
Refusals raise IdentityStop. Messages show serials masked (first 2 and last 2 characters); records keep them whole,
because they are what is compared.
"""
import re
import subprocess

RECORD_VERSION = 1
SERIAL_KEYS = ('emmc_serial', 'chip_serial')     # what names ONE phone: eMMC serial (recovery, Android), chip serial (EDL)
LEGACY_OPTION = '--legacy-capture-serial'
# Linux drivers/mmc/core/mmc.c: MMC_DEV_ATTR(serial, "0x%08x\n", card->cid.serial), next to `name` and `manfid`, which
# the diagnostic recovery's own probes already read from this directory (device/hisense/a6l/diagnostic).
SYSFS_SERIAL = '/sys/class/block/%s/device/serial'
# Values a phone shows when it has NO serial of its own. 'a6l0000000' is the ROM's USB fallback when the bootloader
# passed none; 'hlte730t-probe' is the diagnostic recovery's adb serial (it names the image, never the phone).
PLACEHOLDERS = ('unknown', 'none', 'null', 'n/a', 'undefined', 'serial', 'serialno', 'no serial number',
                '(no serial number)', '0123456789abcdef', '0123456789', '1234567890', '123456789abcdef',
                'a6l0000000', 'hlte730t-probe', 'emulator')


class IdentityStop(Exception):
    pass


def mask(value):
    """First 2 and last 2 characters only (for messages and probe logs)."""
    s = '' if value is None else str(value)
    return s[:2] + '..' + s[-2:] if len(s) > 4 else '(%d characters)' % len(s)


def shape(value):
    """The FORMAT of a value without its content: a leading 0x is kept, hexadecimal digits -> h, other letters -> a,
    anything else -> ?. '0x' + 8 digits reads '0xhhhhhhhh'."""
    s = str(value)
    head, rest = (s[:2], s[2:]) if s[:2] in ('0x', '0X') else ('', s)
    return head + ''.join('h' if c in '0123456789abcdefABCDEF' else 'a' if c.isalnum() else '?' for c in rest)


def require_serial(value, what):
    """-> the serial. Refuses a missing, empty or placeholder value, and one with blanks or control characters."""
    if not isinstance(value, str):
        raise IdentityStop('%s: no serial (nothing was read)' % what)
    if not value.strip():
        raise IdentityStop('%s: the serial is empty' % what)
    if value != value.strip() or any(c.isspace() or not c.isprintable() for c in value):
        raise IdentityStop('%s: the serial holds blanks or control characters' % what)
    low = value.lower()
    digits = low[2:] if low.startswith('0x') else low
    if low in PLACEHOLDERS or len(set(digits)) <= 1 or '?' in low:
        raise IdentityStop('%s: the serial is a placeholder, not a phone\'s own (%s, shape %s)' % (what, mask(value), shape(value)))
    return value


def emmc_serial(value, what):
    """Text of a 32-bit eMMC serial number -> its canonical form, 8 lower-case hexadecimal digits. Accepts what sysfs
    prints ('0x' + 8 digits) and what the bootloader and adb show (the bare digits, possibly without leading
    zeroes). Refuses anything else, zero and all-ones."""
    s = require_serial(value, what)
    m = re.fullmatch(r'(?:0[xX])?([0-9a-fA-F]{1,8})', s)
    if not m:
        raise IdentityStop('%s: not a 32-bit hexadecimal eMMC serial (%s, shape %s)' % (what, mask(s), shape(s)))
    n = int(m.group(1), 16)
    if n in (0, 0xffffffff):
        raise IdentityStop('%s: the eMMC serial is a placeholder (all zeroes or all ones)' % what)
    return '%08x' % n


# ---- who is attached ---------------------------------------------------------------------------------------------------
def parse_adb_devices(text):
    """`adb devices` output -> [(serial, state)] for EVERY row: unauthorized, offline and recovery rows are devices
    too. A row whose serial column is empty gives serial '' (require_one_phone refuses it). No device list at all is
    a refusal: nothing can be said about what is attached."""
    rows, listed = [], False
    for line in text.replace('\r', '').split('\n'):
        if not listed:
            listed = line.strip() == 'List of devices attached'
            continue                         # server start-up lines before the list
        if not line.strip():
            continue
        if '\t' in line:
            serial, state = line.split('\t', 1)
        else:
            cols = line.split()
            serial, state = (cols[0], ' '.join(cols[1:])) if len(cols) > 1 else ('', cols[0])
        rows.append((serial.strip(), (state.split() or [''])[0]))
    if not listed:
        raise IdentityStop('`adb devices` printed no device list: cannot tell what is attached')
    return rows


def adb_devices(adb='/usr/bin/adb', timeout=10):
    try:
        r = subprocess.run([adb, 'devices'], capture_output=True, text=True, timeout=timeout)
    except (OSError, subprocess.SubprocessError) as e:
        raise IdentityStop('`adb devices` did not run: %r' % e)
    if r.returncode != 0:
        raise IdentityStop('`adb devices` failed (%s): %s' % (r.returncode, r.stderr[-200:]))
    return parse_adb_devices(r.stdout)


def usb_ports(vid, pid, root='/sys/bus/usb/devices'):
    """Ports of the attached USB devices with these ids (Linux sysfs), e.g. ('05c6', '9008') = EDL."""
    from pathlib import Path
    found = []
    for item in Path(root).glob('*'):
        try:
            if (item / 'idVendor').read_text().strip() == vid and (item / 'idProduct').read_text().strip() == pid:
                found.append(item.name)
        except OSError:
            pass
    return sorted(found)


def describe(phones):
    """(kind, name, state) rows as text; adb serials masked; None (in an `allowed` row) reads 'any'."""
    def one(kind, name, state):
        name = 'any' if name is None else mask(name) if kind == 'adb' else name
        return ' '.join(x for x in (kind, name, 'any state' if state is None else state) if x)
    return ', '.join(one(*p) for p in phones) or 'none'


def require_one_phone(adb_rows, allowed, edl=(), fastboot=(), what='this step'):
    """Exactly ONE phone may be attached, whatever the mode: adb rows (any state), EDL devices (USB 05c6:9008) and
    fastboot devices (USB 18d1:d00d) are counted together. `allowed` lists what that one phone may be, as
    (kind, name, state) with kind 'adb' (name = adb serial), 'edl' or 'fastboot' (name = USB port, state ''); None
    matches anything in its place. -> the phone as (kind, name, state). Refuses: no phone, more than one, an adb row
    with an empty serial, a phone that is not allowed."""
    phones = ([('adb', s, st) for s, st in adb_rows] + [('edl', p, '') for p in edl] + [('fastboot', p, '') for p in fastboot])
    if any(kind == 'adb' and not name.strip() for kind, name, _ in phones):
        raise IdentityStop('%s: an adb device with an EMPTY serial is attached (%s); refusing' % (what, describe(phones)))
    if len(phones) != 1:
        raise IdentityStop('%s: exactly one phone must be attached, found %d (%s)' % (what, len(phones), describe(phones)))
    phone = phones[0]
    if not any(all(w is None or w == v for w, v in zip(want, phone)) for want in allowed):
        raise IdentityStop('%s: the attached phone is not the expected one in the expected mode (%s; expected %s)'
                           % (what, describe(phones), ' or '.join(describe([want]) for want in allowed)))
    return phone


# ---- the phone in the diagnostic recovery ------------------------------------------------------------------------------
def recovery_emmc_serial(must, disk, toybox='/system/bin/toybox'):
    """Read the eMMC serial number in the diagnostic recovery. `must(cmd)` runs one shell line on the phone and returns
    its stdout (AdbRecoveryDevice.must); `disk` is the eMMC disk that the transport's preflight found AFTER loading
    /sdhci-msm.ko (before that this kernel has no eMMC device, so no such path).
    -> (canonical serial, probe). probe goes into the report: the exact path, whether it exists, the value's length
    and shape, and the value masked. A missing path is a refusal that names the path."""
    if not isinstance(disk, str) or not re.fullmatch(r'mmcblk[0-9]+', disk):
        raise IdentityStop('no eMMC disk in the diagnostic recovery (got %r): its kernel has no eMMC device until '
                           '/sdhci-msm.ko is loaded and the card is found; the eMMC serial cannot be read' % (disk,))
    path = SYSFS_SERIAL % disk
    # only constructs the transport's preflight already uses in this recovery's shell: $(...), &&, ||, { ...; }
    out = must(f'v=$({toybox} cat {path} 2>/dev/null) && echo "A6L_EMMC_SERIAL|$v|" || '
               f'{{ echo "A6L_EMMC_SERIAL_MISSING|"; {toybox} ls {path.rsplit("/", 1)[0]}/ 2>&1; true; }}')
    lines = out.replace('\r', '').split('\n')
    probe = {'path': path, 'present': False}
    got = [line for line in lines if line.startswith('A6L_EMMC_SERIAL|')]
    if len(got) != 1 or got[0].count('|') != 2:
        if any(line.startswith('A6L_EMMC_SERIAL_MISSING|') for line in lines):
            there = [line.strip() for line in lines if line.strip() and not line.startswith('A6L_EMMC_SERIAL')][:40]
            probe['directory_listing'] = there
            e = IdentityStop('the diagnostic recovery has no readable %s: the phone cannot be identified, nothing is '
                             'written (the directory holds: %s)' % (path, ' '.join(there) or 'nothing, or it is missing'))
        else:
            e = IdentityStop('unexpected answer when reading %s (shape %s)' % (path, shape(out[:80])))
        e.probe = probe
        raise e
    raw = got[0].split('|')[1]
    probe.update(present=True, length=len(raw), shape=shape(raw), masked=mask(raw))
    try:
        return emmc_serial(raw, 'eMMC serial from ' + path), probe
    except IdentityStop as e:
        e.probe = probe
        raise


def require_expected(serial, expected, what):
    """The phone's eMMC serial (canonical) must be the one the caller expects (today: the coordinator's constant)."""
    if not isinstance(expected, str) or not expected.strip():
        raise IdentityStop('%s: no expected serial was given, so the phone cannot be compared with anything' % what)
    want = emmc_serial(expected, 'expected serial')
    if serial != want:
        raise IdentityStop('%s: this is not the expected phone (eMMC serial %s, expected %s)' % (what, mask(serial), mask(want)))
    return want


# ---- identity records --------------------------------------------------------------------------------------------------
def record(source, emmc=None, chip=None, **model):
    """An identity record for reports and manifests. source says how it was read ('recovery-sysfs', 'edl-sahara',
    'file-device'); emmc = eMMC serial, chip = chip serial (EDL); model = model evidence kept beside it (hwid,
    pkhash, recovery image marker): informative, never compared as identity."""
    rec = {'version': RECORD_VERSION, 'source': source}
    if emmc is not None:
        rec['emmc_serial'] = emmc_serial(emmc, 'identity record')
    if chip is not None:
        rec['chip_serial'] = require_serial(chip, 'identity record').lower()
    rec.update({k: v for k, v in model.items() if v is not None and k not in rec})
    return validate(rec)


def validate(rec, what='identity record'):
    if rec is None:
        raise IdentityStop('%s: there is none' % what)
    if not isinstance(rec, dict) or rec.get('version') != RECORD_VERSION or not isinstance(rec.get('source'), str):
        raise IdentityStop('%s: not a version %d record' % (what, RECORD_VERSION))
    keys = [k for k in SERIAL_KEYS if rec.get(k) is not None]
    if not keys:
        raise IdentityStop('%s: it names no serial' % what)
    for k in keys:
        require_serial(rec[k], what + ' ' + k)
    if 'emmc_serial' in keys and emmc_serial(rec['emmc_serial'], what) != rec['emmc_serial']:
        raise IdentityStop('%s: the eMMC serial is not in its canonical form' % what)
    return rec


def edl_identity(sahara):
    """The Sahara answer read before the programmer is uploaded ({'serial', 'hwid', 'pkhash'}) -> record. The chip
    serial is required (the workers have already compared the whole answer with their constant)."""
    if not isinstance(sahara, dict):
        raise IdentityStop('no Sahara identity was read from the phone in EDL')
    return record('edl-sahara', chip=sahara.get('serial'), hwid=sahara.get('hwid'), pkhash=sahara.get('pkhash'))


def device_identity(dev):
    """The record the transport put on its device object (FirehoseDevice, AdbRecoveryDevice, FileDevice). Engines
    refuse a device without one."""
    return validate(getattr(dev, 'identity', None), 'identity of the connected phone')


def _names_phone(phone, given):
    if phone.get('chip_serial') is not None and given.lower() == phone['chip_serial']:
        return True
    if phone.get('emmc_serial') is not None:
        try:
            return emmc_serial(given, LEGACY_OPTION) == phone['emmc_serial']
        except IdentityStop:
            return False
    return False


def check_capture(found, phone, what, legacy_serial=None):
    """May the capture `what` be written to (or resumed on) the connected phone? found = the 'identity' value of the
    capture's manifest or report (None when it has none), phone = the connected phone's record.
    -> a short text for the report. Refuses: a capture of another phone (whatever the option says); a damaged
    record; and, unless legacy_serial (the option LEGACY_OPTION) names the connected phone's own serial, a capture
    without a record and a capture that shares no serial with the connected phone (made over another connection,
    e.g. a snapshot taken in the diagnostic recovery and a rollback over EDL: nothing shows it is the same phone, and
    nothing shows it is not)."""
    phone = validate(phone, 'identity of the connected phone')
    if found is None:
        if legacy_serial is None:
            raise IdentityStop(
                '%s has no identity record (it was made by tools older than 11 Dec 2026), so nothing shows that it '
                'belongs to the connected phone. If it is this phone\'s own capture, say so with %s <serial of the '
                'connected phone>; the tool then requires the connected phone to have that serial' % (what, LEGACY_OPTION))
        given = require_serial(legacy_serial, LEGACY_OPTION)
        if not _names_phone(phone, given):
            raise IdentityStop('%s %s is not the serial of the connected phone (%s); the capture is not used'
                               % (LEGACY_OPTION, mask(given), ', '.join('%s %s' % (k, mask(phone[k])) for k in SERIAL_KEYS if k in phone)))
        return 'no identity record in the capture; accepted by %s for the connected phone' % LEGACY_OPTION
    found = validate(found, 'identity record of ' + what)
    common = [k for k in SERIAL_KEYS if k in found and k in phone]
    if not common:
        if legacy_serial is None:
            raise IdentityStop(
                '%s was made over another connection (%s) than the phone is on now (%s): they share no serial, so '
                'nothing shows that it is the same phone. If it is this phone\'s own capture, say so with %s <serial of '
                'the connected phone, as this connection shows it>' % (what, found['source'], phone['source'], LEGACY_OPTION))
        given = require_serial(legacy_serial, LEGACY_OPTION)
        if not _names_phone(phone, given):
            raise IdentityStop('%s %s is not the serial of the connected phone (%s); the capture is not used'
                               % (LEGACY_OPTION, mask(given), ', '.join('%s %s' % (k, mask(phone[k])) for k in SERIAL_KEYS if k in phone)))
        return ('the capture\'s record (%s) and the connected phone (%s) share no serial; accepted by %s for the '
                'connected phone' % (found['source'], phone['source'], LEGACY_OPTION))
    for k in common:
        if found[k] != phone[k]:
            raise IdentityStop('%s belongs to ANOTHER phone (%s %s, connected phone %s); nothing is written'
                               % (what, k.replace('_', ' '), mask(found[k]), mask(phone[k])))
    return 'same phone (%s)' % ', '.join(common)
