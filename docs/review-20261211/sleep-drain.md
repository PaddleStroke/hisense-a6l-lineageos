# A6L sleep drain: where the "20 mA" goes (desk review, 11 Dec 2026)

Read-only review. Nothing was built, flashed or run on the phone; the phone and the laptop were not contacted.

**Sources.** `docs/port-status.md` (line numbers below are of the 11 Dec copy), the dated memory file, the README in
`firmware/extracted/sleep-wake-20261124/`, the tracked sources, the installed device tree (WSL
`/home/a6l/sleep-wake-20261124/boot-mpm4/rom-v2.dtb`, sha `87a7ef9a`, decompiled to a temporary file), and the
kernel tree `/home/a6l/kernel/a6l-baseline-7.2`.

**Limit.** The raw captures (`t57-*` to `t102-*`: `summary`, `history_all`, `rpm`, `report`, `kmsg`) are on the
laptop only. No copy exists in the repository or in WSL. Every measured figure below is therefore quoted from the
written log, not re-read from a capture.

---

## 1. Short answer

The phone does not draw 20 mA while suspended. The "20 mA" is three different things:

| Part | Size | Status |
|---|---|---|
| Offset of the fuel gauge's current reading at low current | 9 to 12 mA of the 20 | Not a real current. Measured (section 2.2). |
| True current while suspended | about 6 to 10 mA | Derived, not measured directly. A stock phone of this class: 2 to 3 mA in airplane mode (my figure from general knowledge, no stock measurement of this model exists). |
| E-ink clock waking the phone every minute | 5.5 to 7 mA averaged over the night | Measured. It is not in the meter's "asleep" figure; it comes on top. |

So a night costs 11 to 15 mA on average by the gauge's charge count (13.4 to 16.6 mA when checked against the
recharge), about 0.3 to 0.4 % per hour. The largest real consumer is the e-ink clock. The unexplained part is 3 to
8 mA of suspended floor above what a stock phone would take, and the log gives no single culprit for it.

The SoC does reach its deepest sleep state. That part of the hunt is finished.

---

## 2. What is known (measured facts)

### 2.1 The SoC reaches its deepest state

- Since v20 (28 Nov) the RPM counts "system vmin" for 97 to 100 % of the suspended time: 6,431 s of 6,646 s
  (t57, `port-status.md:191-198`), 31,439 of 32,157 s (t60, `:236`), 15,635 s (t69, `:317`), 68,146 of 68,198 s
  (t72, `:552`), 54,546 of 54,626 s (t76, `:464`), 34,092 s (t93, `:1040`). `vlow` stays 0 because `vmin` is the
  deeper state.
- The application processor reports each shutdown without holding the crystal (`xo_count` = shutdowns since v19,
  `:137`). Wake-ups arrive through the MPM (`:199`).
- What Linux still asks from the RPM in the sleep set (`A6L_SLEEPSET`, `:141-143`): only the pin-controlled clock
  buffers `rf_clk1_pin`, `ln_bb_clk1/2/3_pin` (held on stock too), every bus at 0 kHz, `cx` at level 0.
- Other masters: modem asleep (did not wake once in airplane mode, t61 `:249`); ADSP asleep with the screen off
  (`:189`, `:224`); the never-started CDSP does not block (`:197-198`).
- Suspend mode is s2idle with the PSCI system state `0x42000343`
  (`device/hisense/a6l/kernel/a6l-mpm-system-sleep.dtso`).

Confidence: high. Several nights, same result.

### 2.2 The meter's 20 mA reading is 9 to 12 mA too high

- t76 (15.6 h): the current sensor and the gauge's coulomb counter say about 420 mAh used; the recharge put back
  254 mAh by the same sensor at 200 mA, where it agrees with the charge count within 3 % (`:438-452`, `:465-477`).
- Full and plugged for 227 min the reading stayed at -9.2 mA while the charge count moved by 1 mAh (`:449-451`);
  -8.3 to -8.8 mA in plugged sleeps (`:548`, `:795`).
