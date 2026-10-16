#!/usr/bin/env python3
"""Reconstruct/test the opt-in wake diagnostics in a temporary tree; no phone."""
from pathlib import Path
import hashlib, shutil, subprocess, sys, tempfile

here = Path(__file__).resolve().parent
switcher = here.parents[1]
baseline = Path(sys.argv[1]).resolve()
expected = (here/'baseline-driver.sha256').read_text().split()[0]
assert hashlib.sha256(baseline.read_bytes()).hexdigest() == expected
for name in ['power-driver-diagnostics.patch', 'dualux-diagnostics.patch']:
    expected = (here/(name+'.sha256')).read_text().split()[0]
    assert hashlib.sha256((here/name).read_bytes()).hexdigest() == expected

with tempfile.TemporaryDirectory(prefix='a6l-wake-power-') as directory:
    work = Path(directory)
    kernel = work/'kernel/drivers/input/misc'
    kernel.mkdir(parents=True)
    shutil.copyfile(baseline, kernel/'pm8941-pwrkey.c')
    subprocess.run(['patch', '-p1', '-i', str(here/'power-driver-diagnostics.patch')],
                   cwd=work/'kernel', check=True)
    (work/'src').mkdir()
    shutil.copyfile(baseline, work/'src/pm8941-pwrkey.baseline.c')
    shutil.copyfile(kernel/'pm8941-pwrkey.c', work/'src/pm8941-pwrkey.c')
    native = work/'diag-switcher/native'
    native.mkdir(parents=True)
    for name in ['a6l_dualux.c', 'dualux_logic.c', 'dualux_logic.h']:
        shutil.copyfile(switcher/'native'/name, native/name)
    subprocess.run(['patch', '-p1', '-i', str(here/'dualux-diagnostics.patch')],
                   cwd=work/'diag-switcher', check=True)
    subprocess.run([sys.executable, str(here/'test-diagnostics.py'), str(work),
                    str(switcher)], check=True)
