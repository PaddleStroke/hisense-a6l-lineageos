#!/usr/bin/env python3
"""A blocked diagnostic read must not block display/Power handling or shutdown.

Run on Linux with a host daemon built with A6L_ANDROID_LOG and a stub liblog.
"""
import errno
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time

binary = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix='a6l-touch-diag-') as directory:
    base = Path(directory)
    root, props = base / 'root', base / 'props'
    props.mkdir()

    def write(relative, value):
        p = root / relative
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(str(value) + '\n')

    write('sys/class/backlight/backlight/max_brightness', 4095)
    write('sys/class/backlight/backlight/brightness', 2000)
    write('sys/class/backlight/backlight/bl_power', 0)
    write('sys/class/drm/card0-DSI-1/modes', '1080x2340')
    write('sys/class/drm/card0-DSI-1/dpms', 'On')
    stats = root / 'sys/bus/i2c/devices/1-0038/a6l_stats'
    stats.parent.mkdir(parents=True)
    os.mkfifo(stats)
    power = base / 'power.fifo'
    os.mkfifo(power)

    def wait_until(predicate, seconds=3):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if predicate():
                return
            time.sleep(.02)
        raise AssertionError('Timed out waiting for the expected state')

    def state():
        p = props / 'vendor.dualux.state'
        return p.read_text().strip() if p.exists() else ''

    with (base / 'daemon.log').open('w') as log:
        child = subprocess.Popen([
            binary, '--sysroot', str(root), '--prop-dir', str(props),
            '--key-dev', 'none', '--power-dev', str(power), '--front-dev', 'none',
            '--fake-uinput', str(base / 'uinput.bin'), '--exit-after', '15',
        ], stdout=log, stderr=subprocess.STDOUT)
        stats_writer = power_writer = None
        try:
            wait_until(lambda: state() == 'lcd')

            def connect_stats():
                global stats_writer
                try:
                    stats_writer = os.open(stats, os.O_WRONLY | os.O_NONBLOCK)
                    return True
                except OSError as error:
                    if error.errno != errno.ENXIO:
                        raise
                    return False

            wait_until(connect_stats)
            # Hold the writer open without sending bytes: the worker's read is blocked.
            assert child.poll() is None
            blocked_masks = []
            for task in Path('/proc', str(child.pid), 'task').iterdir():
                if task.name != str(child.pid):
                    line = next(l for l in (task / 'status').read_text().splitlines()
                                if l.startswith('SigBlk:'))
                    blocked_masks.append(int(line.split()[1], 16))
            controls = sum(1 << (s - 1) for s in [signal.SIGALRM, signal.SIGINT, signal.SIGTERM])
            assert blocked_masks and all(m & controls == controls for m in blocked_masks)
            (props / 'sys.a6l.dualux.req').write_text('1 eink\n')
            wait_until(lambda: state() == 'eink')
            power_writer = os.open(power, os.O_WRONLY | os.O_NONBLOCK)

            def key(value):
                os.write(power_writer, struct.pack('llHHi', 0, 0, 1, 116, value)
                         + struct.pack('llHHi', 0, 0, 0, 0, 0))

            key(1)
            time.sleep(.1)
            key(0)
            wait_until(lambda: state() == 'lcd', seconds=1)
            child.terminate()
            assert child.wait(timeout=2) == 0
            print('TOUCH_DIAG_PASS blocked_read_power_responsive control_signals_main_thread clean_shutdown')
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
            for fd in [stats_writer, power_writer]:
                if fd is not None:
                    os.close(fd)
