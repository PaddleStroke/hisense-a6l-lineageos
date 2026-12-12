#!/usr/bin/env python3
"""Host test of the power step of RomUpdateAdbV1.AdbRecoveryDevice (no phone, no adb): the recovery's answers are
replayed. Covers the rel5 flash of 11 Dec 2026, where the V74 diagnostic recovery had no poweroff applet and the run
stopped with worker_exit 1 after every write had been read back."""
import subprocess, sys, types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import RomUpdateAdbV1 as M

fails = 0
def check(name, cond, detail=''):
    global fails
    if not cond:
        fails += 1
    print(('ok   ' if cond else 'FAIL ') + name + ((' ' + str(detail)) if detail and not cond else ''))

SERIAL = 'HLTE730T-PROBE'
def make(answers, present_after):
    """answers: list of (rc, stdout, stderr) for successive shell calls; present_after: per `adb devices` call."""
    dev = M.AdbRecoveryDevice.__new__(M.AdbRecoveryDevice)
    dev.adb = ['adb', '-s', SERIAL]; dev.log = []; dev.timeout = 60
    calls = {'shell': [], 'devices': 0}
    def shell(cmd, timeout=60):
        calls['shell'].append(cmd)
        a = answers.pop(0)
        if a == 'timeout':
            raise subprocess.TimeoutExpired(cmd, timeout)
        return a
    dev.shell = shell
    def run(argv, **kw):
        assert argv[1:] == ['devices'], argv
        i = min(calls['devices'], len(present_after) - 1); calls['devices'] += 1
        out = 'List of devices attached\n' + (SERIAL + '\trecovery\n' if present_after[i] else '')
        return types.SimpleNamespace(returncode=0, stdout=out, stderr='')
    return dev, calls, run

real_run, real_sleep = M.subprocess.run, M.time.sleep
M.time.sleep = lambda s: None
V74 = ('A6L_POWER_REQUEST\nA6L_POWER_EXIT:127\n', 'WARNING: linker: Warning: failed to find generated linker '
       'configuration from "/linkerconfig/ld.config.txt"\ntoybox: Unknown command %s (see "toybox --help")\n')
try:
    dev, calls, run = make([(0, 'A6L_POWER_REQUEST\nA6L_POWER_EXIT:0\n', '')], [True]); M.subprocess.run = run
    check('applet works: off', dev.power('off') == 'off' and len(calls['shell']) == 1)

    dev, calls, run = make([(255, 'A6L_POWER_REQUEST\n', 'error: closed')], [False]); M.subprocess.run = run
    check('shell cut by the reset, phone gone: reset', dev.power('reset') == 'reset')

    dev, calls, run = make([(255, 'A6L_POWER_REQUEST\n', 'error: closed')], [True]); M.subprocess.run = run
    try:
        dev.power('reset'); check('shell cut but phone still there: stops', False)
    except M.AdbStop:
        check('shell cut but phone still there: stops', True)

    dev, calls, run = make([(127, V74[0], V74[1] % 'poweroff')], [True]); M.subprocess.run = run
    r = dev.power('off')
    check('V74, no poweroff applet: left in the recovery, no stop', r == 'left-in-recovery', r)
    check('V74 off: one shell call, no sysrq sent', len(calls['shell']) == 1 and 'sysrq' not in calls['shell'][0])
    check('V74 off: logged', ('power', 'left-in-recovery') in dev.log)

    dev, calls, run = make([(127, V74[0], V74[1] % 'reboot'), 'timeout'], [True, True, False]); M.subprocess.run = run
    r = dev.power('reset')
    check('V74, no reboot applet: sysrq restart, phone gone: reset', r == 'reset', r)
    check('V74 reset: sync before the sysrq restart', 'sync; echo b > /proc/sysrq-trigger' in calls['shell'][1])

    dev, calls, run = make([(127, V74[0], V74[1] % 'reboot'), (0, '', '')], [True]); M.subprocess.run = run
    try:
        dev.power('reset'); check('V74 reset, phone never leaves adb: stops', False)
    except M.AdbStop:
        check('V74 reset, phone never leaves adb: stops', True)

    dev, calls, run = make([(1, 'A6L_POWER_REQUEST\nA6L_POWER_EXIT:1\n', 'poweroff: Operation not permitted')], [True]); M.subprocess.run = run
    try:
        dev.power('off'); check('applet present but fails: stops', False)
    except M.AdbStop:
        check('applet present but fails: stops', True)

    dev, calls, run = make([(127, 'A6L_POWER_EXIT:127\n', 'toybox: Unknown command sync')], [True]); M.subprocess.run = run
    try:
        dev.power('off'); check('sync missing (no request line): stops', False)
    except M.AdbStop:
        check('sync missing (no request line): stops', True)

    dev, calls, run = make([], [True]); M.subprocess.run = run
    try:
        dev.power('edl'); check('other power value: refused before any command', False)
    except M.AdbStop:
        check('other power value: refused before any command', calls['shell'] == [])
finally:
    M.subprocess.run, M.time.sleep = real_run, real_sleep

print('ROM_ADB_POWER_TESTS %s (%d failed)' % ('PASS' if fails == 0 else 'FAIL', fails))
sys.exit(1 if fails else 0)
