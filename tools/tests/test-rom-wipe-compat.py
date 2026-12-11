#!/usr/bin/env python3
"""Host test (11 Dec 2026): which target builds the wipe-data update accepts (RomUpdateLayoutV1.wipe_compat).

From rel5 on the release fstab encrypts /data (file-based, fstab.qcom.fbe), so a wipe must be allowed onto that one
mode and back to plain, and onto nothing else. No phone, no images: compat records are made up here.
usage: python3 tools/tests/test-rom-wipe-compat.py [tools dir]   (exit 1 on any failure)
"""
import importlib.util
import sys
from pathlib import Path

TOOLS = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('RomUpdateLayoutV1', TOOLS / 'RomUpdateLayoutV1.py')
sys.path.insert(0, str(TOOLS))
U = importlib.util.module_from_spec(spec)
spec.loader.exec_module(U)

FBE = 'fileencryption=aes-256-xts:aes-256-cts:v2'
PLAIN = {'system_fingerprint': 'a/b/c:17/X/1:user/release-keys', 'sdk': 37, 'security_patch': '2026-11-05',
         'vendor_security_patch': '2026-11-05', 'platform_cert_sha256': 'c' * 64, 'data_fs': 'ext4',
         'data_encryption': 'none', 'build_type': 'user', 'build_tags': 'release-keys', 'build_date_utc': '100',
         'data_formattable': True, 'metadata_formattable': True}
fails = 0


def check(name, ok, detail=''):
    global fails
    print(('ok   ' if ok else 'FAIL ') + name + ('' if ok else '  ' + detail))
    fails += 0 if ok else 1


def target(**kw):
    return dict(PLAIN, build_date_utc='200', **kw)


# plain -> encrypted (rel4 -> rel5), encrypted -> plain (the revert), encrypted -> encrypted
for name, prev, new in (('plain -> encrypted', PLAIN, target(data_encryption=FBE)),
                        ('encrypted -> plain', dict(PLAIN, data_encryption=FBE), target()),
                        ('encrypted -> encrypted', dict(PLAIN, data_encryption=FBE), target(data_encryption=FBE)),
                        ('plain -> plain', PLAIN, target())):
    refusals, waived = U.wipe_compat(prev, new)
    check('wipe accepted: ' + name, refusals == [], '%s' % refusals)
    differs = prev['data_encryption'] != new['data_encryption']
    check('  encryption change is listed as waived: %s' % differs,
          any(w.startswith('/data filesystem or encryption differs: ') for w in waived) == differs, '%s' % waived)

# the keep-data path must still refuse any encryption change
problems = U.compat_problems(PLAIN, target(data_encryption=FBE))
check('keep-data refuses plain -> encrypted', any('encryption differs' in p for p in problems), '%s' % problems)
problems = U.compat_problems(dict(PLAIN, data_encryption=FBE), target())
check('keep-data refuses encrypted -> plain', any('encryption differs' in p for p in problems), '%s' % problems)
check('keep-data accepts encrypted -> encrypted',
      not any('encryption differs' in p for p in U.compat_problems(dict(PLAIN, data_encryption=FBE), target(data_encryption=FBE))))

# everything else stays refused
for name, kw in (('another file-encryption mode', dict(data_encryption='fileencryption=aes-256-xts')),
                 ('v1 policy', dict(data_encryption='fileencryption=aes-256-xts:aes-256-cts')),
                 ('adiantum', dict(data_encryption='fileencryption=adiantum')),
                 ('metadata encryption', dict(data_encryption=FBE + ',keydirectory=/metadata/vold/metadata_encryption,'
                                                                    'metadata_encryption=aes-256-xts')),
                 ('metadata encryption, sorted as Make-RomUpdateCompat writes it',
                  dict(data_encryption=FBE + ',metadata_encryption=aes-256-xts')),
                 ('forceencrypt', dict(data_encryption='forceencrypt=footer')),
                 ('f2fs', dict(data_fs='f2fs', data_encryption=FBE)),
                 ('f2fs plain', dict(data_fs='f2fs')),
                 ('encryption field missing', dict(data_encryption=None))):
    refusals, _ = U.wipe_compat(PLAIN, target(**kw))
    check('wipe refused: ' + name, any(r.startswith('wipe-data: new /data must be') for r in refusals), '%s' % refusals)

# the other wipe refusals are untouched by the encryption mode
refusals, _ = U.wipe_compat(PLAIN, target(data_encryption=FBE, data_formattable=False))
check('wipe refused: encrypted target whose /data is not formattable', any('formattable' in r for r in refusals), '%s' % refusals)
refusals, _ = U.wipe_compat(PLAIN, target(data_encryption=FBE, metadata_formattable=None))
check('wipe refused: encrypted target without the /metadata formattable field', any('formattable' in r for r in refusals), '%s' % refusals)
refusals, _ = U.wipe_compat(PLAIN, target(data_encryption=FBE, build_type='eng'))
check('wipe refused: eng build', any('build type' in r for r in refusals), '%s' % refusals)
refusals, _ = U.wipe_compat(PLAIN, dict(target(data_encryption=FBE), sdk=36))
check('wipe refused: SDK downgrade', refusals != [], '%s' % refusals)

print('ROM_WIPE_COMPAT_TESTS %s (%d failed)' % ('PASS' if fails == 0 else 'FAIL', fails))
sys.exit(1 if fails else 0)
