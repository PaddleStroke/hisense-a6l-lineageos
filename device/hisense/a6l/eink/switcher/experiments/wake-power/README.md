# Opt-in Power-button wake diagnostics

This is a temporary diagnostic pair for the intermittent two-press LCD wake.
It is outside the production build and patch series. It was installed on the
spare on 16 October 2026, retaining the reviewed charger-mode touch module.
See [the investigation](../../../../../../../docs/wake-two-press-20261016.md).
The later failed-sequence capture identified a zero-brightness DIM state while
Android stayed awake under the leftover debug Stay Awake setting. The driver
received both Power presses. See the investigation for the live settings
correction. The owner confirmed the debug configuration explains the report.
The extra display-overlay candidate was cancelled and never installed.
`rom-r7c-wake-power-diag-revert-20261016` removed these temporary diagnostics
on16October; full readback and normal Android boot were verified. The working
charger-mode touch fix remains installed.

`power-driver-diagnostics.patch` applies to the exact checksum-pinned deployed
PM8941 driver, under the kernel root. It adds an A6L/KEY_POWER-only read-only
snapshot: a bounded 16-entry IRQ ring and suspend/resume/IRQ-wake status counters.
It performs no register writes or IRQ printk and changes no input decisions.

`dualux-diagnostics.patch` applies under the switcher root. A separate worker
reads those snapshots and scalar touch/charger stats after LCD wake. Reads stay
outside the key loop, no wake lock is taken, and no PIN/touch coordinates are
recorded. Existing policy allows the service to read these nodes; no new shell
or SELinux permission was added. Physical Power/e-ink events are already logged.

The first diagnostic binary labels its evdev timestamp `event_mono_us`, but that
fd uses default CLOCK_REALTIME. Treat that field as realtime. The kernel ring's
explicit `boot_us`/`mono_us` fields have the correct clock bases. Correct the
cosmetic label on the next rebuild; do not misinterpret existing captures.

To reconstruct and test the pair without changing production files:

```sh
python3 run-host-tests.py /path/to/deployed/kernel/drivers/input/misc/pm8941-pwrkey.c
```

Requires Linux, Python 3, patch and a C compiler with ASan/UBSan. The runner
verifies hashes, applies the pair in a temporary tree, compares 5,000 real IRQ
function scenarios against the original, runs 200 switch-state checks, verifies
multi-line diagnostic logging, and checks that a blocked read cannot stop Power
handling or shutdown. It does not emulate real PMIC suspend/resume.

Use the matching diagnostic/revert installers documented in the investigation.
Remove these temporary diagnostics after identifying and validating the fix.