- Night averages by the charge count, e-ink clock live: 14.2 (t76), 14.7 (t80, `:347`), 13.4 (t84, `:731`),
  12.9 (t93, `:1041`), 11.1 mA (t101, `:1309`). The log puts the accuracy of this count at about 3 mA (memory
  file, 4 Dec entry: 13.4 by the count against 16.6 by the recharge current for t84).
- The log already concluded this on 2 Dec (`:442-446`: "the phone asleep takes about 7-8 mA"). The later nights
  (5 to 7 Dec) went back to quoting "20 mA asleep" from the meter, and that figure became the problem statement.
- The reading is quantised at 0.488 mA; 20.02 mA is exactly 41 steps, which is why the median is identical on
  every build. Differences between test sets remain sound (t76 resolved 0.02 mA, `:461-462`).

Confidence: high that the offset exists; medium on its exact size (9 to 12 mA).

### 2.3 How much of the night is suspended, and what wakes it

- Suspended 96.7 % (t72, `:552`). Awake 1.5 s per minute for the e-ink clock (median 1,495 to 1,502 ms on
  v25 to v34, `:351`, `:732`, `:1310`; 1.8 to 1.9 s on v24).
- Wake sources: the RTC alarm once a minute (e-ink clock); the power key; with the clock paused, one wake-up
  every 660.5 s of about 1 s, source not identified (`:329-331`).
- Not looked into: awake gaps of about 31 s near 23:10, 01:10 and 05:10 every night (`:746`, `:1042`), and one
  suspend at about 110 mA near 23:20 on two nights (`:370`, `:747`). Together well under 0.5 mA on average.

### 2.4 Cost of the e-ink clock

- 1,853 s awake between suspends at 219 mA on average = 113 mAh in 15.6 h = 7 mA (t76 on v24, `:478-480`).
  With v25's shorter wake-up (1.5 s) the same arithmetic gives about 5.5 mA.
- One wake-up on v24: kernel resume 0.40 s, daemon start 0.12 s, DSI 0.19 s, VCOM 0.12 s, waveform 0.79 s,
  suspend entry up to 0.11 s (`:427-432`). `sync_filesystems` takes 81 to 113 ms of each cycle (`:353`, `:390`).
- Clock paused or live changes the in-suspend reading by under 0.5 mA (`:554-556`), as expected: the clock costs
  awake time, not suspended current.
- **Never measured:** the night average by charge count with the clock paused. The one paused run (t69, 4 h,
  v23) predates the charge counter (`:321-323`).

Confidence: medium-high. The 219 mA is the gauge's slow sample at the end of each wake-up, in the range where the
sensor is accurate.

### 2.5 Rails, clocks and domains while asleep

- Enabled at suspend entry and outside the kernel's control: PM660 S1-S5, L1, L14, L19 (low-power mode); PM660L
  S1-S5, L6 (2.8 V), L9, L10, the BOB (`:574-576`). Their state during vmin itself cannot be read: the PMIC is
  only readable while awake.
- The three boot flags `clk_ignore_unused pd_ignore_unused regulator_ignore_unused` are on the command line
  (`device/hisense/a6l/rom/release/BoardConfig-release.mk:29-30`).

### 2.6 One assumption in the log that the downstream driver contradicts (new)

`port-status.md:256-258` says: "`qcom_smd-regulator` votes the active set only, so what this kernel enables is
released while the processor sleeps".

- The first half is right: `drivers/regulator/qcom_smd-regulator.c:42-83` only ever writes
  `QCOM_SMD_RPM_ACTIVE_STATE`.
- The second half is contradicted by Qualcomm's own driver. `rpm-regulator-smd.c` (msm kernel, the driver family
  stock uses) says: "if an active set request is present, but not a sleep set request, then the active set
  request is used at all times".
  Source: https://android.googlesource.com/kernel/msm/+/android-5.1.0_r0.6/arch/arm/mach-msm/rpm-regulator-smd.c
