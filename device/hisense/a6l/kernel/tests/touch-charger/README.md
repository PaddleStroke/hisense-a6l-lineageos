# FT8719 wake and charger-mode host tests

These tests compile the real A6L block extracted from the patched
`drivers/input/touchscreen/edt-ft5x06.c`, with mocked kernel APIs. They require
Linux, Bash and GCC with ASan/UBSan; they use a temporary directory and no phone.

```sh
bash device/hisense/a6l/kernel/tests/touch-charger/run-tests.sh /path/to/patched/edt-ft5x06.c
```

Apply `a6l-edt-ft5x06-ft8719-tddi.patch` followed by
`a6l-edt-ft5x06-ft8719-charger-mode.patch` to the matching kernel source first.
The reviewed candidate source is retained locally under
`firmware/extracted/touch-integration-20261016/src/`.

All 80 checks pass: wake/follower/input handling, supply notifications, unplug
debounce, reset reapplication, no I2C while LCD is off, bounded write/read-back
failure, honest unverified status, recovery after the next reset, runtime opt-out
and teardown. Tests extend Claude's original 75-check harness. They do not prove
that the physical controller implements register 0x8b or that charging noise is
the cause; those require the later USB-connected phone test.
