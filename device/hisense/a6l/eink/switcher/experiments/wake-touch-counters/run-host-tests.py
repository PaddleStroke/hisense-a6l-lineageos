#!/usr/bin/env python3
"""Build the opt-in diagnostic in a temporary tree; never alter production sources."""
from pathlib import Path
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
switcher = here.parents[1]
with tempfile.TemporaryDirectory(prefix='a6l-wake-counters-') as directory:
    work = Path(directory)
    (work/'native').mkdir()
    for name in ['a6l_dualux.c', 'dualux_logic.c', 'dualux_logic.h']:
        shutil.copyfile(switcher/'native'/name, work/'native'/name)
    patch = here/'0001-asynchronous-wake-touch-counters.patch'
    expected = (here/(patch.name+'.sha256')).read_text().split()[0]
    assert hashlib.sha256(patch.read_bytes()).hexdigest() == expected
    subprocess.run(['git','apply','--check',str(patch)],cwd=work,check=True)
    subprocess.run(['git','apply',str(patch)],cwd=work,check=True)
    expected_source = (here/'candidate-source.sha256').read_text().split()[0]
    assert hashlib.sha256((work/'native/a6l_dualux.c').read_bytes()).hexdigest() == expected_source
    include = work/'include/android'
    include.mkdir(parents=True)
    (include/'log.h').write_text('''#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_WARN 5
#define ANDROID_LOG_ERROR 6
static inline int __android_log_write(int priority, const char *tag, const char *text) {
    (void)priority; (void)tag; (void)text; return 0;
}
''')
    binary = work/'dualux'
    subprocess.run([os.environ.get('CC','cc'), '-std=gnu11', '-Wall', '-Wextra',
                    '-Werror', '-Wno-misleading-indentation', '-pthread',
                    '-DA6L_ANDROID_LOG', '-I'+str(work/'include'),
                    str(work/'native/a6l_dualux.c'), str(work/'native/dualux_logic.c'),
                    '-o', str(binary), '-lm'],check=True)
    subprocess.run([sys.executable,str(here/'e2e_touch_diag.py'),str(binary)],check=True,timeout=30)
    watchdog = work/'watchdog'
    watchdog.mkdir()
    subprocess.run([sys.executable,str(switcher/'native/tests/e2e_watchdog.py'),
                    str(watchdog),str(binary)],check=True,timeout=60)