- If that holds on this RPM, every RPM regulator the kernel still has enabled at the last suspend step stays on
  through vmin. From the installed device tree and the drivers, these are:

| Rail | Why it is still enabled at suspend | Evidence |
|---|---|---|
| PM660 S4 | `regulator-always-on`; codec I/O supplies enabled at component probe | DT; `sound/soc/codecs/msm8916-wcd-analog.c:847` |
| PM660 L13 (1.8 V) | `regulator-always-on` (hall sensor, amplifier logic, STK3338 I/O, Bluetooth I/O) | DT |
| PM660L L3 | STK3338 driver never releases `vdd`/`vio` in suspend | `kernel/stk3338/stk3338_a6l.c:16-19` |
| PM660 L11 (1.8 V) | LCD touch FT8719 has no reset pin, so the driver uses hibernate and keeps `iovcc` | `drivers/input/touchscreen/edt-ft5x06.c:1218-1226, 1356-1366` |
| PM660 L8 (1.8 V) | eMMC I/O supply is kept on for a non-removable eMMC (load set to 0) | `drivers/mmc/host/sdhci-msm.c:1542-1567` |

- Not held: PM660L L7 and L1, PM660 L10 (USB PHY: released by `qusb2_phy_exit` through `dwc3_core_exit`,
  `drivers/usb/dwc3/core.c:2493-2499`); mic bias (a DAPM supply, on demand); the Wi-Fi and Bluetooth rails when the
  radios are off; eMMC VCC.
- This also explains the t76 result: PM660 L19 and L1 were asked "on" in both sets in plain suspends and "off"
  in the sleep set in test suspends, with no difference (`:461-464`). Unloaded rails cost nothing either way.

Confidence: medium. The comment is from an older kernel of the same driver family; it has not been verified on
this phone's RPM. Stock keeps L13 on too (hall sensor), so the list is not in itself a difference from stock.

---

## 3. Ranked candidates

Estimates are for the average over a night at battery voltage. "Guess" means no measurement supports the figure.

### 3.1 E-ink clock minute wake-ups: 5.5 to 7 mA (measured)

- For: section 2.4. Largest real item. 60 full resumes an hour, each 1.5 s at about 220 mA.
- Against: none. It is the owner's feature, working as designed.
- Why each wake-up is so expensive: a full Android resume, DSI and bridge bring-up, a 0.74 to 0.85 s waveform,
  and a high awake current. The awake current is high partly because system sleep from idle is deliberately not
  enabled (`a6l-mpm-system-sleep.dtso:41-44`) and the three `*_ignore_unused` flags keep boot-time clocks and
  domains running while awake. The second point is a guess; the awake cost of the flags was never measured.

### 3.2 Gauge offset: 9 to 12 mA (not a consumer)

- For: section 2.2.
- What to do: stop quoting the meter's in-suspend figure as an absolute. Use the charge count over 10 h or more,
  checked against the recharge. Keep the meter for differences between test sets.

### 3.3 Suspended floor: about 6 to 10 mA, of which 3 to 8 mA is unexplained

Sub-candidates, most probable first. None is proven.

