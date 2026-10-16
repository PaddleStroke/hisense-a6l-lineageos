# Opt-in wake/touch counters

Prepared 15 October 2026; built and tested on the host, **not installed on the
phone**. This patch is kept outside production sources so a routine ROM build
does not silently add diagnostic work to display/power handling.

The worker reads only scalar `a6l_stats` counters after LCD wake. It records no
touch coordinates or PIN/key values. A blocked driver read stays off the power
key loop, and watchdog/control signals remain on the main thread.

Run on Linux with Python 3, Git and a C compiler:

```sh
python3 device/hisense/a6l/eink/switcher/experiments/wake-touch-counters/run-host-tests.py
```

The runner applies the checksum-pinned patch in a temporary copy, verifies that
it exactly reconstructs the previously tested candidate, compiles with a no-op
host liblog stub, and runs blocked-read/power/shutdown and suspend-watchdog tests.
It never changes the phone or production source tree.

Physical long-idle/first-wake tests are still needed. Existing local candidate
kits are `rom-r7c-wake-counters-20261015` and its matching revert kit. Their
vendor image is not the latest installed vendor; use the current handoff before
choosing an installer. See `docs/wake-touch-google-registration-20261015.md`.
