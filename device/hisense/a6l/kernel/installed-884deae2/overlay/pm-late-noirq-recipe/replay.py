#!/usr/bin/env python3
"""Host-only replay of the late/noirq prefix candidate. Never compiles a kernel or touches a phone.

Extracts the ACTUAL function bodies from source/ (candidate) and baseline/ (installed
ordinary-prefix kernel source) into inc-source/ and inc-baseline/, then compiles fixture.c
strict, with ASan/UBSan, and against the baseline bodies; finally requires the unarmed and
ordinary-armed scenario transcript to be byte-identical between candidate and baseline.
"""
from pathlib import Path
import hashlib, json, re, subprocess, sys
p = Path(__file__).resolve().parent

MAIN_FUNCS = ['dpm_wait', 'pm_op', 'pm_late_early_op', 'pm_noirq_op', 'dpm_run_callback', 'is_async',
              '__dpm_async', 'dpm_async_fn', 'dpm_clear_async_state',
              'device_resume_noirq', 'async_resume_noirq', 'dpm_noirq_resume_devices', 'dpm_resume_noirq',
              'device_resume_early', 'async_resume_early', 'dpm_resume_early',
              'device_resume', 'async_resume', 'dpm_resume', 'device_complete', 'dpm_complete', 'dpm_resume_end',
              'resume_event', 'device_suspend_noirq', 'async_suspend_noirq', 'dpm_noirq_suspend_devices',
              'dpm_suspend_noirq', 'device_suspend_late', 'async_suspend_late', 'dpm_suspend_late',
              'legacy_suspend', 'device_suspend', 'async_suspend', 'dpm_suspend']
SUSPEND_FUNCS = ['suspend_enter', 'suspend_devices_and_enter', 'enter_state']


def sha(b):
    return hashlib.sha256(b).hexdigest()


def function(src, name):
    for m in re.finditer(r'^[A-Za-z_][^\n;{}()]*\b' + re.escape(name) + r'\(', src, re.M):
        brace, semi = src.find('{', m.start()), src.find(';', m.start())
        if brace < 0 or (0 <= semi < brace):
            continue  # prototype/forward declaration
        end = src.find('\n}\n', brace)
        assert end > 0, name
        return src[m.start():end + 3]
    raise AssertionError('function not found: ' + name)


def block(src, start, stop):
    a = src.index(start) + len(start)
    b = src.index(stop, a)
    return src[a:b]


def extract(tree, out):
    out.mkdir(exist_ok=True)
    main = (p / tree / 'drivers/base/power/main.c').read_text()
    susp = (p / tree / 'kernel/power/suspend.c').read_text()
    pieces = {'helper': block(main, 'static int async_error;\n', '/**\n * pm_hibernate_is_recovering'),
              'params': block(susp, 'static void suspend_finish(void)\n{\n\tsuspend_thaw_processes();\n'
                              '\tfilesystems_thaw();\n\tpm_notifier_call_chain(PM_POST_SUSPEND);\n'
                              '\tpm_restore_console();\n}\n', '/**\n * enter_state')}
    for f in MAIN_FUNCS:
        pieces[f] = function(main, f)
    for f in SUSPEND_FUNCS:
        pieces[f] = function(susp, f)
    hashes = {}
    for name, text in pieces.items():
        assert text in (main if name not in SUSPEND_FUNCS + ['params'] else susp)
        (out / ('fn_' + name + '.inc')).write_text(text)
        hashes['fn_' + name + '.inc'] = sha(text.encode())
    return hashes


receipt = {'host_only': True, 'kernel_compiled': False, 'phone_touched': False,
           'extractions': {'source': extract('source', p / 'inc-source'),
                           'baseline': extract('baseline', p / 'inc-baseline')}}
receipt['functions_changed_vs_baseline'] = sorted(k for k, v in receipt['extractions']['source'].items()
                                                  if receipt['extractions']['baseline'][k] != v)
base = ['gcc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-unused-function']
builds = [('fixture', ['-Iinc-source']),
          ('fixture-asan', ['-Iinc-source', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                            '-fno-omit-frame-pointer']),
          ('fixture-baseline', ['-Iinc-baseline', '-DBASELINE'])]
for label, flags in builds:
    cmd = base + flags + ['fixture.c', '-o', label]
    c = subprocess.run(cmd, cwd=p, capture_output=True, text=True)
    (p / (label + '-compile.log')).write_text(c.stdout + c.stderr)
    receipt[label] = {'command': cmd, 'compile_exit': c.returncode}
    assert c.returncode == 0, c.stderr
    for mode in (['--test', '--sample'] if label != 'fixture-baseline' else []) + ['--compare']:
        r = subprocess.run(['./' + label, mode], cwd=p, capture_output=True, text=True)
        (p / f'{label}{mode.replace("--", "-")}.log').write_text(r.stdout + r.stderr)
        receipt[label][mode] = {'exit': r.returncode, 'stdout_sha256': sha(r.stdout.encode()),
                                'stdout_lines': r.stdout.count('\n'), 'stderr': r.stderr[-2000:],
                                'last_line': r.stdout.strip().splitlines()[-1] if r.stdout.strip() else ''}
        assert r.returncode == 0, (label, mode, r.stdout[-3000:], r.stderr[-3000:])
        print(label, mode, receipt[label][mode]['last_line'])
cmp_new = (p / 'fixture-compare.log').read_bytes()
cmp_asan = (p / 'fixture-asan-compare.log').read_bytes()
cmp_base = (p / 'fixture-baseline-compare.log').read_bytes()
receipt['unarmed_and_ordinary_transcript_identical_to_baseline'] = cmp_new == cmp_base == cmp_asan
assert receipt['unarmed_and_ordinary_transcript_identical_to_baseline'], 'candidate differs from baseline when unarmed'
receipt['compare_transcript_sha256'] = sha(cmp_new)
receipt['passed'] = True
(p / 'fixture-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
print('Unarmed/ordinary transcript identical to baseline; all extractions are verbatim; PASS')