| # | Candidate | For | Against | Estimate |
|---|---|---|---|---|
| a | The hardware's own floor is higher than a plain phone's (e-ink subsystem, two touch controllers, key sensor, the unknown loads of PM660L L6 at 2.8 V, L14, the BOB) | L6 cannot be switched off without a restart (`:285-302`); stock leaves the same rails on (`:577-578`) | No stock sleep figure for this model exists | 0 to 5 mA, guess |
| b | Loads on the rails the kernel keeps voted through vmin (section 2.6): FT8719 I/O domain on L11 with its main supply cut by gpio74; STK3338, key sensor on L3 and L13 | Section 2.6; cutting gpio74 already gave 1.6 mA and gpio56+42 1.9 mA (`:238-240`), so partly powered modules do draw here | Stock keeps L13 on; hibernate currents of these parts are tens of microamps on paper | 0.3 to 2 mA, guess |
| c | Power domains left on by `pd_ignore_unused`, leaking at retention voltage | The flags are still on the command line | Tested on 25 Nov with no effect, but at a 100 mA floor with 3 mA of noise (`:2280-2286`); clocks cannot matter with the crystal off | 0 to 1 mA, guess |
| d | Pins that drive or pull high into parts whose supply is cut (I2C, I2S lines 6 and 7, TLMM 81, PM660L GPIO 11 and 12) | Outputs still high at suspend are listed as untried (`:241-243`); function pins were never in the pin test | No measurement | 0 to 1 mA, guess |
| e | A leak specific to the spare (water in the top of the box, dead earpiece) | Owner's report (`:2314-2315`) | No evidence either way | unknown |
| f | Radios | - | Airplane mode changed 0.4 mA (t61, `:247-250`) | under 0.5 mA on the SIM-less spare |

Not measurable from the notes: the cost of a registered SIM, Wi-Fi associated and Bluetooth on. Every night run
was in airplane mode on a spare with no SIM. On the main phone each modem or Wi-Fi wake-up will cost a full
resume at the awake current of 3.1.

---

## 4. Experiments, smallest first

### E1. One night with the e-ink clock paused (adb only; the owner only unplugs and replugs)

Splits the clock from the floor with the instrument that is trusted. It is the one measurement the log lacks.

1. Charge to a real `Full`. Airplane mode on, as in t93/t101.
2. `setprop debug.a6l.eink.lock_idle_min 3` (the test value used in t69; set it back to 0 afterwards).
3. Save `summary`, `history_all`, `a6l_fg`, `rpm`, `/proc/interrupts` before the unplug.
4. Unplugged 10 h or more. At the replug save the same files plus `a6l_sleep/kmsg`, then log the recharge every
   10 s to `Full` (the `t76-recharge.sh` method).
5. Read: average by charge count and by recharge, against 11.1 to 14.7 mA with the clock live.

- Expected if this review is right: 6 to 9 mA average, in-suspend reading still 20.0 mA.
- If the average does not fall by about 5 mA, the clock estimate is wrong and the floor is larger than stated.
- Bonus: with no minute cycle the kernel log ring holds the whole night, so the `A6L_MPM wake` lines and the
  interrupt counts name the 660 s wake-up.

### E2. Stock reference on the main phone (owner's hands, no risk to the port)

One night in airplane mode on stock Android 9: battery level and charge counter before and after over adb, and
whether stock runs a minute clock on the e-ink while asleep. This gives the target for this exact hardware and
decides candidate (a). If stock also sits near 6 to 8 mA, the floor is at parity and only the clock is left.
It also answers candidate (e) indirectly.

### E3. RPM sleep-set rotation on the rails of section 2.6 (needs a vendor image, so the owner's yes)

The meter already has the tool (`ab_rpm`, `a6l_sleepmeter.c:596-608`, used in v24). One line in `misc.txt`:
rotate plain suspends with PM660 L11 off in the sleep set (`ldoa:11`) and PM660L L3 off (`ldob:3`). One night
resolves each to about 0.05 mA.

- First pass attended and plugged, as for v24 (the L6 lesson, `:301`): check the LCD, both touchscreens, the
  proximity wake and the e-ink key after each kind of suspend.
- Do not include S4 or L8. L13 only attended, last, and only if the hall sensor wake has been tested first.
- In the same image, a read-only addition: print the regulators still enabled in the meter's own late-suspend
  callback. Today's report is taken in the prepare notifier, before the drivers release their supplies, so it
  over-lists.
- Fix if a rail shows: sleep-set votes in `qcom_smd-regulator` (off for rails not marked to stay on in
  suspend), or the consumer releasing its supply.

### E4. Retest the three boot flags at today's floor (needs a boot image, so the owner's yes)

The 25 Nov test could not see under 3 mA. A boot without `pd_ignore_unused` and `clk_ignore_unused`, one night,
judged by the meter's difference and by charge count. Also read the current awake with the screen off on both
boots: that is where the flags most probably cost, and it feeds straight into 3.1. The boot without the flags
booted and worked on 25 Nov (`:2292-2293`); sound was later shown not to depend on them (`:2243`).

### E5. Cheap changes to the clock's cost (no experiment needed to try, each visible in `profile`)

- `write /sys/power/sync_on_suspend 0` in init: removes 81 to 113 ms of each 1.5 s cycle, about 0.4 mA. The file
  exists in this kernel (`kernel/power/main.c:291-304`). Trade-off: no forced sync before each suspend.
- A faster waveform for minute updates (23 or 10 frames instead of 39): up to 0.3 to 0.5 s less per cycle,
  1 to 2 mA. Changes the look; already listed as the owner's choice (`:430-432`).
- Pause the clock sooner than 24 h, or at night. Owner's choice. Removes most of the 5.5 to 7 mA for those hours.

---

## 5. Already tried and ruled out (do not repeat)

| Tried | Result | Where |
|---|---|---|
| Airplane mode, Wi-Fi and Bluetooth off | 0.4 mA | t61, `:247-250` |
| ADSP kept awake by sound clocks | fixed in v20; ADSP sleeps with the screen off | `:170`, `:189`, `:211-226` |
| CDSP never started | does not block vmin | `:197-198` |
| APSS not reporting shutdown, crystal held by Linux votes | fixed v17 to v19 | `:53-60`, `:134-143` |
| `clk_`, `pd_`, `regulator_ignore_unused` removed | no change at the 100 mA floor (resolution 3 mA: see E4) | `:2280-2286` |
| Focus actuator gt9769 powered in suspend | fixed, no change | `:2285` |
| Front and rear touch resets, TPS65185 WAKEUP + VIN, camera 2.8 V low in suspend | no change | t60, `:238-240` |
| LCD supply enable gpio74 low in suspend | 1.6 mA, kept (`ab_always`) | `:238` |
| E-ink level shifter and power gpio56 + 42 low | 1.9 mA, kept (`ab_always`) | `:239` |
| PM660 L19 and L1 released in the RPM sleep set | 0.02 mA, nothing | t76, `:461-464` |
| PM660L L6 switched off | the phone restarts. Never again | `:285-302` |
| BOB mode | reads auto, as stock asks | `:507-509` |
| LCD bias LAB/IBB | already off in suspend | `:2308` |
| `mdss_ahb_clk status stuck at 'on'` | not a holder: vmin covers the suspended time | `:433-434` |
| `HS-PHY not in L2` | not evidence of a live PHY | `:586-588` |
| E-ink clock paused against live | under 0.5 mA on the in-suspend reading | `:554-556` |
| Backlight left on in suspend | fixed in v26; the meter checks every suspend | `:730-731` |
| 20 s stall entering suspend (`khugepaged`) | huge pages `madvise` since v32; no stall since | `:1043-1054`, `:1309` |
| Video session refusing suspend | fixed in v21 | `:650-655` |

---

## 6. Not determined

- The true suspended current. 6 to 10 mA is derived from two imperfect instruments; E1 narrows it.
- What stock draws asleep on this model (E2).
- Whether the RPM on this phone keeps active-set regulator votes through sleep (section 2.6). The downstream
  comment says so; nothing on the phone confirms it.
- What PM660L L6 and PM660 L14 feed.
- The state of any rail during vmin.
- The source of the 660 s wake-up and of the three 31 s awake gaps per night.
- Drain with a registered SIM, Wi-Fi and Bluetooth on.
- The current awake with the screen off on today's builds.
