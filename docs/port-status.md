# A6L port checklist

## System sleep on the spare — 27 Nov 2026

State of the spare: **boot `7bf19e79`** (`v18-combined`, since 11:25), **vendor `7492b603`**, after a failed flash
(`v16-combined`) and a revert through the recovery earlier in the morning. Stay-awake 15 still set by the owner.

- **`v16-combined` (MPM driver as a vendor module) boot-looped.** Flashed 08:21; the screen showed
  `CPUidle PSCI: failed to create CPU PM domains ret=-517` over and over and USB never came up. The owner forced
  the phone off and entered the recovery (Power + Volume-down); `v16-combined-revert` was written from there
  (08:39, verified read-back) and the phone is back on the v15 state. No log survived that boot.
- **Cause found in QEMU, not on the phone.** `kernel/mpm/test/qemu-mpm-test.py` boots the same kernel on QEMU "virt"
  with the same device-tree shape (MPM, mailbox, message RAM, PMIC arbiter through MPM pin 87, TLMM, PSCI domains;
  the Qualcomm blocks on plain RAM). With the upstream shape (MPM = parent power domain of the top PSCI domain) the
  PSCI domain driver, which probes at core_initcall, must wait for the MPM; its clean-up after `-EPROBE_DEFER` frees
  domains that are still referenced (`kobject_put` on freed memory from `device_link_release_fn`) and the boot
  hangs. The system domain is the first child of `/psci` here (overlay-added nodes come first), so the unlinking
  stops at the first node. Same hang with the driver built into the kernel (case `builtin-parent`): building it in
  was necessary but not sufficient. `cpuidle-psci` (a faux device in 7.2) could not be deferred anyway.
- **New shape: the MPM is a consumer of the system power domain** (`kernel/mpm/a6l-mpm-system-pd-consumer.patch`,
  `a6l-mpm-system-sleep.dtso`): the MPM node has `power-domains = <&a6l_system_pd>` and no `#power-domain-cells`;
  the driver hands the vMPM to the RPM from a power-off notifier of that domain. Nothing waits for the MPM except
  the PMIC bus, which probes right after it in the same initcall level, as today; the PSCI domains probe at 0.07 s
  as today, with one more level. The MPM device also keeps the system domain on at run time, so the state
  `0x42000343` is only reached in suspend.
- **Kernel relinked, not rebuilt** (`kernel/mpm/build-kernel-mpm.sh`): `CONFIG_QCOM_MPM=y` on the installed objects
  through an overlay mount (the installed build directory and the shared source are not modified). Rebuilt:
  `irq-qcom-mpm.o`, `configs.o` and the link. Release string and `vmlinux.symvers` identical, so the first-stage
  `sdhci-msm.ko` and every vendor module stay valid. Image `88d01eae`, pinned in `tools/Prepare-RomV2Boot.py`
  (`A6L_INSTALLED_KERNEL_VARIANT=mpm`). The 14 Oct build called `clang` through `PATH` with `LLVM=1`; any other
  spelling of the compiler recompiles the whole tree (and would drop the late/noirq + USB overlays that are only in
  the objects).
- **QEMU result for the new shape** (cases `builtin`, `builtin-wakeup`): the driver probes ("notified by its power
  domain"), the PMIC arbiter behind it probes, nothing stays deferred, and a test suspend (`pm_test=platform`,
  freeze) hands the vMPM over once (`a6l_power_offs` 0 -> 1) and resumes. QEMU has no OS-initiated PSCI mode, so
  the system domain is a stand-in there (`test/a6l_test_pd.c`); the PSCI domain code path is the one that boots
  on the phone today.
- **`v17-combined` flashed 09:32 and it boots.** `A6L_MPM: 96 pins, 1 mapped to the GIC, wake-up irq 15, notified by
  its power domain` at 0.84 s; PMIC arbiter at 1.28 s as before, power key, RTC, backlight, charger and ADC
  present, PMIC interrupts counted (they now go through MPM pin 87: the boot-time stray WLED interrupt dump names
  `qcom_mpm_chip` where it named `gic_chip`); PSCI domains at 0.07 s in OSI mode, CPU idle states in use, cpufreq
  on both clusters, amplifier and headset jack present; the same three clk-rcg2 warnings as on the v15 boot and
  nothing new. No suspend yet on this boot (plugged, stay-awake): system sleep itself is still untested.
- **The image.** Boot `bf93b7d1` (kernel `88d01eae`, DTB `3794e469`; command line and
  ramdisk as `cb7ccda2`), vendor unchanged (`7492b603`). Kits `v17-combined` and `v17-combined-revert` verified on
  the laptop, `flash-v17.sh` and `flash-v17-revert.sh` (from the recovery) there. The failed attempt's kits, vendor
  image and boot image are removed (WSL and laptop).
- **Limits of this step.** No `wakeup-parent` on the TLMM yet (hall sensor, e-ink key, volume-up do not wake the
  phone from system sleep; the power key, alarms, charger and USB plug do, through the PMIC); the emulated case
  with it passes, to add once this boots and sleeps. Modem and Wi-Fi wake through system sleep untested. The ADSP is
  awake (sound fix), which may keep the RPM from vmin even when the APSS shuts down. The first entry into
  `0x42000343` has never been run on the hardware: if the SoC does not come back, a forced restart is needed.
- **First sleep run on `v17-combined` (captures `t46-*`): the APSS now reports its shutdown to the RPM.** 44 min
  suspended in 55 suspends (the e-ink minute tick), no restart, woken by the RTC alarm and by the power key through
  the PMIC. RPM statistics: **`APSS shutdowns` 77** (0 on every image before), but `xo_count` 0 for the APSS, system
  vmin 0, vlow 0; ADSP awake (12 shutdowns, all in the first minute), MPSS asleep. Sleep current **72.4 mA**
  (67 to 83; 78.6 on v14, where the ADSP slept and the APSS did not shut down). The MPM wake-up interrupt never
  fired and there is no `A6L_MPM wake` line: the SoC never went low enough to need the MPM, the wake-ups came
  through the GIC. So the path works end to end (PSCI `0x42000343` accepted, hand-over, resume), and what keeps the
  current up is now on the RPM side: the APSS still holds its XO request while shut down, and the ADSP is awake.
- **Why the crystal is never released: hand-off votes of the RPM clock driver.** `clk-smd-rpm` requests every RPM
  clock at probe in the active AND the sleep set. A clock that a consumer prepares later gets proper votes; a clock
  nobody ever prepares keeps both for ever (the clock framework cannot drop them: no `.is_prepared`, prepare count
  0; `clk_ignore_unused` is not the reason). In the installed DT nobody uses `rf_clk1`, `ln_bb_clk1/2/3`,
  `div_clk1` (crystal buffers), `ce1`, `cnoc_periph`: all requested in the sleep set since boot.
  `kernel/rpmcc/a6l-rpmcc-sleep-handoff.patch`: two minutes after probe the sleep-set vote of the RPM clocks no
  consumer holds is dropped (active set untouched, pin-controlled buffers left alone), and one log line at suspend
  (`A6L_RPMCC: RPM clocks requested in the sleep set at suspend: ...`) names what is still requested. Not provable
  off the phone (QEMU has no RPM). Consumers that do hold a both-sets clock and will show in that line if they
  still hold it at suspend: `ipa_clk` (ipa2-lite, pinned on), `xo` (multimedia clock controller, second DSI PHY).
- **`v18-combined` flashed 11:25 and it boots.** The TLMM now probes behind the MPM and its users are all there
  (hall sensor and side keys at 1.21 s, both touch panels, light sensor, SD card detect, amplifier; the LCD touch
  interrupt counts); the PMIC arbiter comes at 0.96 s. No new warning against the v17 boot. At 121.8 s:
  `A6L_RPMCC: sleep-set hand-off vote dropped for 6 unused RPM clocks: rf_clk1 div_clk1 ce1_clk ln_bb_clk1
  ln_bb_clk2 ln_bb_clk3`. No suspend yet on this boot: the effect on the crystal is not measured.
- **The image.** Boot `7bf19e79` = `bf93b7d1` + that clock-driver change (kernel Image
  `586169fc`, 8 objects rebuilt, export CRCs unchanged) + `wakeup-parent` on the TLMM (DTB `e8d81c06`). QEMU cases
  `builtin` and `builtin-wakeup` pass on that kernel, with a key on a GPIO that has no MPM pin. Kits
  `v18-combined` and `v18-combined-revert` (back to the v17 boot) verified on the laptop, `flash-v18.sh` and
  `flash-v18-revert.sh` there. If the crystal is released for the first time, the wake-up will depend on the MPM
  for the first time too (its interrupt has never fired so far).
- **Run t50 on `v18-combined` (unplugged 11:56–12:47): crystal still never released.** 60 suspends counted,
  2956 s asleep, no restart, **69.8 mA** (66.9–75.7; 72.4 on v17). RPM: `APSS shutdowns=81`, `xo_count=0`, vmin 0,
  vlow 0 (`client_votes=0x87858785`), ADSP awake, MPSS asleep. Woken by the RTC alarm (59 interrupts, one per minute:
  the e-ink clock redraws and the e-paper rails go on and off each time) and by the power key (6); MPM interrupt 0;
  hall sensor, volume-up and e-ink key interrupts 0 (not known whether they were tried). At the first suspend:
  `A6L_RPMCC: RPM clocks requested in the sleep set at suspend: bi_tcxo rf_clk1_pin ipa_clk ln_bb_clk3_pin
  ln_bb_clk1_pin ln_bb_clk2_pin`. So two clocks hold the crystal (the `_pin` buffers follow a pin and are held on
  stock too). After the cable came back the phone suspended every 2 s for a while (screen off, e-ink redraw between
  two suspends), once with `alarmtimer: PM: failed to suspend: error -16`.
- **Who holds them (source reading; the user build has no root and no debugfs).**
  (a) `bi_tcxo`: the multimedia clock controller takes its `xo` input from the RPM clock, and `mmcc-sdm660.c` has
  a CRITICAL clock on it (`video_core_clk_src`, prepared at registration, reset parent = crystal): requested in
  both sets for ever. The second DSI PHY has the same reference; `gcc`, `gpucc` and the first DSI PHY use the fixed
  `xo_board`. (b) `ipa_clk`: `ipa2-lite` gets it with `devm_clk_get_enabled()` and runtime PM only lowers the rate.
  (c) Not in that line because it does not go through the clock framework: the RPM interconnect driver. An
  untagged bandwidth request counts for the active AND the sleep set, `qnoc-sdm660` has no `sync_state` (the
  boot-time maximum of every bus node is never released), and the RPM clock driver hands the five bus clocks off
  at maximum in both sets while `icc-rpm` only writes a rate that differs from its cache (0): every bus clock was
  requested at maximum in the sleep set.
  (d) Seen on the way: `rpmpd_power_off()` clears the enable in the active set only (the sleep-set level stays),
  and before `sync_state` every level is clamped to the maximum in both sets. Not changed, now reported.
- **`v19-combined` built and staged, NOT flashed** (commit `093d903`).
  Boot `903db5a0` = kernel Image `662f91f1` (11 objects rebuilt, export CRCs unchanged) + DTB `87a7ef9a`; vendor
  `3d6bc7c1` = `7492b603` with `ipa2_lite.ko` replaced.
  - `kernel/a6l-sleep-xo-consumers.dtso`: multimedia clock controller and second DSI PHY on `xo_board`. The crystal
    stays on whenever the application processor runs (cpufreq holds the active-only RPM clock).
  - `ipa2-lite`: core clock released in `suspend_noirq`, taken back in `resume_noirq` (parameter
    `sleep_clk_off`, default 1).
  - `kernel/rpmcc/a6l-icc-rpm-sleep-set.patch`: untagged requests go to the active set only; the sleep-set bus rate
    (0) is written at the first set. The active set is untouched (still at the boot maximum: lowering it without
    proper consumer votes would slow the memory bus).
  - `A6L_SLEEPSET` report at suspend, printed when it changes (replaces the `A6L_RPMCC ... at suspend` line):
    RPM clocks requested in the sleep set with what keeps each prepared (`a6l-clk-holders.patch`, `clk.c`), bus
    sleep-set rates and nodes holding a request (`icc-rpm.c`), RPM power-domain levels with the last sleep-set
    level sent and the `sync_state` flag (`a6l-rpmpd-report.patch`).
  - `build-kernel-mpm.sh` first rebuilds `clk.o`, `icc-rpm.o` and `rpmpd.o` unchanged and requires them
    byte-identical to the installed objects (they are): rebuilding these core files loses no 14 Oct overlay.
  - QEMU cases `builtin` and `builtin-wakeup` pass on `662f91f1` (they cover boot, MPM and suspend; the RPM
    drivers do not probe there). Kits `v19-combined` and `v19-combined-revert` (back to the v18 state) verified on
    the laptop, `flash-v19.sh`, `flash-v19-revert.sh`. Removed: v17 kits, v15 revert kit, `boot-mpm2`.
  - Risk to watch at the first sleep: with the crystal released the wake-up depends on the MPM for the first time,
    and the RPM has to bring bus clocks and crystal back before Linux resumes. A phone that does not wake needs a
    forced restart (Power 15 s) and the revert.
- **`v19-combined` flashed on the spare at 14:27, boots** (boot and vendor read back identical; data kept).
  First boot (`t52-kmsg-v19-first-boot.txt`, compared with the v18 first boot `t49`): no new kernel message of
  warning level or above; the only WARNING is the known `mdp_clk_src: rcg didn't update its configuration`. LCD on
  (DSI-1 enabled), e-ink bridge and panel probe and the rails cycle (the multimedia clock controller and the second
  DSI PHY now run from `xo_board`), touch, hall sensor and side keys registered. `ipa2_lite` probes, the modem
  attaches `rmnet_ipa0`. Wi-Fi connected. MPM: 96 pins, interrupt 14, count 0. `A6L_RPMCC` at 121.8 s: the six
  unused RPM clocks dropped, as on v18. No suspend yet (stay-awake 15, plugged), so no `A6L_SLEEPSET` line and
  nothing known about the crystal. The spare has **no SIM** (`gsm.sim.state` ABSENT): mobile data after a resume
  cannot be checked on it, only that the IPA clock comes back without an `A6L_IPA resume` error.
- **Run t53 on `v19-combined` (unplugged 14:36 to 16:03): 34.7 mA asleep, half of v18.** 107 suspends counted,
  5,129 s suspended, average **34.7 mA** (31.7 to 44.4; v18 69.8, v17 72.4). No restart, the owner reports that it
  woke correctly.
  - RPM: APSS shutdowns 115, `xo_count` 115, `xo_total` 5,142 s (19.2 MHz ticks): **the application processor no
    longer requests the crystal while it is down.** System `vlow` 0 and `vmin` 0 all the same: the SoC as a whole
    still never enters a deep sleep state, so the crystal itself is still running. The gain comes from the bus
    clocks (sleep rate 0 on all five), the IPA clock and the multimedia clock controller.
  - `A6L_SLEEPSET` (one line, never changed): clocks `rf_clk1_pin ln_bb_clk1/2/3_pin` only (buffers that follow a
    pin), every bus `sleep 0 kHz`, power domains `cx(on level 0 sleep 0)`, synced. Nothing left to release in what
    Linux requests from the RPM through clocks, buses and power domains.
  - Other RPM masters: MPSS asleep (5,510 shutdowns), **ADSP awake** (12 shutdowns, all in the first minute: the
    sound parameters `a6l_mclk_always_on=1` / `a6l_bclk_release=0`), **CDSP never started** (remoteproc disabled in
    the DT, no firmware in the port) and shown by the RPM with `active_cores=0x1` on every run. An awake master
    keeps the system out of vlow/vmin; whether a master that was never started also does is not known.
  - Wake-ups: RTC alarm 110 (once a minute, e-ink clock), power key 8. Hall sensor, volume-up and e-ink key
    interrupts 0 (not known whether they were tried). `qcom_mpm` interrupt 0: the wake reaches the GIC without it.
    No `A6L_IPA resume` error.
  - Unchanged: 2 s suspend loop after the cable came back (`alarmtimer ... error -16` 6 times); `mdss_ahb_clk
    status stuck at 'on'` at each suspend (112); qusb2 PHY usage count 113; LPI pads gpio4-7 rewritten after each
    resume, and the first playback after boot starts without its I2S clock for 0.7 s (pads read `2ca`), as on v17
    and v18.
- **`v20-combined` flashed on the spare 27 Nov 17:34, boots** (vendor read back `123a9fc9`, data kept; capture
  t55). Before the flash the owner reported that the sound worked on v19.
  - Codec: `A6L_MCLK on demand: boot hold 90 s, always on 0`; amplifier pad check took its reference
    (`A6L_TFA_PADS: watching gpio4-7 0d0 0d0 0d0 0d0`); the four sound modules loaded, headset jack registered.
  - Three clock warnings at boot against one on the v19 first boot (`mdp_clk_src` / `pclk0_clk_src: rcg didn't
    update its configuration`, display bring-up at 7 to 8 s). Not from v20: v15 and v17 boots also had three
    (t44 to t48), v18 and v19 one; it varies from boot to boot.
  - ADSP shutdown counter still 12 at 283 s, with the screen on. **Not judged yet:** with the screen on three
    sensors run (proximity, light, accelerometer) and the sensor hub is in the ADSP; AudioFlinger also lists
    two input threads out of standby with no record client. The driver prints nothing when it releases MCLK;
    the first `A6L_MCLK back on` line after a playback will tell whether it had been released.
  - **Sound on v20 works** (owner, 22:30, phone left 5 h at the lock screen, screen on, plugged, no suspend).
    Kernel: `A6L_MCLK back on` twice with 0 codec registers lost (0 of 5, 0 of 10), `A6L_TFA_OK` at each of the
    three starts, no `A6L_TFA_NOCLK` (v17 to v19 had one start without clock per session), no
    `codec MCLK not held`.
  - **The ADSP sleeps again once sound has been used:** shutdowns 12 -> 9857 -> 21598 -> 45430 within 90 s after
    the playbacks, screen on (about 380 a second, 10 s of crystal release per 30 s: short naps between sensor
    samples); vlow `client_votes` `0x87858785` -> `0x85818581`.
  - **NEW, open:** from the end of the boot hold (113 s) to the first playback (17967 s, the first unlock) the
    ADSP did not sleep at all (counter 12, 9 s of crystal release in 5 h), although MCLK had been released
    (`back on (0)` is only printed after a release). At 283 s AudioFlinger listed two input threads out of standby
    with no client; after the unlock there is one, in standby. Not known which of these kept it awake: an input
    stream opened at boot, or an ADSP state left by the boot hold that only a port start and stop clears. To
    find: restart, no sound, read the ADSP counter before and after the first unlock, then after a first sound.
- **Run t56 on v20 (28 Nov, 32 min on battery): not a sleep run, the phone never suspended.** 40 suspend attempts
  out of 40 were refused by the video core: `qcom-venus cc00000.video-codec: A6L venus: 1 session(s) open, staying
  powered` -> `pm_runtime_force_suspend returns -16` -> `PM: Some devices failed to suspend`. APSS shutdowns 0, meter
  0 counted suspends, about 230 mA at the moment the cable came back.
  - The session was a hardware H.264 decoder (`c2.v4l2.avc.decoder`) held by the gallery (`org.lineageos.glimpse`)
    since a video was viewed on 27 Nov 22:32: a paused player in a cached application. The port's venus driver
    cannot carry the firmware across a power-down (cold power cycle only) and refused to power down, and so to
    suspend, while any session was open. Old defect (venus prod2, 7 Oct), independent of v20.
  - The gallery was stopped by hand (`am force-stop`), the core then powered down (`cold suspend: firmware shut
    down`). Second run on v20 asked for: t57.
  - Seen in t56: with the screen off the ADSP sleeps for long stretches (4 shutdowns and 371 s of crystal release in
    6 minutes), vlow `client_votes` `0x85878581`; `A6L_MCLK back on` 4 times, 0 registers lost each time.
- **Run t57 on v20 (28 Nov, 08:07 to 09:57 on battery): the system reaches its deepest sleep state.**
  - Meter: 125 counted suspends, 6646 s asleep, **26.4 mA** average in suspend (25.9 to 34.7 in the history, one
    sample at 8.3). Sleep current so far: about 100 mA (24 Nov), 69.8 (v18), 34.7 (v19), 26.4 (v20).
  - RPM: **system vmin count 5889, 6431 s** (97 % of the time asleep; it was 0 on every earlier run); vlow 0 (vmin
    is the deeper state). APSS 188 shutdowns, each without the crystal. The ADSP woke 46 times in the whole run,
    the modem about once a second (no SIM), each for a short time: both spent 95 % of the run with the crystal
    released. The CDSP record is unchanged (`active_cores=0x1`, 0 shutdowns): a subsystem that was never started
    does not hold the system up.
  - Wake-ups now arrive through the MPM (`qcom_mpm` 121 interrupts, `A6L_MPM wake` lines), once a minute for the
    e-ink clock, and the power key 8 times. No restart, no `A6L_IPA resume` error, sound clock back 4 times with 0
    registers lost.
  - What the 26 mA are made of is not measured yet. Measured on 24 and 25 Nov at a 100 mA floor (3 mA of noise):
    airplane mode 7 mA less, Wi-Fi and Bluetooth off 4, e-ink clock off 5, LCD supply enable gpio74 low 4. Every
    wake of the e-ink clock also costs about 2 s at 240 mA a minute (8 mA averaged) on top of the suspend current.
  - Still there: while plugged with the screen off the phone suspends and wakes every 2 s (51897 to 52407 s, about 230
    cycles in 8 minutes), each cycle with `mdss_ahb_clk status stuck at 'on'` and a `clk_branch_toggle` warning.
- **`v21-combined` FLASHED on the spare, 28 Nov 20:46, boots** (`t58` = v20 log before the flash, `t59*` = first boot).
  Kit and revert kit intact before the flash, vendor `0feca730`, no data wipe. First boot: the five modules load, the
  meter reports `A/B test with 5 pin set(s)`, venus boots its firmware and cold-suspends as on v20, 1 kernel warning
  against 3 on the v20 first boot, no kernel message of level 4 or lower that v20 did not have.
  - **The ADSP awake from boot to the first unlock is not the sound path.** With the phone left locked and silent:
    `A6L_MCLK off (0)` at 114.1 s (the boot hold ends as designed), no `A6L_BE` line (no back end started at boot),
    every AudioFlinger thread in standby, and the ADSP master still at 13 shutdowns, awake since the codec probe.
    A first sound made from adb at 511 s (`try-v21-first-sound.sh`, one test notification): `A6L_MCLK back on (0): 0
    of 5 codec registers had lost their value`, `A6L_BE start` then `stop` for TERT_MI2S_RX and LPI_MI2S_RX_0,
    `A6L_MCLK off (1)` at 516.4 s, and the ADSP still at 13 shutdowns a minute later. So a sound does not free it:
    the v20 reading ("sleeps once a sound has played") was wrong, the event was the first unlock.
  - What is using the ADSP meanwhile: the sensors. They are served by the ADSP (SMGR over QMI: BMI160, AK09918), and
    with the screen on and the lock screen showing three stream: accelerometer at 15 Hz (`FaceDownDetector` and
    `WindowOrientationListener` of the system server), proximity at 50 Hz and light at 5 Hz (SystemUI's lock screen).
    This is the framework's normal use with the screen on, and the screen is on only because stay-awake is set for
    the tests. Not proven yet: read the active sensors and the ADSP counter once the phone is unlocked (on v20 the
    ADSP slept after the unlock with the screen still on, so the lock-screen proximity at 50 Hz is the likely holder).
    It does not concern the sleep current: with the screen off the sensors stop and the ADSP sleeps (run t57).
    Confirmed on 29 Nov: unlocked, screen on, only the accelerometer streaming, the ADSP shuts down about 390
    times a second. Closed, not a defect.
- **Run t60 on v21 (28 Nov 22:26 to 29 Nov 07:46, unplugged, `t60-*`): the owner's hand tests pass, the sleep
  current is 27 mA and the tested pins explain 3.5 mA of it.**
  - Owner: sound, video and camera "seem to work properly". In the logs: two playbacks with 0 codec registers
    lost; a clip recorded at 22:25 with the hardware encoder (`c2.v4l2.avc.encoder`, 12 Mbit/s, 15.9 MB); the
    gallery viewer open across a 22 s screen-off, a new decoder session after it, then the gallery left in the
    background with a `c2.v4l2.avc.decoder` still registered the next morning. That is the state that refused all
    40 suspends of run t56 on v20; here the phone suspended all night. The `A6L venus: system suspend with N
    session(s) open` line itself was not captured: the kernel ring (1 MB, `klog=1`) holds the last 8 minutes of
    awake time and the laptop capture only runs while plugged.
  - Meter since boot: 612 counted suspends, 32157 s asleep, 27.1 mA on average, system vmin 31439 s (98 %), no
    restart, battery 99 % to 95 %. The e-ink clock woke the phone 617 times, about 1.3 s awake each.
  - Pin sets, about 100 suspends each: none 27.5 mA; gpio74 (LCD supply enable) 25.9 (**1.6 mA less**); gpio56 + 42
    (e-ink level shifter and power) 25.6 (**1.9 mA less**); gpio66 (front touch reset) 27.9; gpio65 (rear touch
    reset) 27.8; gpio80 + 2 + 51 (TPS65185 WAKEUP, VIN, camera 2.8 V) 27.6: nothing. About 24 mA are elsewhere.
  - Outputs still high at suspend and not tried: TLMM 6 and 7 are the speaker amplifier's I2S data lines (pin
    function, not a supply), PM660L GPIO 11 and 12 are unused in the stock device tree, TLMM 81 has no user in the
    stock device tree. None is a supply enable: the pin test has nothing left to try.
  - Still there: the 2 s suspend loop while plugged with the screen off (153 `mdss_ahb_clk status stuck at 'on'`
    in the last 8 minutes of log).
  - Removed: kits `v20-combined-revert` and `v19-combined` on both machines (`cleanup-after-v21.sh`).
- **Run t61 on v21 (29 Nov 08:02 to 09:13, unplugged, airplane mode on from 08:02:33): the radios are not the
  drain.** 74 suspends, 4040 s asleep, 26.7 mA on average (27.1 mA in the night run with Wi-Fi, Bluetooth and the
  SIM-less modem on); plain suspends 27.35 mA against 27.54. The modem master did not wake once during the run.
  The 7 mA (airplane) and 4 mA (Wi-Fi, Bluetooth) measured on 24 and 25 Nov at the 100 mA floor no longer hold.
  - What is left is static. Read back from the PMICs just before a suspend, with no driver asking for them
    (on from boot): PM660L L6 at 2.8 V, PM660 L14 at 1.8 V, PM660 L19 at 3.2 V (radios off), PM660 L1, and the
    bucks. PM660L L6 is the LCD panel's analog supply on stock (`mdss_dsi` `vdda-3p3-supply`); no device of this
    port's device tree uses it, nor L14. The BOB (3.3 V buck-boost) is not described either and its state is
    not known.
  - Stock votes every RPM regulator in both sets (`qcom,set = <3>`); `qcom_smd-regulator` votes the active set
    only, so what this kernel enables is released while the processor sleeps, and what the bootloader left on
    is not.
- **`v22-combined` FLASHED on the spare, 29 Nov 09:51, boots** (`t62` = v21 log before the flash, `t63` = first
  boot). The meter announces `3 pin(s) ... low in every suspend (ab_always=74,56,42)` and `1 PMIC rail(s) in the A/B
  test (ab_rails=pmic@3/l6)`; the new `a6l_einklock` runs and draws the lock picture and its minute frames; no new
  kernel warning against the v21 first boot (1 and 1), no module load problem, no denial for the new properties.
  `debug.a6l.eink.lock_idle_min` set to 3 for the attended test of the pause rule (cleared by a reboot; to set
  back to 0 before the current run). No suspend has run on v22 yet: LCD, touch and e-ink after a wake-up, the
  pause rule and the current with L6 off are all still to check.
- **v22 FAILS: the phone restarts at its first suspend (29 Nov 10:05 to 10:28, on battery, `t64-*`).** The owner
  unplugged at 10:05:07, unlocked at 10:05:14 and left the phone. Android's battery history (kept on disk) shows 11
  boots in 23 minutes, one every 2 minutes (time set at 10:07:18, 10:09:29, 10:11:31 ... 10:25:30, 10:28:00): each
  boot shows the lock screen, and the restart comes about 60 s later, which is the screen timeout, so at the first
  suspend. The e-ink time the owner saw advancing was the lock picture redrawn at every boot: the 24 h pause rule
  was never reached and is still untested on the phone.
  - The 12th boot did not restart: it froze 0 to 39 s after its lock screen came on at 10:28:21 (LCD on showing
    10:28, e-ink grey with speckles = the first lock picture interrupted, kernel not answering on USB: the laptop
    saw a high-speed device that never returned its descriptor). No suspend had happened in that boot, so this is
    a different event; whether it is v22 or the old hazard of an e-ink update during an LCD power change at boot
    is not known. The watchdog did not end it; the owner forced a restart at 10:38 (PM660 power-off reason:
    power key).
  - Nothing of the 11 restarts survived (the forced restart lost memory: marker 0xffffffff, 0 crash records).
    v21 went through about 690 suspends without a restart. What v22 does at a first suspend that v21 did not:
    gpio74, gpio56 and gpio42 low together (v21: one set at a time), and in the suspend-prepare report the
    regulators' `get_mode`, the parent name and two reads of the BOB block (0xa046, 0xa008). The rail test
    (PM660L L6 off) only comes at the second suspend. Which one it is: not known.
  - The phone stays on v22 for now, plugged with the screen on (it does not suspend then). The owner does not want
    the v21 revert: the next version goes on directly.
- **v22: it is the SECOND suspend that takes the phone down, the one that switches PM660L L6 off (29 Nov 21:59,
  attended, on USB, `t65-*`).** The "first suspend" of the entry above is corrected here. The owner pressed the
  power key to put the plugged spare to sleep; the laptop's USB log gives the sequence: 21:59:51 the phone leaves
  USB (first suspend), 21:59:59 it is back and enumerates twice (resumed: the kernel is alive), 22:00:00 it is gone
  for good, 22:00:32 the next boot is on USB. The meter's test order is fixed: suspend 1 plain (with gpio74, gpio56
  and gpio42 low), suspend 2 with L6 off. So the three pins cut together and the new report lines passed a suspend;
  the phone went down when L6 was switched off (or within the second after).
  - The morning's loop fits: lock screen at hh:mm:50, screen off 60 s later, first suspend, the e-ink clock's minute
    wake-up at :00, second suspend, down, next boot's clock set at :30. That is why the period was exactly 120 s.
  - PON registers after it (`t65-pon.txt`): PM660 PON_REASON1 0x10 (USB), OFF_REASON 0x40 (fault sequence),
    FAULT_REASON1 0x01 (GP_FAULT0); PM660L OFF_REASON 0x40, FAULT_REASON2 0x08 (FAULT_N). This is the same
    signature as any PS_HOLD drop on this port while the PM660 alone is set to warm reset (the `a6lwarm` test of
    26 Nov): it says the SoC reset itself or the kernel restarted, and cannot tell a panic from a supply loss.
    Memory was lost again (marker 0x37ce3641), no crash record. The live log capture had reached its 8 h limit at
    17:54, so there is no kernel log of the event; it runs again.
  - Stock never switches L6 either: `pm660l_l6` has one reference (`mdss_dsi` `vdda-3p3-supply`) and no supply
    entry names it, so it stays as the bootloader left it. **PM660L L6 must stay on; its test is dropped.** What
    hangs on it is not known.
- **`v23-combined` FLASHED on the spare (30 Nov 10:15) and it sleeps without restarting, plugged (t68).**
  - Boot (t67): meter line `ab_always=74,56,42`, `warm_both=1`, both PON regmaps found, PM660 PON 0x11 / OFF 0x80
    (clean restart), e-ink lock clock running. The LCD touch (`edt_ft5x06 1-0038`) failed its first probe at 8.4 s
    (`touchscreen probe failed`, right after an `rcg didn't update` warning of the DSI pixel clock) and probed at
    9.0 s; never seen in the earlier first boots; both touch inputs present. 3 `clk-rcg2` warnings, as in the v17,
    v20 and 29 Nov 22:00 boots (1 in v18, v19, v21, v22).
  - Sleep while plugged (t68, SLEEP key over adb at 10:21:23, read at 10:32): 11 suspends of 58-59 s, one per
    e-ink minute, 619 s asleep of 635, uptime continuous (787 s at 10:31:58), the three pins cut in all 11, lock
    frames 1-11 `OK`. No 2 s suspend loop this time. `mdss_ahb_clk status stuck at 'on'` once per suspend, as on
    v21. Plugged, so no current figure.
  - adb while it sleeps plugged: the phone enumerates for 1-2 s at each minute wake-up; `adb wait-for-device`
    followed at once by `input keyevent 224` catches it (`t68-wake-read.sh`); a plain retry loop does not.
  - **Unplugged run t69 (30 Nov 10:48:57 -> 15:01:10, 4 h 12 min, airplane mode, no SIM): no restart, about
    20 mA asleep.** 48 suspends counted, 15,634 s asleep (Android: 1 min 51 s awake of 4 h 12 min), the three pins
    cut in every one, `system vmin` 55 times for 15,635 s. The last 32 samples (11:00 -> 15:01) read 19.5-20.5 mA
    but one (137.7 mA at 13:23, taken during a wake-up): median 20.0 mA, time-weighted mean without that sample
    20.1 mA (with it 25.4; the meter's own `avg_ua` 24.6 includes the plugged part). v21: 27.1 mA plain, 26.7 in
    airplane mode. The pins were worth 3.5 mA in the v21 A/B; the other 3 mA or so is not attributed: in this run
    the e-ink clock was paused from 10:53 (no minute wake-up), and the samples from before the pause fell out of
    the 32-entry history. No independent check: the gauge has no charge counter and the level stayed at 99 %
    (4,334 -> 4,324 mV).
  - **The 24 h rule works** (test value `debug.a6l.eink.lock_idle_min 3`, set back to 0 after the run): 10:53:00
    `unused for 0.1 h (no wake-up, no charger): clock paused, last picture says when it was updated`, frame 32
    shown; then no minute wake-up; at the replug `in use again (Android awake or charger): clock live`, frame for
    15:01 and the 15:02 minute frame `OK`. One `WARN timerfd_settime: Operation Canceled` at the resume (the timer
    was armed again by the next pass; to tidy). The real 24 h value is untested as such.
  - With the clock paused the phone still wakes every 660.5 s (11 min) for about 1 s; the source is not
    identified (Android reports `Wakeup reason unknown` 47 times). LCD touch works (82 touch frames counted before
    the run).
  - **Warm reset on both PMICs: tried, memory is still lost (t70, 30 Nov 15:18, `adb reboot a6lwarm`, plugged).**
    Back on adb in 28 s. `memory kept across the last restart: no (marker 0x3e4c3e43)`, pstore empty. Same record
    as with the PM660 alone on 26 Nov: PM660 PON_REASON1 0x10, OFF_REASON 0x40 (fault sequence), FAULT_REASON1
    0x01 (GP_FAULT0), WARM_RESET_REASON1 0x00; PM660L OFF_REASON 0x40, FAULT_REASON2 0x08 (FAULT_N). So the
    PM660L setting was not the cause: with the PM660 on warm reset the PS_HOLD drop ends in a PM660 fault and a
    power cycle, whatever the PM660L is set to. Cause unknown; a crash still leaves no log. The write did reach
    the PM660L: its PS_HOLD_RST_CTL reads 0x01 after the restart (0x04 before; CTL2 0x00, so disabled as before
    and without effect on a normal restart or power-off), which also shows the boot loader does not rewrite it.
  - LCD touch (`edt_ft5x06 1-0038`) failed its first probe again at this boot (9.2 s) and probed 0.6 s later: 2 of
    2 v23 boots, 0 of the 9 earlier first boots kept, same kernel. Both boots had the `pclk0_clk_src` warnings
    just before (so did three earlier boots without the failure). Touch works afterwards.
- **t80: 21.3 h unplugged on v25 (2 Dec 20:54:17 -> 3 Dec 18:12:40, airplane mode, e-ink clock live); t81: the
  lit black LCD explained.**
  - No restart (uptime continuous, 83,234 s); 1,324 suspends; `system vmin` 1,401 times, 75,275 s.
  - **Charging status: fixed.** At the replug: battery "Charging", charger "Charging", Android status 2.
  - **Drain: 14.7 mA average by the charge count** (3,586 -> 3,272 mAh in 21.31 h; v24 in t76: 14.2 mA). Current
    in suspend 20.6 mA by the sensor (v24: 20.1; same offset). **No measurable gain from v25**: the expected
    0.5 mA is below what a charge count in steps of 1 % can show, and the run includes the two minutes with the
    backlight on. Percentage 100 -> 91 in nine steps, Android saw each.
  - Time out of suspend per e-ink minute: p10 1,406, **median 1,495**, p90 1,653 ms (v24 in t76: 1,819). The
    1,287 ms of the plugged test was at 31 degrees; at 18-21 degrees the waveform takes 848 ms instead of 742.
  - Profile over 1,383 cycles: `sync_filesystems` about 113 ms per suspend (one sample of 5,101 s is a fault of
    the profiler: a start with no end, the 84 minutes awake before the unplug; to fix), sleep meter resume 31 ms,
    device suspend 21 ms, device resume 21 ms.
  - **The lit black LCD (2 Dec 20:54:22 -> 20:56:24): the backlight stayed on while Android and the kernel had
    the LCD off.** The four suspends of that period took 64-65 mA instead of 20 (meter history); Android's log
    shows the same screen-off sequence as the next one, which went well. What preceded it: e-ink key presses
    (20:53:46-59, phone asleep on the e-ink side), unplug 20:54:17, power key 20:54:21.3 (wake-up + switch back
    to the LCD, so the appearance change runs: `configuration_changed` and activity restarts are in that window
    only), power key again 1.1 s later. **Cause, from the code (`a6l_dualux.c` `enforce_backlight`, composer
    patches 0002/0003), not reproduced:** during the appearance change the daemon holds the backlight off
    (`bl_power` 4) and unblanks it itself when the change is done, if "Android is awake". Awake is read from the
    LCD connector's DPMS, which stays "On" for the 0.3-0.5 s between Android's decision to sleep and the end of
    the composer's power-off; the composer has already blanked and will not do it again. An unblank that falls
    in that window lights the backlight (at the stored 21 %) on a panel that is going off, and nothing blanks it
    until the next wake-up. Pressing power a second time one second after waking on the sleeping e-ink side
    hits that window, because the appearance change takes about a second. Old code (September), not v25.
    **Fix to make:** in the daemon, Android asleep on the LCD side with `bl_power` not 4 = blank it and log it.
  - One isolated suspend at 111 mA (2 Dec 23:20:32, 30.7 s, no Android event): not explained.
  - **Plugged but draining after a boot with the cable in (old, also on v24):** between the v25 boot and the
    unplug (19:07 -> 20:54, awake 84 minutes with stay-awake) the battery lost 171 mAh (3,757 -> 3,586) while
    the charger said "Full" and the type was SDP; the current read -80 to -200 mA. The v24 boot shows the same
    current (-155 mA). After a real plug-in the USB port carries the phone (-9 mA, 2 Dec 12:05-15:51). Probably
    the input current limit left at its boot value: to read at the next reboot (`current_max`). Consequence:
    **the "100 %" of this run was a battery really at about 94 %** (the full reference follows the battery
    while the charger says "Full"), so the percentages of t80 are about 6 % optimistic at the top.
  - At the replug the charger reports the laptop port as DCP and takes 0.9-1.0 A (`current_max` 1.05-1.125 A,
    VBUS 4.7 V); on 2 Dec the recharge on the same laptop ran at 250 mA. Not looked into.
  - Recharge log started 18:16 (`t80-recharge.sh`).
- **`v25-combined` FLASHED on the spare (2 Dec 19:05, boot 19:06:48) and judged plugged (t78, t79).**
  - Flash: launcher 0, `FLASH_OK`, booted, no module load problem; first-boot warnings 3 -> 1 (the one left is
    `mdp_clk_src: rcg didn't update its configuration` at display start, already there on v24).
  - **Charging status: fixed for "Full"** (battery "Full", charger "Full", Android status 5 at 100 %; v24 said
    "Not charging"). "Charging" during a recharge: to be seen after the next unplugged run.
  - **21 plugged sleeps, no restart.** The silent part of each resume went from 0.34-0.35 s to 0.02 s; the rear
    touch's resume callback takes 8 ms. Time out of suspend per e-ink minute: **median 1,287 ms** (min 190,
    max 1,405) against 1,819 ms on v24 (t76, unplugged): 0.5 s less. Both touch drivers bound (1-0038 LCD,
    3-0038 rear), no error message; **touch by hand not tried yet (the owner).**
  - **Profile of the 21 cycles (mean per cycle):** entering suspend 91 ms, of which `sync_filesystems` 81 ms;
    device suspend 22 ms; `dpm_resume_early` 33 ms, of which **the sleep meter's own resume 31 ms** (to
    lighten in the next image); `dpm_resume` 20 ms (rear touch 8, 4-000c 6, the amplifier 2-0034 6, USB 4).
    The kernel takes about 0.17 s of the 1.29 s; the rest is the e-ink update (`a6l_epdd` 1.21-1.23 s).
  - **Test method changed:** asleep and plugged, the spare is on the laptop's USB about 1.1 s per minute and in
    half of the wake-ups the first enumeration fails (`device descriptor read/64, error -71`: 13 in 20 minutes,
    0 in 25 minutes on v24), which leaves adb 0.1-0.9 s. `adb wait-for-device` followed by a command no longer
    gets through (t79 gave up after 15 minutes); sending the WAKEUP key without pause does (`t79-catch.sh`:
    first minute). That the phone leaves the USB bus at each suspend is older than v25.
  - Plugged, only 13 of the 21 suspends reached `system vmin` (761 of 1,194 s); to compare unplugged.
  - Next: unplugged run t80 (`t80-before-run.sh` done at 19:30, `t80-read.sh` after the replug).
  - **By hand (the owner, 2 Dec evening): both touchscreens work after a wake-up.**
  - **NEW, not explained: LCD lit but black.** Unplugged asleep; about 5 minutes later the owner found the LCD
    backlight on with a black picture. Unlocking and locking again put the backlight off. Not reported on
    earlier images (nobody looked at the phone during t76). Not read at the time: the phone was left unplugged
    for the night. After the replug `t81-capture-backlit.sh` saves what survives the night: Android's battery
    history (screen on/off, brightness, plug), the meter's history (a backlight left on in suspend shows as
    100 mA or more in those suspends, and awake periods show as gaps), logcat if it reaches back. The kernel
    log ring (about 1 MB, 6-7 h of minute cycles) will no longer hold the moment. Not known: whether Android
    held the screen in its "doze" state (lit, black) or the backlight stayed on behind a screen Android
    believed off; whether v25 has anything to do with it.
- **`v25-combined` BUILT AND STAGED (2 Dec 11:40; commit `c8cd127`).** Vendor `f1d55d0b` = v24
  `c5ec0742` with four files replaced; boot stays `903db5a0`. Revert kit `v25-combined-revert` goes back to v24.
  - `pmi8998_fg.ko` `4ed558e5`: the charger's status is read when asked (`a6l_fg_status`), looked at again 3 s
    after a charger event, and an event is sent when it changes; `a6l_fg` shows `status_refreshed`. Why: the
    charger notifies when the cable comes in, while it still reads "charging disabled", and not when charging
    starts a moment later; the copy stayed "Not charging" for the whole recharge of 2 Dec.
  - `edt-ft5x06.ko` `87be0d9a` (`kernel/a6l-edt-ft5x06-resume-async.patch`, third touch patch): the rear
    touchscreen (`edt,edt-ft5406`, reset pin, so the driver's power-off mode) was powered up in every resume
    and the resume slept 300 ms: the silent 0.34-0.35 s of each resume in t76. Now the resume returns after
    releasing the reset; the wait, the register restore and the interrupt enable run in a work item 300 ms later
    (`a6l_resume_async`, default on, 0 = as before); a suspend that comes first cancels it and powers the
    controller off as it is. The LCD touch (FT8719, no reset pin) never waited and is not changed.
  - `a6l_sleepmeter.ko` `86d3ec16`: `a6l_sleep/profile`, from the power tracepoints (`suspend_resume`,
    `device_pm_callback_start/end`, found by name with `for_each_kernel_tracepoint`): per phase and per device
    callback of 3 ms or more, total, mean, longest, count.
  - `misc.txt`: `a6l_sleepmeter.ko klog=1 ab_always=74,56,42` (the two RPM test sets are out).
  - One e-ink minute wake-up in t76 (1.75 s out of suspend): kernel resume 0.40 s (0.35 s of it the rear touch),
    then 0.12 s until the e-ink daemon starts, DSI bring-up 0.19 s, VCOM 0.12 s, rails on 0.79 s (the REGAL
    waveform, 848 ms at 20 degrees), suspend 0.02-0.11 s. Expected gain of v25: 0.34 s per wake-up, about
    0.5 mA on average, and 0.3 s on every screen-on. The larger part is the waveform: a faster mode ("fast", 23
    frames instead of 39, fewer greys; or A2, 10 frames, black and white) would change how the clock looks:
    the owner's choice, not done.
  - `mdss_ahb_clk status stuck at 'on'`: left alone. `system vmin` covers all the suspended time, so the clock
    is not what holds the current.
  - To check after the flash (`look-v25-boot.sh` = t78, `t79-sleep-v25.sh`): battery status equal to the
    charger's; rear and LCD touch work after a wake-up (the owner, by hand: e-ink side touch); the profile; the
    time out of suspend per minute (v24: median 1,819 ms). If a touchscreen misbehaves: `flash-v25-revert.sh`.
- **Recharge after t76 (2 Dec 10:39 ->, logged every 10 s): the smaller drain figure is the right one.** After
  60 minutes 200.9 mAh had gone into the battery by the current and 194 mAh by the charge count (battery SoC
  92.96 -> 98.08 %, 0.9 % short of the value at the unplug, current tapering from 250 to 165 mA at 4.40 V): the
  whole recharge will be about 235-245 mAh, against 221 mAh used by the charge count and about 420 mAh by the
  current sensor and coulomb counter during the run. So at 20 mA of discharge the current reading is about
  12 mA too high (at 200 mA of charge it agrees with the charge count within 3 %), **the run really took about
  14-15 mA on average, half of it the e-ink clock's minute wake-ups, and the phone asleep takes about 7-8 mA.**
  All sleep currents measured since 24 Nov (27 mA on v21, 20 mA on v23/v24) carry this offset; differences
  between them stand.
  **Final (charger "Full" at 12:05:28, 86 min; `t76-recharge-split.sh`):** 254.2 mAh in by the current, charge
  count 3,532 -> 3,769 mAh (+237; 12 mAh above the 3,757 of before the run, so 225-241 mAh to get back to the
  start: 14.4-15.5 mA over the 15.6 h). Then 227 minutes full, plugged, screen on: the current read -9.2 mA
  throughout (-34.7 mAh) while the charge count moved by 1 mAh: at zero current the reading is about 9 mA on
  the discharge side. v24 said "Not charging" from the first to the last sample (Android status 4 at 100 %,
  charger "Full"): the v25 fix.
- **t76: 15.6 h unplugged on v24 (1 Dec 19:01 -> 2 Dec 10:37, airplane mode, Wi-Fi off, e-ink clock live).**
  No restart (uptime continuous), 950 suspends, 983 e-ink frames, none failed.
  - **The battery percentage now follows the discharge: 100 -> 94 %**, one step at 20:06, 23:01, 02:02, 04:41,
    07:13, 09:37; Android's battery history has the same steps at the same minutes (the change events work).
    The gauge's monotonic SoC stayed at raw 0xff for the whole run (word 94 = ff ff ff ff) while the battery SoC
    fell 0xfd31 -> 0xee15, and FULL_SOC (word 93) kept following the battery SoC on battery too: that is why the
    stock value never moved. 815 memory reads, 0 retries, 0 errors; no reading rejected, the voltage bound never
    used.
  - **Releasing PM660 L19 or PM660 L1 in the RPM sleep set changes nothing:** plain 20.12 mA (314 suspends,
    17,920 s), L19 released 20.10 mA (317, 18,308 s), L1 released 20.10 mA (317, 18,077 s); medians 20.02 mA for
    all three. 320 test requests each, 0 errors. Not verified: that the rails really dropped (the RPM may keep
    them for another master). `system vmin` covers the suspended time (54,546 s of 54,626 s).
  - **Two measures of the drain disagree.** The current sensor reads 20.1 mA asleep (that alone is about 305 mAh
    over the 15.1 h asleep, before the 32 minutes awake). The gauge's charge count fell 3,757 -> 3,536 mAh:
    221 mAh, 14.2 mA on average over everything (Android: "Discharge: 223 mAh", same source). One of them is off
    by 6 mA or more. An offset of about 9 mA in the current reading (it shows 8.3-8.8 mA of discharge asleep
    while "full" and plugged) would make the two agree: about 11 mA asleep plus the clock's wake-ups. The
    recharge after t72 (at least 315 mAh for 19.6 h) does not settle it. Logged recharge running from 10:39
    (`t76-recharge.sh`, `t76-recharge.log`: current, charge count and battery SoC every 10 s).
  - The gauge's coulomb counter (CC_SOC, words 95/96, full scale 0x3fffffff) sides with the current sensor, as
    it must (same sensor): 0x370df210 at 18:27 -> 0x30296a83 at 10:38 = 10.77 % (about 420 mAh at the gauge's
    3,913 mAh, 26 mA on average), against 5.97 % for the battery SoC over the same time. Between two readings
    with the screen on (18:17 -> 18:25) the two agree (0.18 % and 0.20 %). So the gauge's own algorithm, which
    corrects the count with the battery voltage, discards 45 % of what the sensor counted at low current. The
    voltage agrees with the smaller figure (4,365 -> 4,287 mV at rest, about 6 % at the top of a 4.4 V cell).
  - Awake share: 1,853 s between suspends (about 1.9 s per e-ink minute) at 219 mA on average (median 206) =
    113 mAh = **7 mA on average for the e-ink clock's minute wake-ups**, where a sensor offset hardly matters.
    If the charge count is right, that is half of the whole drain and the phone asleep takes about 7 mA.
  - First 11 minutes of the recharge (10:39-10:50, screen on, 500 mA port): 38.5 mAh into the battery by the
    current, +27 mAh by the charge count (battery SoC 0xedfc -> 0xefda, which was still falling during the first
    minute): the battery SoC is slow in this direction too, so no verdict before the recharge is complete.
  - By the charge count: 0.38 % per hour, about 11 days from full to empty in airplane mode with the e-ink clock
    running. By the current sensor it would be about 6 days.
  - Seen at the replug: `qcom-battery` says "Not charging" while `pm660-charger` says "Charging" and current
    flows into the battery (Android: status 4, USB powered). The gauge driver keeps the charger's status from
    its last notification (base driver behaviour, not changed in v24); to fix: read the charger's status when
    asked.
  - BOB registers in this report: `00 0d 00 0d 00 02 80 ...` (mode still 2). `mdss_ahb_clk status stuck at 'on'`
    154 times in the kept part of the kernel log.
- **`v24-combined` FLASHED on the spare (1 Dec 18:16, with the owner's yes); boot and plugged sleeps good
  (t74, t75).** Judged on battery by t76, above (totals before it in `t76-summary-before.txt`,
  `t76-a6l_fg-before.txt`, read with `t76-read.sh`).
  - Boot: no module load problem, same warning counts as the v23 first boot, LCD touch probed at once. Gauge
    memory reads work (73 reads, 0 retries, 0 errors). Percentage 100 while "full" (v23 showed 99: raw 0xff).
  - Gauge values while "full" and plugged: monotonic SoC raw 0xff, MONOTONIC_SOC word 94 = ff ff ff ff, battery
    SoC 0xfde3 -> 0xfd5e in 10 minutes (99.17 -> 98.97 %; the battery gives 85-155 mA with the screen on while on
    a 500 mA port), and FULL_SOC (word 93, bytes 2-3) follows the battery SoC down (0xfde2 -> 0xfd63) although
    nothing writes it from this driver. So the battery SoC does integrate, and the gauge itself keeps its "full"
    reference glued to it; whether that goes on once the charger is gone is what t76 shows.
  - t75 (18:18-18:25, plugged, Wi-Fi on for the test): 10 suspends (4 plain, 3 with PM660 L19 released, 3 with
    PM660 L1 released), no restart; RPM handle found, both items primed, 3 test and 3 plain requests each, 0
    errors. Wi-Fi was still associated and scanning afterwards; the LCD came back (also on the owner's power
    key press after an L1 suspend). Currents while plugged: 8.45 / 8.41 / 8.51 mA: no difference at the gauge's
    0.49 mA step, to be judged unplugged.
  - BOB registers at suspend: `70 0d 20 0e 00 02 80 00 80 00 20 0e e0 0c c0 0d`: 0xa045 = 0x02, which reads as
    mode 2 (auto), the mode stock asks for; so the BOB's mode is not a lead (reading of the register map, not
    checked against a PMIC document).
  - `mdss_ahb_clk status stuck at 'on'` at 10 of 11 suspends: not new (v21 147/161, v23 11/11 in t68, 146/165
    in t72), still not acted on; a display bus clock that does not stop is a candidate for the sleep current.
  - The laptop dropped off the network for about 3 minutes just before the flash (no restart of the laptop);
    the first start attempt did nothing.
- **`v24-combined` built and staged (1 Dec 16:35; commit `ce987c1`).** Vendor `c5ec0742` = v23
  `3a521498` with three files replaced; boot stays `903db5a0`. Revert kit `v24-combined-revert` goes back to v23.
  - `pmi8998_fg.ko` `c5225afd` (`kernel/power/fg/pmi8998_fg-a6l-battery-soc.patch`): the percentage is
    min(monotonic SoC, battery SoC), 100 while the charger says full. The battery SoC is the upper 16 bits of the
    gauge's memory word 91, read with the one-word IMA sequence of downstream `fg-memif.c` (PM660:
    `use_ima_single_mode`); the reference for 100 % is the battery SoC at the last "full" (0xffff before one is
    seen). Nothing is written to the gauge's memory. Guards: the battery SoC is ignored when it is more than 60
    points under the monotonic SoC; while discharging the result is never under a bound from the voltage (4.2 V:
    70, 4.0 V: 40, 3.8 V: 15, 3.7 V: 5); never 0 unless the gauge agrees. Also: `charge_counter` (battery SoC x
    3800 mAh), a check every minute and at each resume that sends an event when the percentage changes, and the
    file `qcom-battery/a6l_fg` (monotonic SoC, battery SoC, registers 0x4006-0x4056, memory words 12, 13, 14, 79,
    91, 93, 94, 95, 96, 117).
  - Why: downstream rewrites FULL_SOC (word 93) and MONOTONIC_SOC (word 94) when the charger leaves "full"
    (`fg_configure_full_soc`, "Once SOC masking condition is cleared ..."); this driver never did. The working
    explanation (not verified) is that the monotonic SoC stays at its maximum until the battery SoC falls under
    the FULL_SOC reference. `a6l_fg` and the meter's history will say: if the battery SoC falls while the
    monotonic SoC stays at 0xff, it holds; if the battery SoC is flat too, the gauge is not integrating in sleep
    and this change does nothing.
  - `a6l_sleepmeter.ko` `90ea4323`: history of 2,048 suspends with the percentage and the charge counter
    (`a6l_sleep/history_all`; `history` shows the newest 32); A/B items that are RPM sleep-set requests
    (`ab_rpm=resource:id:test/plain/active`, pseudo pins 3000 + n), sent with `qcom_rpm_smd_write` through the
    regulators' own RPM handle; the BOB's registers 0xa040-0xa04f in the report (0x45 is its mode; stock asks the
    RPM for mode 2, auto, and this port asks for nothing).
  - `misc.txt`: `a6l_sleepmeter.ko klog=1 ab_always=74,56,42
    ab_rpm=ldoa:19:swen=0/swen=1+uv=3200000/swen=1+uv=3200000,ldoa:1:swen=0/swen=1+uv=1250000/swen=1+uv=1250000
    ab_sets=3000;3001`: suspends rotate plain, PM660 L19 released while asleep, PM660 L1 released while asleep.
    At the first suspend both are asked "on" in both sets; a test suspend asks "off" in the sleep set only, and
    "on" again at resume. The RPM decides: nothing is written to a PMIC.
  - To check after the flash, attended and plugged first: boot (gauge values plausible, percentage near 100, no
    shutdown), three suspends (one of each kind) without a restart, Wi-Fi after the L19 suspend and the LCD after
    the L1 one. Then an unplugged run of some hours in airplane mode: the percentage must fall, and the per-set
    currents say whether L19 or L1 matter. If the percentage misbehaves: `flash-v24-revert.sh`.
  - Recharge after t72: finished about 15:57 (2 h 06 min on a 500 mA port); the logged last 24 minutes put 47 mAh
    back; the first 100 minutes at 161 mA or more make it 315 mAh at least. While "full" and plugged the gauge
    reads 9 to 11 mA of discharge (8.3-8.8 in the plugged sleeps of t68): if that is an offset of the gauge and
    not a real current, the true current asleep is nearer 11 mA than 20. Not resolved.
- **Long unplugged run t72 on v23 (30 Nov 18:15:38 -> 1 Dec 13:51:35, 19 h 36 min, airplane mode): no restart;
  20.3 mA asleep with the e-ink clock live; the battery percentage never moved.**
  - 1,201 suspends in the run, 68,198 s asleep of 70,557 (96.7 %), `system vmin` for 68,146 s, pins cut in every
    suspend, every lock frame `OK` (frame 1454 at 15:31). Uptime continuous since the 15:18 boot.
  - Gauge: `avg_ua` 20.3 mA over the run, last 32 samples 20.0-21.0 mA (median 20.5). So the clock being live or
    paused changes the current asleep by under 0.5 mA: the 7 mA gained since v21 (27.1) is not the pause. Not
    explained beyond the 3.5 mA of the pin A/B.
  - Cost of the e-ink clock: Android counts 40 min awake of 19 h 36 min (3.4 %, about 2 s per minute); the gauge
    reads 160-280 mA at the end of those wake-ups. Rough estimate: 5-9 mA on average on top of the 20 mA, a
    quarter of the total. Not measured directly.
  - 24 h rule: not reached (19.6 h), so the real 24 h delay is still untested.
  - **The percentage stayed at 99 % from unplug to replug** while the resting voltage fell from 4,340 to
    4,239 mV, and the recharge was still drawing 160 mA at 4.40 V after 100 minutes on a 500 mA port. So the
    battery did lose charge (roughly 10 %, which fits 20-27 mA; neither the voltage nor the partly logged
    recharge gives better than about one third) and the percentage is wrong. The driver (`pmi8998_fg.c`) reports
    the PMIC gauge's own `BATT_MONOTONIC_SOC`; the `soc-delta` interrupt never fired. Android recorded a battery
    update only at the unplug and at the replug (and earlier only at boots), nothing in between, awake or asleep.
    Earlier the value did move (99 to 95 in the 8.9 h v21 night; 97 to 93 across a restart on 29 Nov). Cause not
    known. A phone that shows 99 % for a day is not usable daily: to investigate.
  - `t72-*` on the laptop; `t72-recharge.log` logs the end of the recharge (the first 100 minutes were not
    logged: healthd writes to the kernel log only at plug events).
- **Supply map, 30 Nov (desk work, no flash): no single culprit found for the 20 mA.**
  `firmware/extracted/sleep-wake-20261124/stock-supplies.txt` (from `map-stock-supplies.py`) lists every stock
  regulator with the nodes that name it; `t71-report.txt` is the meter's report at a suspend entry on v23.
  - This port's device tree gives the kernel nine RPM regulators: PM660 S4, L8, L10, L11, L13 and PM660L L1, L3,
    L4, L7. Everything else that reads enabled at suspend entry is outside the kernel's reach: PM660 S1-S5, L1
    (1.26 V), L14 (1.8 V), L19 (3.2 V, low-power mode); PM660L S1-S5, L6 (2.8 V), L9, L10, the BOB.
  - Same as stock, so not a difference by on/off state: no stock node uses PM660 L14, L12, L15, L17, L2, L3, L7,
    S5, S6 or PM660L L8, S1, S2; PM660L L6 is only named by the unused `vdda-3p3-supply`.
  - Different from stock: PM660 L19 (stock: Bluetooth supply, and for Wi-Fi a pin-controlled copy that follows
    the WCN3990; here on with both radios off); PM660 L1 (stock: DSI and camera interface 1.2 V, released with
    them; here on); the BOB (stock: camera analog supply and Bluetooth only). Their loads with the chips off
    should be small; not measured.
  - Stock consumers worth knowing: PM660 L11 = both touch controllers' bus supply and both panels' I/O; PM660
    L13 = hall sensor, TMD3702, STK3338, A96T346 key sensor, TFA9894 logic; PM660L L3 = A96T346, STK3338 and the
    rear touch; PM660L L7 = USB 3.3 V, microphone bias; PM660 L10 = USB 1.8 V and the multimedia clock block.
  - `HS-PHY not in L2` at each suspend is not evidence of a live USB transceiver: in device mode the dwc3 core
    has already shut the PHY down (`dwc3_core_exit` -> `phy_exit` -> `qusb2_phy_exit`) when the glue reads that
    bit. Read in the plain 7.2 sources, not checked against the installed overlays.
  - The gauge's sample before a suspend equals the one in suspend (20.0 against 20.0-20.5 mA in t69, taken about
    1 s after a wake-up): it refreshes slowly, and its absolute accuracy at 20 mA is not verified. Differences
    between test sets are sound; the absolute figure needs a long run judged by the battery level (20 mA for 24 h
    is 480 mAh, about 13 % of 3800 mAh).
  - Next image (v24, to build): test sets made of RPM sleep-set requests, the way stock talks to the PMICs,
    instead of direct PMIC writes: PM660 L19 off, PM660 L1 off, one per set, first pass attended. If the current
    does not move, the rail is held by another master and is as on stock.
- **`v23-combined` built and staged (29 Nov 22:15; commit `981cc27`).** Vendor `3a521498` = v22
  `fcd381cb` with two files replaced; boot stays `903db5a0`; the e-ink lock clock stays the v22 one (`c1c501c8`).
  - `etc/a6l/modules/misc.txt`: `a6l_sleepmeter.ko klog=1 ab_always=74,56,42` (no `ab_rails`, no `ab_sets`): the
    LCD supply enable and the e-ink level shifter and power low in every suspend, nothing else switched.
  - `a6l_sleepmeter.ko` `dccb80f1`: a panic or `adb reboot a6lwarm` now writes the warm reset to both PMICs
    (`warm_both`; stock gives its PM660L PON node `qcom,secondary-pon-reset`), so that a crash log may at last
    survive; the restart marker also holds the suspend step (0 awake, 1 switching supplies off, 2 asleep, 3
    switching them on) and the suspend count, shown by `a6l_sleep/restart` when memory was kept. Untested on the
    phone: to try attended with `adb reboot a6lwarm` (a restart: ask first).
  - Kits `v23-combined` and `v23-combined-revert` (back to vendor `0feca730`, v21, the last state that slept
    without restarting) verified on the laptop; `flash-v23.sh`, `flash-v23-revert.sh`, `start-flash-v23.sh`,
    `poll-flash-v23.sh` ready.
  - To check after the flash: a sleep of a few minutes while plugged, then unplugged (no restart; LCD, touch and
    e-ink lock picture after wake-ups); the 24 h rule with `setprop debug.a6l.eink.lock_idle_min 3`; an unplugged
    run of 40 min or more for the current with the three pins low in every suspend (v21: 27.1 mA plain).
- **`v22-combined`: what it is** (commits `1fdce29`, `5f16a03`, `f47601a`). Vendor only:
  vendor `fcd381cb` = `0feca730` (v21) with three files replaced; boot stays `903db5a0`. (A first staging, vendor
  `a42ddffe` without the rail test, was replaced before any flash.)
  - `lib/modules/a6l_sleepmeter.ko` (`b8707627`) and its line in `etc/a6l/modules/misc.txt` (image only):
    `a6l_sleepmeter.ko klog=1 ab_always=74,56,42 ab_rails=pmic@3/l6 ab_sets=2000`. The LCD supply enable and the
    e-ink level shifter and power are driven low in every suspend and high again (reverse order, 25 ms of
    settling) in early resume. In every second suspend PM660L L6 is switched off as well (through the SPMI
    regulator that reads it back; only while no driver holds it) and on again in early resume: `summary` gives
    the current with and without it. The report now prints each regulator's mode and PMIC, and the BOB block. Expected: about 3.5 mA less asleep, and the check that the LCD, its touch controller and the e-ink
    come back after every wake-up. This is the meter doing it, behind the drivers' backs: the lasting form is the
    panel and e-ink drivers switching their own supplies (device tree change, next boot image).
  - `bin/a6l_einklock` (`c1c501c8`): the installed binary's sources (the Android tree's copy of 8 Oct) + the 24 h
    pause rule only. Owner, 29 Nov: "the eink clock should be deactivated if the phone is asleep for more than 24
    hours", so a phone left in a drawer is not emptied by its own clock. After `persist.sys.a6l.eink.lock_idle_h`
    hours (default 24, 0 = never) without Android awake and without a charger, the daemon draws one last picture
    in the "Updated HH:MM" variant (date and time of that update: it cannot go stale) and stops its minute alarm;
    Android waking up or a charger makes the clock live again. `debug.a6l.eink.lock_idle_min` (minutes) replaces
    the hours for an attended test. Host tests: 137 unit checks on this version (143 on the repository's), and the
    daemon run against a fake a6l_epdd (ticks, pause, nothing sent while paused, live again on a charger, restore
    on wake-up). Not run on the phone.
  - Why not the repository's a6l_einklock: its 20 Nov changes need the newer Dualux app and init files
    (`sys.a6l.eink.lock_bg_owner`), which the installed system image does not have. The binary was built without
    an Android build, by replaying the user build's own four commands (ninja `-t commands`: two compiles, link,
    strip) in a shadow of the tree; the replay reproduces the installed binary `1c5d751c` byte for byte from the
    tree's sources (`einklock-replay-check.sh`).
  - Module built against the installed kernel: 0 warnings, module ABI pass. Vendor audit: 3 files changed, the
    image's a6l_einklock was `1c5d751c` as expected. Kits `v22-combined` / `v22-combined-revert` (back to vendor
    `0feca730`) verified on the laptop, `flash-v22.sh`, `flash-v22-revert.sh`.
  - To check after the flash: `look-v22-boot.sh` (meter line, daemon running, no denial); LCD and touch after
    several wake-ups (also right after a suspend with L6 off), the e-ink lock picture and its clock after a sleep; with `setprop
    debug.a6l.eink.lock_idle_min 3`, 5 minutes asleep unplugged: the e-ink shows "Updated HH:MM" and the meter
    counts no more minute wake-ups; then an unplugged run for the current.
- **`v21-combined`: what it is** (commits `e7c1858`, `998eb64`). Vendor only: vendor `0feca730` =
  `123a9fc9` with five modules and one module-list line replaced; boot stays `903db5a0`. (A first staging, vendor
  `0e88eb5a` without the pin test, was replaced before any flash.)
  - `etc/a6l/modules/misc.txt` (image only): `a6l_sleepmeter.ko klog=1 ab_sets=74;56,42;66;65;80,2,51`: one set of
    pins driven low per suspend in rotation with plain suspends (LCD supply enable; e-ink level shifter and power;
    front touch reset; rear touch reset; TPS65185 WAKEUP + VIN + camera 2.8 V), to split the 26 mA. The meter's
    `history` gives the current per phase.
  - `venus-core.ko` (`91e9a675`), `venus-dec.ko`, `venus-enc.ko`: at a system suspend the sessions still open are
    dropped instead of the suspend being refused: marked dead (every later HFI call on them returns at once, as
    during system-error recovery), their queues set in error so the application's codec reports an error, then the
    usual cold shutdown. The next session boots the firmware as usual. Runtime suspend with a session open is
    still refused. `a6l_sleep_drops_sessions=0` restores the old behaviour. Source: `kernel/venus/` (patch on the
    sources of the installed modules, hashes in `base-SHA256SUMS`), built by `build-rom-runtime-modules.sh installed`.
  - Consequence to check: a video left paused in an application is lost across a sleep (the application has to
    open it again). Keeping it would need the firmware's own power collapse (PC_PREP and a warm resume), which
    left the firmware deaf on 7 Oct and was not tried again after the shared-subcore fix (prod5c): open.
  - `snd-soc-msm8916-digital.ko`, `snd-soc-sm8250.ko`: v20 + log lines only (`A6L_MCLK off (n)`, `A6L_BE start|stop
    <dai> <direction>`, first events), for the ADSP that stayed awake from boot until the first sound.
  - Built against the installed kernel: 0 warnings, module ABI pass, the venus modules keep the dependencies and the
    63 exports of the installed ones. Kits `v21-combined` / `v21-combined-revert` (back to vendor `123a9fc9`)
    verified on the laptop, `flash-v21.sh`, `flash-v21-revert.sh`.
  - To check after the flash: before any sound or unlock, whether the ADSP sleeps after the boot hold (`look-v21-boot.sh`);
    sound; a video played, paused, the phone left to sleep a few minutes unplugged with the video still open
    (it must sleep: `A6L venus: system suspend with 1 session(s) open: 1 dropped`), then video again; camera
    recording; then the unplugged run.
- **`v20-combined`: what it is** (commit `6c5870f`). Vendor only: vendor `123a9fc9` = `3d6bc7c1`
  with `snd-soc-msm8916-digital.ko` (`e2e8ffa4`), `snd-soc-sm8250.ko` (`c3f4fb08`) and `etc/a6l/modules/audio.txt`
  (the two parameters of 26 Nov removed); boot stays `903db5a0`. Goal: the ADSP asleep whenever no sound is in use.
  - Reading of the 26 Nov failure (not proven): the speaker amplifier does not go through the internal codec, so
    with the on-demand clock nothing held MCLK while it played; the ADSP could power the LPASS core down between
    the pad rewrite at the back-end start and the port start, and the amplifier's own pad check was off because it
    had read reset values at probe.
  - Sound card: holds the codec MCLK from the start to the shutdown of every DSP back end, taken before the bit
    clock and the pad rewrite (`a6l_mclk_hold`, default 1). While anything plays or records the clocks are as on
    v15 to v19.
  - Codec: MCLK held 90 s after probe (`a6l_mclk_boot_hold_s`), so the pin controller and the amplifier's pad check
    see the LPI block powered at probe as before; codec registers written back if they read differently when MCLK
    returns (`A6L_MCLK back on: N of M codec registers had lost their value`).
  - Built against the installed kernel: 0 warnings, module ABI pass, no new module dependency (`symbol_get`).
    Kits `v20-combined` and `v20-combined-revert` (back to vendor `3d6bc7c1`) verified on the laptop,
    `flash-v20.sh`, `flash-v20-revert.sh`. Removed: `v18-combined-revert` on both machines.
  - To check after the flash, before any sleep run: sound from the speaker straight after boot, then again after
    3 minutes of silence (the ADSP has slept in between: the case that failed on 26 Nov), a voice recording, and
    a wired headset if one is at hand (internal codec after an ADSP sleep; the spare's earpiece is broken). Calls
    cannot be tried on the spare (no SIM). If the sound is lost: `flash-v20-revert.sh`.
- **`v26-combined` built and staged, not flashed (3 Dec 21:20; sources `e42c59c`).** Vendor **`be848b5b`** =
  v25 `f1d55d0b` with two files replaced (audit: 1,517 file records, only these two differ); boot stays `903db5a0`.
  Kit and `v26-combined-revert` (back to `f1d55d0b`) verified on the laptop; `flash-v26.sh` and
  `flash-v26-revert.sh` written there.
  - `bin/a6l_dualux` `d580e0af` (was `677ab061`). New rule in `enforce_backlight()`: on the LCD side with Android
    asleep (LCD connector DPMS off, read again at that moment) and `bl_power` not 4, the daemon blanks the
    backlight, says so in logcat and in the kernel log (`LCD backlight on with Android asleep ... blanked (#n)`),
    and keeps the restore pending for the wake-up; the pending unblank reads DPMS again before writing. This
    closes the t81 hole after the fact (the unblank at the end of an appearance hold can still land after the
    composer's blank; it is undone within one loop turn, 250 ms at most, once DPMS is off).
    Tests: 7 new unit cases in `test_backlight_retry.c` (27 checks) and the 2 Dec sequence in `e2e_appearance.py`
    (asleep on e-ink, request LCD, wake, acknowledge, DPMS off: backlight must be 4, then 0 at the next wake-up);
    `run-tests.sh` 15 of 15; the new end-to-end case fails on the daemon as it was (`dualux-tests-v26.sh`).
  - How it was built: a replay of the user build's four ninja commands (two compiles, link, strip) on the Android
    tree's unchanged sources gives the installed binary byte for byte (`677ab061`; the tree's dualux sources are
    the repository's, unlike the e-ink clock's), then the same replay with the new `a6l_dualux.c`
    (`dualux-cmds.sh`, `dualux-replay.sh`, `build-dualux-v26.sh`). Same size (68,520 bytes), same shared libraries.
  - `a6l_sleepmeter.ko` `3f9d9972`: the level of the LCD backlight when a suspend is entered is the last column of
    `history` / `history_all` (0 = off, 65535 = not read), `summary` has `backlight ... suspends_entered_lit=`,
    the report prints the device's raw state, the kernel log gets `suspending with the LCD backlight on`. Read
    only (new kernel symbols used: `backlight_device_get_by_name`, `put_device`; no module dependency). The
    profiler restarts an entry whose end never came (`restarted=` in the header): the 5,101 s `sync_filesystems`
    sample of t80 was a suspend given up during the sync, paired with the end of the next sync 85 minutes later.
  - **The meter's 31 ms in early resume is not overhead**: it is `ab_settle_ms` = 25 ms waited after gpio74,
    gpio56 and gpio42 are driven high again (the device tree gives the two e-ink supplies a 20 ms start-up delay,
    and the rear touch and the e-ink PMIC sit behind them), plus the rounding of `msleep()` at HZ=250. v26 only
    removes the rounding (`usleep_range`, 25 ms). Removing the wait itself needs the e-ink supplies switched by
    their user (`a6l_epdd`) instead of being on whenever the phone is awake: a later change, about 0.1 mA.
  - Recharge after t80 (final): 481.7 mAh in by the current in 99 min, charge count 3,326 -> 3,773 mAh, status
    `Full` at the end. So the run started at 3,586 of 3,773 mAh: the "100 %" of its start was 95 %.
  - To check after the flash: both touchscreens and the switch by hand; the 2 Dec sequence several times (asleep
    on the e-ink side, power, power again within a second), then `summary` (`suspends_entered_lit` must stay 0)
    and the kernel log for the daemon's line; a night unplugged; `pm660-charger/current_max` right after the boot
    (the cable will be in: the drain-while-plugged case).
- **`v26-combined` flashed on the spare (3 Dec 21:51-21:54) and its first night (t82-t84).** Vendor read back
  `be848b5b`; boot, dtbo and system unchanged; booted 21:53:51, no restart since.
  - t82, first boot: no kernel warning or message of level 4 or below that the v25 first boot did not have, no
    module load problem, the three daemons run, the meter names the backlight device after its first suspend.
    Charger right after this boot with the cable in: `Full`, type SDP, `current_max` 500 mA, VBUS and input
    current read 0, charge count falling 7-14 mA in the first 3.5 minutes. At the replug of 4 Dec 08:41 the same
    laptop port is read as CDP, 1.275 A (3 Dec: DCP). Lead: the charger type detection is not run again at boot.
  - t83 (8 minutes asleep, plugged): not done, the phone was unplugged 30 s after it began (start of t84).
  - t84, unplugged asleep 3 Dec 21:57:59 -> 4 Dec 08:41:20 (10.72 h), e-ink clock live: no restart; 681 suspends,
    **LCD backlight 0 at every one, `suspends_entered_lit=0`**; charge count 3,762 -> 3,618 mAh = 13.4 mA average
    (v25 t80: 14.7); 100 -> 96 %; time out of suspend per minute cycle, median 1,502 ms (v25: 1,495); system vmin
    714 times, 37,372 s; all clock frames OK; the meter's early resume 25.9 ms mean (was 31). The profile header
    says `restarted=156` (which entries: not recorded, no label).
  - **New in this night, cause not found: two entries into suspend stalled 20 s, and the dual-screen daemon was
    restarted at the end of each** (pid 870 at boot -> 8631 at about 23:20:21 -> 9053 at 23:39:21). Awake gaps of
    21.6 s (from 23:20:00) and 21.7 s (from 23:39:00); `freeze_processes` max 20.02 s in the profile = the
    freezer's 20 s limit (v25 night: max 71 ms in 1,383 cycles, same daemon pid for 21 h); system_server logged a
    19.9 s slow delivery at 23:39:21. The kernel log of those minutes is overwritten (the meter's `kmsg` keeps
    about 3 h), the daemon's logcat too (about 100 min), no tombstone: **which task refused to freeze is not
    known**. Read from the code: the daemon's watchdog forgives an expiry only if the kernel's suspend counter
    changed or CLOCK_BOOTTIME ran ahead of CLOCK_MONOTONIC; after a freeze that fails, tasks are thawed before
    the failure is counted and no time was suspended, so the daemon is killed by its own SIGALRM whoever blocked
    the freezer (if it was itself stuck in a kernel call for 20 s, the same). So the restarts follow from the
    stalls; what is new in v26 that stalls (the daemon's `bl_power` write with Android asleep is the only new
    path at that moment) is a suspicion, not a finding. Other awake gaps: 23:00:56 (32.3 s), 01:01:27 (33.2 s),
    05:01:57 (30.2 s). One suspend at 110 mA at 23:18:31 (29.6 s, 314 mA just before, backlight 0): the v25
    night had the same at 23:20:32 on 2 Dec (111 mA), so something runs at that hour on both.
  - The daemon's kernel-log lines (`kmark`) are denied by SELinux on user builds (v24 to v26): its "blanked"
    line can only be in logcat, which was overwritten by the morning. Whether the new rule fired in the night is
    not known; the meter says no suspend was entered with the backlight on.
  - Recharge after t84 (4 Dec, CDP): from the replug the battery charges (4.40 V, 305 then 250 mA in by the
    gauge's current, 0.46-0.62 A drawn from the port) **while the gauge's battery SoC register goes down**
    (`0xf36c` at 08:42 -> `0xf090` at 08:51, 42 mAh, 96 -> 95 %), at about the rate the current goes in. After
    t80 (3 Dec, DCP, from 93 %) the same register rose with the current. Not explained; `t84-recharge.log`
    follows it to `Full`.
  - Still owed on v26 by hand: both touchscreens and the switch; the 2 Dec sequence several times.
- **`v27-combined` built and staged, not flashed (4 Dec; sources `6860d48`).** Vendor **`45adf437`** = v26
  `be848b5b` with three files changed (audit: only these differ); boot stays `903db5a0`. Kit and
  `v27-combined-revert` (back to `be848b5b`) verified on the laptop; `flash-v27.sh` / `flash-v27-revert.sh` there.
  - `bin/a6l_dualux` `86f9b44c` (was `d580e0af`): a watchdog expiry that no suspend explains gets 3 s of grace
    instead of an immediate SIGALRM death. A loop that runs again (it was frozen through a failed entry into
    suspend, or stuck in one long kernel call) logs `main loop away N s with no system suspend counted (it was
    at: <stage>)` and lives; a loop still stuck dies as before. The stage tells the two t84 explanations apart:
    "waiting for input" = the daemon was a bystander, "LCD backlight" = it was the one blocked in its write.
    `e2e_watchdog.py`: a stop of 2.5 s with no suspend counted must be survived and logged; a loop blocked for good
    (the LCD state file made a FIFO) must die after watchdog + grace. `run-tests.sh` 15 of 15; the new case
    fails on the v26 daemon (`dualux-tests-v27.sh`).
  - `a6l_sleepmeter.ko` `461ffb86`: when a suspend or resume phase (freeze_processes, sync_filesystems, the dpm
    phases, thaw_processes) takes `stall_ms` (2,000) or more, the newest 48 KB of the kernel log are copied at the
    end of that cycle and kept for the four latest stalls in `a6l_sleep/stalls`; `summary` counts them. On a
    freezer timeout the kernel prints the tasks that refuse to freeze with their stacks just before, so the next
    stall names its culprit even if it is read a day later. `stall_test=1` (set in `misc.txt` for this image)
    keeps the first suspend after boot as stall 1, phase `self-test`, to see the recorder work. The profile
    lists what was restarted (`restarted, by name:`). No new kernel symbol.
  - The spare's log buffers were enlarged from adb (main 4 MiB, system 2 MiB; back to 256 KiB at a restart, set
    again by `look-v27-boot.sh`), so the daemon's lines now last about a day.
  - Recharge after t84, first 33 min: the gauge's battery SoC fell from `0xf36c` to `0xf034` in the first 13
    minutes while 250-305 mA went in, then rose with the current. A one-off downward correction of about
    100 mAh by the gauge at the start of this charge; the night's real cost is to be read from the whole log.
  - To check after the flash: `look-v27-boot.sh` (t85), then `t86-sleep-v27.sh start 3` / `read` (the self-test
    entry must hold kernel log lines), both touchscreens and the switch, a night unplugged, then `summary` and
    `stalls`.
- **`v27-combined` flashed on the spare (4 Dec 09:42, after the recharge reached `Full` at 09:41) and first
  checks (t85, t86).** Vendor read back `45adf437`; boot, dtbo and system skipped as unchanged.
  - t85, first boot: no new warning (same counts as the v26 first boot), no module load problem, the meter's line
    in `misc.txt` has `stall_test=1`, the three daemons run, log buffers enlarged again (main 4 MiB, system 2 MiB).
  - t86, 12 minutes asleep plugged: 13 suspends, no restart, backlight 0 at each, same daemon pid; time out of
    suspend per minute cycle 1,233 ms median; `freeze_processes` 8 ms mean, 10 ms max. **The stall recorder
    works**: `stalls` holds stall 1, phase `self-test`, 49,133 bytes of kernel log around the first suspend
    (`t86-stalls.txt`); `summary` counts it. The watchdog grace has not had an occasion to act yet.
    The wake-up loop needed 5 minutes to catch the phone (it is on USB about 1 s per minute while asleep
    plugged): use `t86-catch.sh` (10-minute loop) after `t86-sleep-v27.sh start N`.
  - **Drain while plugged, seen plainly at this boot with the cable in**: charger `Full`, type SDP, 500 mA limit,
    VBUS and input current read 0, and the battery supplies the phone (-83 to -161 mA awake, -8.3 mA = zero
    asleep). It lasts until the cable is pulled and put back. To fix in the charger driver (type detection and
    input not taken up again at boot).
  - Recharge after t84, final: `Full` at 09:41 with the current at 99 mA; 141 mAh in by the current from 08:49,
    about 37 mAh more in the first 8 minutes not logged: about 178 mAh for the night = 16.6 mA over 10.7 h,
    against 13.4 mA by the charge count. The gauge's battery SoC is not a plain coulomb count: it fell about
    100 mAh at the start of this charge, and after `Full` it rose 43 mAh in 17 minutes with no current
    (3,696 -> 3,739 mAh). So a night's average from the count is good to about 3 mA, not better; t80 (14.7) and
    t84 (13.4) are the same within that.
- **Boot with the cable in: the input is not off, it is held at 500 mA (t87, 4 Dec 10:21). Fix written, not on
  the phone yet.** **Read with the t88 result below: the statement in this entry that the laptop's port is a
  charging port is wrong (the CDP reading came from a detection disturbed by the phone's own USB data); 500 mA
  is the right limit on that port.** Correction of the line above: the driver reports VBUS and input current as 0 whenever its
  status is not `Charging`, so those zeros proved nothing. Measured: awake at low brightness the battery current
  is at true zero (-8.8 to -12.7 mA read), and at true zero in all 13 plugged suspends (-8.3 mA read, against
  -20.0 mA median unplugged in t84): the cable feeds the phone. The limit is the cause: the laptop's port is a
  charging port (CDP, 1.275 A measured after a real plug-in), but at boot the result left in the PMIC says SDP,
  so 500 mA, and the battery supplies whatever the phone draws beyond that (-83 to -161 mA during boot and with
  the screen bright). Nothing looks at the port again: there is no plug-in edge (`usb-plugin` interrupt count 0),
  and the driver never runs the detection again on a USB host. It loads at 28.4 s; USB data (the gadget's pull-up)
  is up since 16.2 s, so a detection then would read the pull-up, not the port.
  - Fix, as stock does it (`smblib_rerun_apsd_if_required` at the charger's probe, before USB starts):
    `kernel/power/smbx/qcom_smbx-a6l-boot-apsd.patch` (third patch of the charger module, wired into
    `tools/build-rom-runtime-modules.sh`): with a cable in at probe and no gadget bound to the USB controller,
    one new detection, then the usual 1.5 s wait; with USB data already up the result is kept as before.
    Parameter `boot_apsd` (0 = as before). Log lines `A6L_CHG boot: ...` say which case happened and what the
    port is. And the charger group now loads from its own service at post-fs-data (`init.qcom.rc`
    `vendor.a6l_modules_charger`, `a6l-modules.sh charger`), about 5 s before the gadget is bound; the misc group
    still loads it if that did not happen.
  - Checked: the driver's simulation, 108 checks pass (18 new "boot" ones: charging port left as SDP gives CDP
    1.5 A with exactly one detection; kept at 500 mA when USB data is up; real SDP stays 500 mA; a Quick Charge
    adapter gets one detection, not two, then 9 V; no cable; `boot_apsd=0`), and the register trace with Quick
    Charge off is unchanged. Module built against the installed kernel without warnings, symbols and CRCs
    match (`trial-smbx-boot-apsd.sh`). ROM static test: 6 new checks pass (its 14 bootlog failures are the same
    at the previous commit). Not tested on the phone yet.
  - **`v28-combined`, built and staged 4 Dec, NOT flashed** (kits `v28-combined` and `v28-combined-revert`, the
    revert goes back to v27 `45adf437`; verified on the laptop). Vendor `f3080e8f` = v27 with three files
    changed among 1,517: `lib/modules/qcom_smbx.ko` `53464a8f` (built from `133ea63`, no new warning, symbols and
    CRCs match the installed kernel), `etc/init/hw/init.qcom.rc` `bde625e0` (+14 lines) and `bin/a6l-modules.sh`
    `62a91a16` (+10 lines). The two scripts in the image are an older, release-transformed variant of the
    repository's, so only the lines of the charger change were carried onto them (`repack-vendor-v28.py`; the
    new service has no `seclabel`, like the other module services of that image). Boot, dtbo and system
    unchanged. To check after the flash, at a boot on the laptop port (`look-v28-boot.sh`, t88): `A6L_CHG boot:
    cable in, USB data not started: APSD run again (found at boot: ... SDP)`, then `the port is CDP, input limit
    1500000 uA`; `usb_type` `[CDP]`, `current_max` 1500000; adb up as before; no SELinux denial for the new
    service; the misc group still ends with `done`.
  - **v28 flashed 4 Dec 11:20 (t88): the fix does what it was written to do, and its answer corrects the
    diagnosis above. The laptop's port is a standard 500 mA port, not a charging port.** Flash confirmed
    (vendor `f3080e8f` read back, worker exit 0), Android up, adb up at the usual time. The charger group loads
    at 10.25 s (v27: 27 s inside the misc group), the driver at 10.58 s, 5.1 s before the USB pull-up is released
    (15.68 s): `A6L_CHG boot: cable in, USB data not started: APSD run again (found at boot: 0x01/0x01 SDP)`,
    then at 12.09 s `the port is SDP, input limit 500000 uA`. So a detection with the phone's USB lines quiet
    says SDP, as the PMIC's own detection at power-up does (lines quiet too: the processor is in reset).
    - Every detection in the 40 saved kernel logs (`look-t88-plugins.sh`): SDP at every boot; at plug-ins with
      Android running, CDP in six logs (successive reads of the same boot repeat an event: at least three
      separate plug-ins), FLOAT in three logs and OCP in one (for those four it was not checked that the cable
      went to the laptop). The phone is on laptop bus 3 port 2, a USB 2.0 root port, enumerated at 480 Mbit/s,
      500 mA declared. A charging port read cleanly reads CDP every time; this one never does when the lines
      are quiet. At a plug-in the USB controller wakes within 5 ms (`QSCRATCH restore`) with the gadget's
      pull-up up, on the two wires the detection is measuring for the next 0.9 s. This was already known for
      wall chargers (the guard's notes Q4 and Q9: OCP/FLOAT instead of DCP, DCP on the laptop at boot); I did
      not apply it to the CDP reading of t87 and took "CDP, 1.275 A" as the port's nature. It was the artefact.
    - What this changes: 500 mA after a boot on this port is right, and a battery that goes down with the
      screen bright on a 500 mA port is what any phone does there. The fault is the other way round: **after a
      real plug-in into a standard port the phone may read CDP and take up to 1.5 A** (1.275 A measured), or
      FLOAT/OCP. Stock avoids it by starting USB data only after the detection.
    - Rest of the boot against v27: same warning and error counts; modules 135; sensors, meter, gauge, e-ink
      clock and dual-screen daemon as before. One new SELinux denial, harmless: the ADSP group's loop over the
      IIO devices (`a6l-modules.sh`, looking for the three `qcom-smgr-*` sensors) now meets the charger's ADC
      (`adc@4500`, label `sysfs_thermal`), which was not loaded yet at that point before; the three sensors are
      found and work. `Handover signaled, but it already happened` 2 times (1 to 3 in earlier boots).
    - v28 stays on the spare: the boot-time detection is now clean and the charger is under control 16 s
      earlier. Next for the charger (not started, to decide): a clean detection at every plug-in, either in
      the guard (pull-up off, one new detection, pull-up on: about 2 s of USB data later at each plug-in,
      vendor image only) or in the kernel (pull-up held until the detection is done, as stock: needs a new
      boot image).
  - **v29 built and staged 4 Dec 13:00, NOT flashed: the port is detected with USB data off at every plug-in,
    done in the guard** (commit `6d7e4d8`; vendor `b1b9aa4f` = v28 + `qcom_smbx.ko` `fc7f8ffd` +
    `bin/a6l-chg-guard.sh` `91d44802`; boot stays `903db5a0`; kits `v29-combined` and `v29-combined-revert`
    -> v28, verified on the laptop).
    - The rule (guard Q10): while the cable is out, the guard holds the gadget's pull-up off (`soft_connect
      disconnect`, written once per binding). When the cable goes in, the PMIC's detection runs with the data
      lines quiet; the guard waits for it (3 s at most), then the existing rules decide from a clean result:
      SDP or CDP -> pull-up on (adb/MTP about 1 to 2 s after the plug-in), DCP -> stays off so Quick Charge can
      run, as before. A detection that does not finish -> pull-up on anyway. No new detection is forced, so a
      host never sees a second attach.
    - "Cable out" is the PMIC's USBIN plug-in status read twice one second apart, not the power supply's
      `online` (which is the power path: 0 while the input is suspended, and seen 0 for a moment on a USB host,
      the r6c fault). The driver gives it through a new parameter `usb_port` (cable present, detection done,
      result, read live; `qcom_smbx-a6l-usb-port.patch`, no register write). A second parameter `guard_log`
      prints the guard's lines into the kernel log: on a user build its own output never arrived there (write to
      `/dev/kmsg_debug` denied), so its pull-up decisions could not be read back after a test. Without
      `usb_port` (older module) the guard behaves exactly as before.
    - Not covered, behaves as before and says so in the log: a cable put back within a second of pulling it;
      a plug-in in the first 90 s after boot, before the guard runs (a boot with the cable in is covered by
      v28's detection at probe); the gadget bound again while unplugged without the guard seeing it (it looks
      once a second).
    - New with this, to watch: while unplugged the USB controller is now stopped (before: only after a wall
      charger session). The night unplugged will be the first one in that state.
    - Checked: driver simulation 119 checks (11 new), register trace unchanged; guard simulation 180 checks
      (18 new: glitches, `online` 0 with the cable in, slow or unfinished detection, wall charger, host with
      the input suspended, gadget rebound, guard stopped, the property that turns pull-up handling off), three
      runs in a row; static tests 120 ok (3 new, the same 14 bootlog failures). Module built against the
      installed kernel, ABI check passes, one new kernel symbol (`_printk`). The image's guard was byte for
      byte the repository's file, its SELinux rules already cover both parameters and the USB controller's
      files. Under full CPU load three older timing cases of the guard simulation fail (cool limit, a logged
      write failure, the Q9 safety net); none of the new ones.
    - **v29 flashed 4 Dec 13:29 (t89), first boot with the cable in: as v28.** Flash confirmed (vendor
      `b1b9aa4f` read back, worker exit 0). Charger driver at 11.3 s, `the port is SDP, input limit 500000 uA`
      at 12.9 s, USB pull-up released at 16.2 s, adb up, guard started at 90.8 s. The guard's lines are in the
      kernel log for the first time on this build (`A6L_CHG_GUARD normal icl=500000 ...`, `A6L_CHG_GUARD qc
      state=idle ... apsd=0x01/0x01`); no SELinux denial on the new parameters or the USB controller's files
      (the two old ones on `/dev/kmsg_debug` remain, now without consequence); no `UDC had already` message;
      135 modules; sensors, meter, gauge, e-ink clock, dual-screen daemon as before. Three kernel warnings
      against one in the v28 boot: the known display-clock ones at 7 to 8 s (`mdp_clk_src` / `pclk0_clk_src:
      rcg didn't update its configuration`), 3 also in the v17, v20, v23 and v24 first boots, 1 in the others;
      they come before the charger code runs. **The plug-in itself is not tested yet: it needs hands.**
    - **v29 replug by hand, 4 Dec 16:28 (t89): the rule did not act, the guard's write to the pull-up was
      refused.** Cable pulled about 10 s and put back in the laptop. The guard saw the unplug (`A6L_CHG_GUARD
      usb: cable out (present=0 ...)`, 1.4 s after the phone noticed it), and 46 ms later the kernel log has
      `avc: denied { dac_override } for comm="a6l-chg-guard.s"`: no `soft_connect disconnect` followed. At the
      plug-in the guard said so itself: `usb: cable in with USB data up (pull-up not held by the guard): the
      detection may be disturbed (present=1 done=0 apsd=0x00/0x00 (none))`; the detection had not finished 2 s
      later (APSD status 0x00, 0x20, 0x00) and `usb_type` answered "Try again" at 10 s, input limit 500 mA.
      **Cause:** since r6c (30 Sep) `init.a6l.usb.rc` gives the UDC's `soft_connect` to `system:system` with
      mode 0220, for the gadget HAL; the guard's service is `root:root` and its SELinux domain has no
      `dac_override`, so the file's mode refuses it. The same denial is in the kernel logs kept from v24 (512
      times) and v25 (741 times): on these builds the guard never took the pull-up off, on wall chargers
      either (Q4 to Q9), and nothing said so because the guard's output did not reach the log before v29 and a
      refused write was not logged. The new log channel is what showed it.
    - **Second thing in that replug: adb did not come back, because the phone was asleep.** Unplugged, the
      stay-awake setting no longer holds the screen; the phone entered suspend 10 s after the unplug, in the
      same 100 ms as the plug-in. The plug-in does not turn the screen on, so the phone went back to sleep
      within seconds, and the laptop sees it for under a second once a minute (the e-ink clock's minute
      wake-up; kernel time advanced 15 s in 8 minutes). This is the known open point "USB while asleep" (adb
      drops at every suspend), not v29. A wake-up key over adb could not be sent in those moments (3 minutes
      of tries); the power button brings adb back. The two messages at each of these suspends (`mdss_ahb_clk
      status stuck at 'on'` with a warning, `dwc3-qcom-legacy: port-1 HS-PHY not in L2`) are old: about one
      per suspend in every night's log since t72.
    - **Third thing, in the charger driver (not fixed yet): after that disturbed detection the laptop port was
      given the wall-charger limit.** The detection finished late (the phone kept suspending): `A6L_HVDCP APSD
      status 0x11 result 0x01 (SDP) ... state wait`, then `A6L_HVDCP plain DCP (APSD 0x11/0x01), 5 V, ICL
      2000000 uA`. The driver's Quick Charge sequence had entered its wait state on an earlier reading of the
      wall-charger class, and that state never looks again at what the detection ends with: the HVDCP timeout
      alone makes it "plain DCP" at 2 A, on a result that says standard port. The guard puts 500 mA back at
      its next evaluation when `usb_type` says SDP, but only while the phone is awake. The battery was at 95 %
      and took 474 mA, so nothing was overdrawn here. To fix in the driver: in the wait and plain-DCP states,
      a finished detection that says SDP or CDP goes back to idle with the host limit. With v30 the trigger
      (a detection with USB data up) should no longer occur at a normal plug-in.
  - **v30 built and staged 4 Dec 16:50, NOT flashed: the guard can write the pull-up** (commit `28d168e`).
    `init.a6l-power.rc`: the guard's service is `group root system` (no SELinux change: its domain already
    may write the UDC's files, only the file mode refused it). `a6l-chg-guard.sh` Q11: a refused
    `soft_connect` write is logged (`ERROR: usb: write soft_connect disconnect refused ...`, once per
    direction and unplug). Vendor `0f487a4f` = v29 `b1b9aa4f` with exactly these two files changed (audit:
    1,517 file records, guard `32bffb3c`, rc `56246b71`); no module, boot stays `903db5a0`. Kits
    `v30-combined` and `v30-combined-revert` (back to vendor `b1b9aa4f`) staged in WSL and verified on the
    laptop; the v28 pair and the WSL image v28 are removed. Checks: guard simulation 184 ok three times (4
    new Q11 cases: a refused write is said once per unplug, the plug-in is then logged as detected with USB
    data up, the guard keeps running, and acts again once writes work); static test 123 ok (3 new checks),
    the same 14 old failures.
    - What v30 changes beyond the laptop replug: for the first time on these builds the guard's older
      rules act too (pull-up off on a wall charger, the rerun of the detection, the safety net that gives USB
      back after about a minute), so a wall charger must be tested again, Quick Charge included.
    - **v30 flashed 4 Dec 17:05 (t90), first boot with the cable in: as v29, and the guard is in group
      system.** Flash confirmed (vendor `0f487a4f` read back, worker exit 0; boot, dtbo, system skipped). The
      guard's process has `Groups: 1000`; no `dac_override` denial in this boot (at a boot with the cable in
      the guard has nothing to write, so this proves the group, not yet the write). Charger driver at 10.6 s,
      `the port is SDP, input limit 500000 uA` at 12.1 s, pull-up released at 15.8 s, guard at 90.1 s with its
      two lines in the kernel log; 135 modules; one kernel warning (the display-clock one); meter, gauge,
      e-ink clock, dual-screen daemon as before. **The plug-in itself needs hands.**
    - **v30 replug by hand, 4 Dec 17:26 (t90): the write works, and USB data is back up 175 ms later.** Cable
      out about 10 s, phone awake. `usb: cable out`, then `usb: soft_connect disconnect (online=0 ...
      present=0 ...)`: no refusal, no `dac_override`. But the disconnect of a configured gadget ends adbd's
      FunctionFS connection (`UsbFfs: connection terminated`), adbd reopens its control endpoint, the kernel
      unbinds the gadget (`UDC had already stopped`), and the gadget HAL binds it again and releases the
      pull-up (`gadget unbound (FunctionFS daemon restarted?), waiting to re-bind`, `bound to a800000.usb`,
      `A6L_USB_CONNECT_RELEASE_END`), all between 1154.87 s and 1155.05 s. That is the case v29's notes listed
      as not covered (unbind and bind inside one tick), and it is the normal case. At the plug-in the guard said
      so: `usb: cable in, but the UDC already saw a USB host: the pull-up was up ... detection not trusted
      (present=1 done=1 apsd=0x01/0x01 (SDP))`, and its `connect` met a started UDC (`UDC had already
      started`). The outcome was right this time (SDP, 500 mA, adb back 1 s after the plug-in, laptop:
      high speed, 500 mA) but the detection again ran with USB data up.
  - **v31 built and staged 4 Dec 17:45, flashed 4 Dec 21:36: USB data taken off a second time** (commit `886bf29`,
    guard Q12). When the UDC had seen a host before the disconnect (so the gadget had a configuration and
    adbd will reopen), the guard waits one tick (1 s) and writes `disconnect` again: the new binding has no
    configuration, so nothing reopens and the pull-up stays off until the plug-in. A cable put back within
    that second leaves USB data to the gadget's owner (logged); a second write that cannot be made is logged
    as an error; a UDC that had seen no host gets one write only (a second would only log `UDC had already
    stopped`). Vendor `243d285e` = v30 `0f487a4f` with `bin/a6l-chg-guard.sh` `32dc70b8` only (audit: 1,517
    file records, one changed). Kits `v31-combined` and `v31-combined-revert` (back to vendor `0f487a4f`)
    staged in WSL and verified on the laptop; the v29 pair and the WSL image v29 are removed. Checks: guard
    simulation 187 ok three times (3 new Q12 cases: an owner that answers the first disconnect with a
    connect is disconnected again; the next plug-in is then detected with USB data off; no second write
    when no host was seen), static test 124 ok, the same 14 old failures.
    - Not known until tried on the phone: whether the second disconnect really stays (nothing else binds the
      gadget while unplugged), and how adbd and the gadget service take the guard's `connect` at the plug-in
      (at boot the same order works: gadget bound, pull-up released later).
    - To test on the phone (hands needed): pull the cable 10 s, put it back in the laptop, press the power
      button if the screen is off -> `A6L_CHG_GUARD usb: cable out`, `usb: soft_connect disconnect`, `usb:
      USB data taken off a second time`, then `usb: cable in, detection done with USB data off: ... (SDP)`,
      `usb: soft_connect connect`, `[SDP]` 500 mA, adb back (`look-v31-replug.sh`); then a wall charger.
    - **v31 flashed 4 Dec 21:36 (t91):** vendor only, write acknowledged and read back (`243d285e`), no data
      wipe; the kernel log of v30 before the flash is `t91-kmsg-v30-before-v31.txt`. First boot
      (`t91-kmsg-v31-first-boot.txt`) is as on v30: 135 modules, no load problem, the same warning and error
      counts (1 WARNING, 0 BUG/Oops), no new kernel message; boot detection `SDP`, input limit 500000 uA;
      the guard started at 90 s with group system (`Groups: 1000`), no `dac_override` denial; battery 100 %,
      `Full`; adb up.
    - **v31 replug by hand, 4 Dec 21:39 -> 21:56 (t91): the plug-in is detected with USB data off, on a
      laptop port.** Cable out 17 min 11 s (laptop: disconnect 21:39:31, new device 21:56:42). Kernel log
      `t91-kmsg-v31-replug-1.txt`: `usb: cable out` at 192.03 s, `usb: soft_connect disconnect` at 192.24 s,
      adbd reopened and the gadget service bound again with the pull-up released at 192.81 s (as on v30),
      `usb: USB data taken off a second time` at 193.43 s. Nothing bound or connected the gadget after that:
      no UDC, adbd or gadget-service line until the plug-in, through 20 suspends of 50 s (1,000 s asleep,
      20.7 mA average, the figure of earlier builds; no aborted or short suspend). Plug-in at 218.97 s (the
      phone was asleep, the cable woke it): APSD `none` then `0x01/0x01 (SDP)` at 219.94 s, guard `usb: cable
      in, detection done with USB data off` at 220.68 s, `usb: soft_connect connect` at 220.82 s. The laptop
      enumerated at high speed, 500 mA; `[SDP]` max 500000 uA; adb back without adbd reopening its endpoint
      and without a new binding; no refused write, no `dac_override` denial. Open for this rule: a
      plug-in within the second between the two disconnects (simulated only).
    - **v31 on a Quick Charge 3 wall charger, 4 Dec 22:00 (t92, by hand, battery at 100 %): detected with USB
      data off, raised to 9 V, 2 A limit.** Kernel log `t92-kmsg-v31-wall-1.txt`. Laptop cable out at
      464.59 s (two disconnects, the second at 465.91 s), wall charger in at 467.51 s: APSD `0x01/0x08 (DCP)`
      at 468.49 s, guard `usb: cable in, detection done with USB data off ... (DCP)` and `normal
      icl=2000000`, USB data left off; `QC3 detected (APSD 0x47/0x48)` at 470.66 s, `QC3: requested 9000000
      uV (20 pulses)`, `ACTIVE QC3 usbin 8945312 uV, ICL 2000000 uA` at 472.97 s; guard `qc state=active
      qc=3 pulses=20`. 55 s on the charger, no APSD rerun, no guard error. Unplugged at 523.43 s (`unplugged
      (state active) -> idle`, guard `normal icl=500000`), laptop in 2.6 s later: `SDP` with USB data off,
      `soft_connect connect`, 500 mA, adb back.
      - Not shown by this test: a real charging current. The battery was full, so the input carried only
        the phone's own load (207 mA at 9 V) and the status stayed `Full`. Heat, the taper and the 2 A limit
        under load need a battery well under 100 %.
      - **New, not fixed: Android sees the wall charger as a USB port.** `healthd ... chg=u` and battery
        history `plug=usb` for the whole minute on the charger. The driver's power supply has `type=USB`
        whatever the port (the port kind is only in `usb_type`), and the health service is the stock
        example one, which reads `type` only. Android also has no `voltage_max` from the driver, so it
        counts 5 V on a 9 V charge. Effects: `BatteryManager` says "plugged: USB" on a wall charger, and the
        charging-speed wording is computed from 5 V. To correct with the next image (in the driver or in
        the health service; to decide).
      - Log noise only: on the wall charger the guard's repeated `disconnect` writes each log `UDC had
        already stopped` (469, 473, 492, 511 s: once at the detection, once when Quick Charge is active,
        then about every 19 s).
- **Night unplugged on v31 (t93: 4 Dec 22:06:25 -> 5 Dec 07:37:04, 9 h 31 min, airplane mode, e-ink clock
  live): no restart, 20.0 mA asleep, one 20 s stall with its culprit named, and a false 100 % at the plug-in.**
  Files `t93-*` on the laptop (`t93-read.sh`, `look-t93-stall.sh`, `look-t93-thp-charge.sh`).
  - Sleep: uptime continuous (36,096 s for a boot at 21:36); 605 suspends, 33,179 s asleep, 20.04 mA
    time-weighted (median 20.02), no suspend above 40 mA, none entered with the backlight on, `system vmin` for
    34,092 s; 595 lock frames, all `OK`. Charge count 3,750 -> 3,628 mAh (12.9 mA average), 100 -> 97 %.
    Awake gaps of about 31 s at 23:09:59, 01:10:31 and 05:11:00 (as in earlier nights, not looked into).
  - **The 20 s stall is `khugepaged`.** One stall, 5 Dec 01:48:00-01:48:20, kept by the stall recorder
    (`t93-stalls.txt`): `Freezing remaining freezable tasks failed after 20.008 seconds (1 tasks refusing to
    freeze, wq_busy=0)`, `task:khugepaged state:D`, stack `khugepaged -> collapse_single_pmd ->
    __filemap_get_folio_mpol -> folio_wait_bit_common -> io_schedule`: the kernel thread that merges pages
    into 2 MB pages was waiting for a file page and never reached its freeze point. Transparent huge pages
    are `[always]` on this kernel (`CONFIG_TRANSPARENT_HUGEPAGE_ALWAYS=y`; 383 MB of file huge pages, 2,937
    pages collapsed since boot); Android's generic kernel uses `madvise`. Why the page never arrived is not
    shown by the log (likely its read was queued behind something already frozen; 53 loop devices carry the
    APEX files). The daemon logged `main loop away 20.2 s ... it runs again, no restart (#1)`: the v27
    correction holds. To correct with the next image: `madvise` (init, and the kernel configuration for the
    next kernel build). The two stalls of the v26 night were not recorded with a task, so they are the same
    only by likeness.
  - **Plug-in at 07:37:04: clean detection, then a false 100 %.** `usb: cable in, detection done with USB
    data off ... (SDP)`, `soft_connect connect`, 500 mA, adb back (the cable woke the phone). But `healthd`
    went from `l=97 st=4` to `l=100 st=5` in 1.5 s and the battery does not recharge: `Full`, -9 mA, 4.32 V,
    charge count 3,627 mAh, battery SoC 95.46 %, `full_ref` re-latched to that value. Cause read in the
    sources: the charger driver sets `CHARGER_INHIBIT_BIT` (no charge when the battery voltage is already
    near the float voltage at the plug-in) and reports the inhibited state as `Full`; the gauge patch reports
    100 % and takes a new full reference whenever the charger says `Full`. After t84 (from 96 %) the charge
    did start, so the limit is near 4.30 V. Effect: up to about 5 % shown too high, and no top-up from 96-99
    %. To correct with the next image (charge at every plug-in as the stock kernel does; a full reference only
    from a real end of charge).
- **v32 built and staged 5 Dec 08:00, flashed 5 Dec 08:31: charge at every plug-in, the host limit after a disturbed
  detection, the charger type for Android, huge pages `madvise`** (commit `894438d`; vendor `19ebe930` = v31
  `243d285e` with two files changed, `lib/modules/qcom_smbx.ko` `22df95d0` and `etc/init/hw/init.qcom.rc`; boot
  unchanged). One new charger patch, `qcom_smbx-a6l-plug-state.patch`, on top of the four:
  - **2 A on a standard port (t85/t88).** The wait state and the plain-DCP state look at the finished detection
    again: when a re-run detection ends on a USB host (SDP or CDP) after the driver had already set the wall
    charger limit, the limit goes back to the host's (500 mA / 1.5 A) and the state machine to idle. Log line
    `A6L_HVDCP the detection ends on a USB host (...): input limit ... uA`.
  - **False 100 % and no top-up (t93).** The driver no longer sets the charge inhibit (`chg_inhibit`, read-only
    parameter, default 0 = as the stock device tree, which has no inhibit threshold; 1 = the upstream
    behaviour), and an inhibited charger reads `Not charging`; only the end of charge reads `Full`, so the
    gauge's 100 % and its full reference come from a real end of charge only. Log line `A6L_CHG: charge
    inhibit off (charging starts at every plug-in)`. The gauge module is unchanged.
  - **Wall charger shown as USB (t92).** The power supply's `type` follows the detected port (`USB_DCP` on a
    wall charger, `USB_CDP`, else `USB`) and `voltage_max` is listed (5 V, or the Quick Charge target while it
    is active); Android's health service reads both.
  - **The 20 s stall (t93).** `init.qcom.rc` writes `madvise` to `transparent_hugepage/enabled` at early-init
    (before any process starts). `khugepaged` still runs for regions that ask for huge pages, so a stall is
    less likely, not excluded; `never` is the next step if one comes back with the same stack. The tracked
    kernel configuration is unchanged (`CONFIG_TRANSPARENT_HUGEPAGE_MADVISE` for the next kernel build).
  - Checks: driver host test 145 checks pass (new: host result in the wait and DCP states, type per port,
    inhibit off/on), the trace with everything off equals upstream's 23 register writes with `chg_inhibit=1`;
    static tests 129 ok (the same 14 old B10/B12-B14/R6D failures); module ABI pass; repack audit: 1,517 file
    records, only the two files differ. The installed `init.qcom.rc` is not the repository's file (older radio
    comment, a `printk` block at its end, no seclabel lines), so the repack inserts the commit's six lines
    after the same line of the installed file and checks that nothing else changed.
  - Kits `v32-combined` and `v32-combined-revert` (back to vendor `243d285e`) staged in WSL and verified on the
    laptop; `flash-v32.sh` / `flash-v32-revert.sh` written. The v30 kits and the WSL image v30 are removed
    (kept: v31 and v32 pairs).
  - **Not known until it runs on the phone:** that clearing the inhibit bit starts a charge at once on a
    battery near full (also at a boot with the cable in); that Android shows "AC" and the right power on the
    Quick Charge charger; that `madvise` is enough against the stall; the real charging current, heat and
    taper from well under 100 %.
  - **v32 flashed 5 Dec 08:31 (t94): boots as v31, but the battery does not charge at all.** Vendor only,
    write acknowledged and read back (`19ebe930`), no data wipe; kernel log of v31 saved first
    (`t94-kmsg-v31-before-v32.txt`). First boot with the cable in the laptop (`look-v32-boot.sh`,
    `t94-kmsg-v32-first-boot.txt`): same warning counts as v31, 135 modules, guard running, `A6L_CHG: charge
    inhibit off`, port SDP 500 mA, huge pages `[madvise]` (18 MB of file huge pages, the same 2 h 40 later;
    v31: 383 MB), no freezer stall.
    - Seen as wanted: the percentage is the real one (95 %, v31 showed 100 %); Android gets `type=USB`,
      `voltage_max` 5 V, 500 mA on the laptop port (`USB powered: true`).
    - **Not as wanted: `Not charging` from the boot on, and still at 11:15 (2 h 43 later): 95 -> 87 %,
      4.29 -> 4.19 V, the battery giving 100-180 mA with the cable in** (`look-v32-charge.sh`,
      `look-v32-charge2.sh`). 4.19 V is far under any inhibit threshold (float 4.40 V; v31 started a charge
      from 96 %), so the charger did not simply stay inhibited by the battery voltage. `Not charging` is what
      the driver reports for the charger states "inhibit" (new in v32), "disabled" and for a battery
      over-voltage flag; the raw status register cannot be read on a user build, so which one is not known.
      The charger was in the state v31 called `Full` (inhibit or end of charge) through the reboot: the cable
      never left. Not yet tried: a fresh plug-in on v32. The charger's `voltage_now` / `current_now` read 0
      whenever it is not charging (upstream behaviour), the input itself is there (guard: 4.90 V, 400 mA).
      To add to the driver whatever the replug shows: the raw status and configuration registers in the log
      (at probe and at every change), the inhibit bit never set (the upstream table sets it before v32
      clears it), and a restart of the charge at probe when the cable is in.
    - **Side finding: the lock screen before the first unlock redraws 60 times a second.**
      `com.android.systemui` used 2 h 40 of CPU in 2 h 43 (surfaceflinger 52 min; 578,000 frames; windows
      StatusBar and NotificationShade; user state `RUNNING_LOCKED`, "Unlock for all features and data"),
      with stay-awake keeping the screen on; load average 3, battery 38 °C. That is where the 100-180 mA
      go (`look-v32-load.sh`, `look-v32-sysui.sh`, screenshot `t94-v32-screen.png`). It does not depend on
      the battery status: 59-60 frames/s with Android's battery service told Full, Charging or Discharging
      (`look-v32-sysui2.sh`, values put back with `dumpsys battery reset`). Not comparable with v31, where
      the phone had been unlocked (4 Dec 21:56) and gave 9-20 mA awake on the same port. To see: whether it
      stops once the phone is unlocked.
    - **Replug by hand at 11:21 (unplugged 19 s): a fresh plug-in does start the charge.** Detection with USB
      data off (SDP), connect, and `healthd` goes `st=4` -> `st=2` (Charging) 1.5 s after the plug-in; +295 mA
      into the battery 3 s later, +484 mA after 11 s (screen off), 470 mA input at 4.88 V; 87 -> 88 %
      (`look-v32-replug.sh`, `t94-kmsg-v32-replug-1.txt`, live capture). So the failure is the boot case only:
      the charger was left in its inhibit state by v31 (or put there by the upstream table, which sets the
      bit before v32 clears it), and clearing the bit does not take it out of that state, even at 4.19 V.
      A phone restarted on its charger near full would stay without charge until the cable is pulled. To
      correct in the next image: never set the bit, restart the charge at probe when the charger is found
      inhibited (the stock driver's "force recharge" is charging off, 50 ms, on), and log the raw charger
      state at probe and at every change.
    - After the replug the screen went off and the phone slept while plugged: the laptop saw it for under a
      second at each minute change (wake for the e-ink clock), adb unreachable until the screen was put on
      by hand at 11:29 (the open "USB while asleep" item; the charge went on meanwhile).
    - **The lock screen redraw stops with the first unlock** (11:29:34, user `RUNNING_UNLOCKED`): 0 frames/s
      afterwards (60 before). So it is the lock screen before the first unlock after a boot, with the
      screen kept on; whether v31 and older do the same is not known (to look at the next boot).
- **v33 in preparation, 5 Dec 12:40 (commit `33a3d81`, nothing built into an image): no boot left without
  charge, and the charger's own state in the log.** New charger patch `qcom_smbx-a6l-charge-restart.patch` on
  top of plug-state:
  - the init sequence leaves `CHARGER_INHIBIT_BIT` clear unless `chg_inhibit=1` (v32 set it, then cleared it);
  - at probe: `A6L_CHG boot: cable in/out, charger <state> (status, cfg2, enable, input cmd)`; a charger found
    inhibited with the cable in gets a forced recharge as Qualcomm's own driver does it (charging off, 50 ms,
    on), then an input suspend of 100 ms if it is still inhibited after half a second; the outcome is logged
    (`charge restarted (...): now <state>`, or a warning that it stays inhibited);
  - `A6L_CHG state: <old> -> <new> (status ...)` at every change of the raw charger state, when the status is
    read (healthd and the gauge read it); the first state of every plug-in is logged again.
  - Checks: driver host test 156 checks pass (new: restart by charging off/on, by the input suspend, nothing
    helps, charger already charging, no cable, `chg_inhibit=1` left alone, the state log), off trace equal to
    upstream's 23 writes; static tests 133 ok (the same 14 old failures); trial module build and ABI pass.
  - Not known: which of the two restarts the hardware answers to. After v33 the inhibit state can only come
    from before the driver loads (boot firmware or the PMIC's own default), so the phone may never show it
    again; the boot line will say what state every boot starts in.
  - The image waited for the reading of the Quick Charge test on v32 (t95, next entry), so that its findings
    go into the same image.
- **Quick Charge 3 wall charger on v32, 5 Dec 12:03-12:08 (t95, by hand, from 90 %, phone asleep most of the
  time): detection, the AC label and 9 V work; the voltage is lost step by step while the phone sleeps.**
  - Works: DCP found with USB data off, Android `plug=ac`, QC3 found, 20 pulses, `ACTIVE QC3 usbin 8847656 uV,
    ICL 2000000 uA`; into the battery +579..876 mA at 4.40 V, about 705 mA on average over four minutes
    (90 -> 92 %, 3,438 -> 3,485 mAh).
  - **Fails after four minutes:** USBIN went from 8.85 V to 7.87 V, `A6L_HVDCP ABORT undervoltage 3x, uV
    7871093` at 12:07:03; the return to 5 V (20 pulses down, then FORCE_5V) left **4.06 V**: the input was lost
    for about a minute (Android `plug=none`), then 5 V / 500 mA until the cable was pulled.
  - In those four minutes: four real suspends, each with `dwc3-qcom-legacy a8f8800.usb: port-1 HS-PHY not in
    L2` and `A6L QSCRATCH restore ...` at the resume. 8.85 -> 7.87 V is five 200 mV steps. Working hypothesis,
    **not proven**: one decrement step is lost per suspend/resume cycle (a pulse on D- when the USB PHY is
    suspended or resumed); FORCE_5V does not move a QC3 adapter in continuous mode, so the 20 pulses down
    ended one volt under 5 V.
- **v33 built and staged, 5 Dec 12:46 (commits `33a3d81` and `e750665`; NOT flashed): vendor `bd69229e` = v32
  `19ebe930` with `lib/modules/qcom_smbx.ko` only (audit: 1,517 records, one file differs; boot unchanged
  `903db5a0`).** On top of the charge restart above, a second charger patch
  `qcom_smbx-a6l-qc3-hold.patch`:
  - hold: in the active state a QC3 adapter is kept at the level read when the request was verified; more
    than 150 mV under it, increment pulses are sent (at most five per one-second poll) until it is back. The
    over-voltage, under-voltage and over-current aborts are unchanged. Log, first twenty then every fiftieth:
    `A6L_HVDCP QC3 hold: usbin ..., N pulse(s) up, now ... (count; PMIC count before -> after, limit)`;
  - back to 5 V: after the pulses down, a QC3 adapter is trimmed into 4.7-5.4 V by what USBIN reads (at most
    15 pulses either way, none when USBIN reads under 3.3 V = cable out), then FORCE_5V as before. Log:
    `A6L_HVDCP QC3 back to 5 V: usbin ... after N pulses down, M more pulse(s), now ...`.
  - Checks: driver host test 166 checks pass (new scenarios "hold": one, five and eight lost steps, nothing
    sent at or above the level, pulses without effect end in the old abort, trimmed return from below and from
    above, a normal return sends nothing more), off trace equal to upstream's 23 writes; static tests 136 ok
    (the same 14 old failures); module 74,744 bytes, ABI pass.
  - **Not known until it runs on the phone:** whether the PMIC sends increment pulses beyond its own limit
    (`HVDCP_PULSE_COUNT_MAX` = 20) when the steps were lost outside it; the hold line shows it (USBIN does not
    move, the PMIC counter stays) and the old abort follows, now with a clean 5 V. Where the steps are lost
    is also still open: the hold makes up for it, it does not remove it.
  - Kits `v33-combined` and `v33-combined-revert` (back to `19ebe930`) staged in WSL and verified on the
    laptop; `flash-v33.sh` / `flash-v33-revert.sh` written. The v31 kits and image are removed (kept: the v32
    and v33 pairs). To check after the flash: the `A6L_CHG boot:` line and charging after a boot with the
    cable in; whether the lock screen before the first unlock redraws at 60 frames/s again; then by hand the
    Quick Charge charger for 5+ minutes asleep, a plain 5 V charger, a night.
- **v33 flashed on the spare, 5 Dec 13:00-13:04 (t96; vendor `bd69229e` read back, boot/dtbo/system skipped as
  unchanged): a boot with the cable in now charges.**
  - `A6L_CHG boot: cable in, charger inhibited (status 0x46/0x80, cfg2 0x00, enable 0x01, input cmd 0x00)` at
    11.15 s: the charger is inhibited before the driver loads although the inhibit bit is clear and v32 was
    charging before the flash, so the state comes from before the kernel (PMIC default or boot firmware, at
    96 %), at every such boot.
  - `charge restarted (charging off and on): now disabled (0x47)` 0.1 s later, then `A6L_CHG state: disabled ->
    full-on (0x03)` at 12.77 s, after the port detection was run again. Status `Charging` from the first read
    (v32: `Not charging` until a replug). The first restart method was enough; the input suspend was not used.
  - Net battery current -4..-170 mA while "Charging": the laptop port gives 470 mA and the phone awake on the
    lock screen takes more (next point). Not a charger fault.
  - **The lock screen before the first unlock redraws at 60 frames/s on this boot too** (295 frames in 5 s,
    user `RUNNING_LOCKED`, screen kept on by stay-awake), so it is not a one-off of the v32 boot. The system
    image is the same as on v31/v32 (`4a2753bb`). Cause not looked for yet.
  - Otherwise as v32: 135 modules, no load problem, no new SELinux denial, guard lines as before, `[madvise]`,
    Android gets USB / 5 V / 500 mA. Three `clk-rcg2.c:136` warnings at display bring-up instead of one: the
    old intermittent one (v17, v20, v23, v24, v29 first boots also had three).
  - Not yet tested on v33: the Quick Charge hold (needs the wall charger and the phone asleep), a plain 5 V
    charger, a night.
- **Quick Charge 3 wall charger on v33, 5 Dec 15:00:21-15:11:48 (t97, by hand, from 92 %): 9 V held for the
  whole 11.5 minutes, no abort; but the screen stayed on, so the phone never suspended and the hold was not
  exercised.**
  - DCP, then QC3 found, 20 pulses, `ACTIVE QC3 usbin 8828125 uV, ICL 2000000 uA` 5.5 s after the plug-in;
    Android `plug=ac`; charger state `full-on -> taper` at once (4.40 V at 92 %); into the battery +929 mA at
    the start, +506 mA at 94 %; 3,478 -> 3,570 mAh = about 480 mA on average; 34.5 -> 33.0 °C. Unplug:
    `unplugged (state active) -> idle`, then the laptop port charges after 3 s.
  - **No suspend at all in that stretch** (Android history: `+screen` from before the plug-in to after the
    unplug; stay-awake keeps the screen on while plugged and it was not put off by hand). No
    `A6L_HVDCP QC3 hold` line, so USBIN never read 150 mV under 8.83 V in 11.5 minutes awake. On v32 (t95) it
    lost five steps in four minutes with four suspends: consistent with "one step per suspend/resume", still
    not proven, and **the hold itself has not run on the phone yet**.
  - Seen in passing: awake on a wall charger the guard writes the USB pull-up off again at every evaluation,
    one `udc a800000.usb: UDC had already stopped` line every 19 s (36 lines in this test). Log noise, to tidy
    in the guard.
  - To do again with the screen put off by the power button after the plug-in (5+ minutes).
- **Quick Charge 3 on v33 with the screen off, 5 Dec 15:45:52-15:53:13 (t98, by hand, from 97 %): the hold
  runs and fights, the loss is larger than one step per suspend, it still ends in the abort, and the new
  trimmed return to 5 V overshoots. v33 is not the fix for a sleeping phone.**
  - 14 suspend entries in 7 minutes, 8 of 50 s or more (410 s asleep, +235 mA into the battery on average
    while asleep), 9 with `HS-PHY not in L2` and `A6L QSCRATCH restore` at the resume.
  - `ACTIVE QC3 usbin 8925781 uV`; then at each resume USBIN read 8.71, 8.32, 8.13, 8.11, 7.93 V: **0.4 to
    0.8 V lower per real suspend** (t95 on v32 looked like 0.2 V). Hold lines: 1, 3, 4, 4, 5 pulses up gave
    +0, +0.41, +0.41, +0.63, +0.61 V, so about two pulses in three show in the reading 100 ms later (pulses
    lost, or the reading lags; not known). Several holds ran while the system was already entering suspend.
  - The PMIC does send increment pulses beyond its "limit" (`HVDCP_PULSE_COUNT_MAX` reads 0x54 = 9 V / 20):
    pulses 21+ raised USBIN. Its pulse counter (`QC_PULSE_COUNT_STATUS_1`) reads 0x00/0x00 before and after
    every hold: of no use here.
  - After 7 minutes (22+ hold pulses): `ABORT undervoltage 3x, uV 8125000`. Return: `QC3 back to 5 V: usbin
    5683593 uV after 20 pulses down, 15 more pulse(s), now 4160156 uV`: the 20 pulses down had only brought
    8.13 V to 5.68 V when it was read, the trim then sent 15 more decrements on a reading that was still
    moving and ended at 4.16 V: input lost (`plug=none`) until the cable was pulled 9 s later. **The trim as
    written in v33 makes this case worse, not better** (wrong: it trusts a reading taken 100 ms after a pulse).
    The whole return ran inside a suspend attempt (3.3 s with the driver's lock held: "3 tasks refusing to
    freeze").
  - What holds: awake (t97) the same charger, cable and image keep 9 V for 11.5 minutes without one hold. So
    the disturbance comes with system suspend. Lead to follow (from memory of Qualcomm's downstream QUSB2
    PHY driver, not re-read): it forces the PHY to non-driving mode while the charger owns D+/D-, because a
    controller power collapse otherwise disturbs the data lines; this kernel's PHY path has nothing of the
    kind. Not proven here that this is the mechanism.
- **v34 built and staged, 5 Dec 16:06 (commit `deb919b`; NOT flashed): vendor `22990ca3` = v33 `bd69229e` with
  `lib/modules/qcom_smbx.ko` only (audit: 1,517 records, one file differs; boot unchanged `903db5a0`).** Third
  charger patch of the day, `qcom_smbx-a6l-qc-awake.patch`:
  - **no system suspend while a raised Quick Charge adapter is plugged**: a wakeup source is held from the
    first voltage request (QC2 or QC3) until the cable is pulled (also released when the port turns out to be
    a USB host and at the driver's removal). Screen off as usual; plain 5 V chargers and USB hosts sleep as
    before. `hvdcp_awake=0` gives the old behaviour. Log: `A6L_HVDCP Quick Charge adapter raised: no system
    suspend until the cable is pulled` / `system suspend allowed again`. **This is a stopgap** resting on t97
    (awake: 11.5 minutes clean); the cause is in the USB controller/PHY suspend path and stays open;
  - back to 5 V: USBIN read every 200 ms until two readings agree within 60 mV (at most 3 s) before any trim
    pulse, then one pulse at a time with the same wait; a pulse down only on a settled reading (v33 sent 15 on
    a moving one);
  - hold log without the PMIC counter and limit; the hold stays as a second line.
  - Checks: driver host test 179 checks pass (new "awake": held once, kept after an abort and with
    `hvdcp_enable=0` while plugged, released at the unplug and the unbind, never on a plain wall charger or a
    host, off with `hvdcp_awake=0`; new "settle": a reading that falls for two more seconds is waited for and
    trimmed up without one pulse down, a reading that never settles gets no pulse down), off trace equal to
    upstream's 23 writes; static tests 138 ok (the same 14 old failures); module 77,752 bytes, ABI pass
    (new imports `pm_stay_awake`, `pm_relax`).
  - Cost to know: on a Quick Charge charger the phone does not suspend, so it uses its awake idle current
    from the charger for as long as it is plugged, e.g. a whole night.
  - Kits `v34-combined` / `v34-combined-revert` (back to `bd69229e`) staged in WSL and verified on the laptop;
    `flash-v34.sh` / `flash-v34-revert.sh` written; the v32 kits and image are removed (kept: v33 and v34
    pairs). To test after the flash: the Quick Charge charger with the screen off for 10 minutes (wanted: no
    suspend, no hold line, no abort), then the unplug (wanted: `system suspend allowed again`).
- **v34 flashed on the spare, 5 Dec 21:09-21:13 (t99; vendor only, read back and verified; boot, dtbo, system
  skipped as unchanged; data kept).** First boot with the cable in the laptop, from 100 %: as v33. `A6L_CHG
  boot: cable in, charger inhibited (status 0x46/0x80 ...)` at 11.11 s, restarted 0.1 s later, `disabled ->
  full-on` at 12.74 s after the APSD rerun (SDP, 500 mA); status Charging, 99 %, 470 mA from the port. The
  wakeup source is not taken on the laptop port (0 lines), guard running, 135 modules, no load problem, no new
  denial, no freezer stall. One `clk-rcg2.c` warning (v33's boot: three; the old intermittent display clock
  one). The two level-3 lines not in v33's first boot (`dwc3 ... request was not queued to ep0out`,
  `qcom_q6v5_pas ... Handover signaled, but it already happened`) are old intermittent ones (in the v31 and
  v32 captures too). The lock screen before the first unlock redraws at 60 frames/s on this boot too (303
  frames in 5 s). The two changes themselves need the Quick Charge charger and hands: see the next entry.
- **Quick Charge 3 on v34 with the screen off, 5 Dec 21:25-21:36 by hand (t100): 9 V kept for 10.7 minutes, no
  suspend, no correction, no abort.** Screen off at 21:25:24, charger in at 21:25:25 (from 98 %): `QC3
  detected`, `Quick Charge adapter raised: no system suspend until the cable is pulled` (once), `ACTIVE QC3
  usbin 8925781 uV, ICL 2000000 uA`, Android `plug=ac`. Until the unplug 642 s later: 0 suspend entries (Android's
  history stays `+running`), 0 hold lines, 0 aborts, no return to 5 V needed. At the unplug: `unplugged (state
  active) -> idle`, `system suspend allowed again`, and the phone suspended 6 ms later; a second suspend
  followed, so sleep is free again. Charge 3,741 -> 3,762 mAh (taper at 98-99 %), battery 36.3 -> 31.3 degC.
  Back on the laptop: SDP, 500 mA, Charging. The two warnings of the run are the old `mdss_ahb_clk status stuck
  at 'on'` of each suspend. **Not covered by this run:** the settle-aware return to 5 V on the phone (it only
  runs after an abort or with `hvdcp_enable=0`; host-tested only), a Quick Charge 2 adapter, a long session
  (a night) on the charger. **Still a stopgap:** the loss of the adapter's voltage across system suspend is
  not explained (USB controller/PHY suspend path). Noise left: the guard's `UDC had already stopped` every
  19 s awake on a wall charger (35 lines here); the guard's `qc` line keeps the last `target_uV` / `icl_uA`
  after the unplug (shown values only; the applied limit on the laptop port is 500 mA).
- **Night unplugged on v34, then the Quick Charge charger, 5 Dec 21:47 -> 6 Dec 10:31 (t101).**
  - Night, 21:47 -> 08:16 (10.47 h, screen off, airplane mode): 634 suspends, 36,687 s asleep, **20.02 mA
    asleep** by the meter (median 20.02; none above 40 mA; v31's night: 20.06), 99 % -> 96 %, gauge count
    3,771 -> 3,655 mAh (11.1 mA average by the gauge). No stall, longest time awake between suspends 30 s,
    backlight off at every suspend, e-ink clock 800 frames all OK, awake 1.5 s per minute cycle (median
    1,498 ms). Same as the night on v31: v32-v34 changed nothing in the sleep drain.
  - Morning on the Quick Charge 3 charger, 08:16 -> 10:31 (2 h 15, from 96 %, battery 20.5 degC): QC3 detected,
    wakeup source taken once, `ACTIVE QC3 usbin 8886718 uV`, no hold line, no abort, 0 suspend entries in
    8,122 s; `taper -> end of charge` after 50 minutes (Android `status=full` at 09:06), released at the unplug.
    **The screen was on for the whole session** (woken by the power button before the plug-in, stay-awake 15
    keeps it on while plugged), so this is a long awake session, not a second screen-off test (t100 is the
    screen-off one). Guard noise: 421 `UDC had already stopped` lines.
  - Why 96 % -> full took 50 minutes: the battery was at the float voltage (4.403 V of 4.40 V) within 8
    minutes, so the whole session was the constant-voltage phase, where the battery sets the current, not the
    adapter: 221 mA at 8 min, 172 mA at 22 min, 131 mA at 36 min, 102 mA at 49 min, end of charge at 50 min
    (about 100 mA). About 122 mAh went in (3,654 -> 3,776 mAh, 3.2 % of the capacity). It continues the taper
    of t97 (929 mA at 92 %, 506 mA at 94 %). The displayed level stayed at 98 % until the end of charge, then
    went to 100 %. The configured fast-charge current (2.4 A) has never been seen: no run from a low battery.
- **A day asleep, a video drain and the first Quick Charge from a low battery on v34, 6 Dec 13:34 -> 7 Dec
  14:01 (t102; same boot, uptime continuous).**
  - Asleep unplugged 6 Dec 13:34 -> 7 Dec 08:57 (19.4 h): 100 % -> 93 %, 20.13 mA asleep by the meter (1,171
    suspends, none above 40 mA), no stall, clock frames all OK.
  - Video in a loop, screen on, 08:58 -> 11:58 (3.0 h, ExoPlayer, hardware decoder `c2.v4l2.avc.decoder`,
    brightness 2084/4095, airplane mode): 93 % -> 33 %, 3,538 -> 1,265 mAh = **755 mA average** (healthd
    readings 520-840 mA, mostly 660-680), battery 20 -> 35 degC. That is about 5 h of video from a full
    battery. **Looks high for this class of phone; not investigated, and no stock figure to compare with.**
  - **Quick Charge 3 from 33 %, screen off, 11:58 -> 14:01 (2 h 03):** QC3 detected, wakeup source taken,
    `ACTIVE QC3 usbin 8769531 uV, ICL 2000000 uA`, one hold pulse as the load came on (8.61 V under 0.92 A
    input), then none; no abort, 0 suspends in 7,371 s, released at the unplug. **2.50 A into the battery,
    constant from 34 % to 71 %** (stock DT: fcc-max 2.4 A), battery voltage 4.12 -> 4.40 V; from 71 % the
    constant-voltage taper: 2.0 A at 77 %, 1.0 A at 88 %, 0.54 A at 94 %, 0.24 A at 98 %, 0.15 A at 99 % when
    unplugged (not yet at the 100 mA end of charge; the stock DT has the same `fg-chg-term-current` 100 mA).
    Times from the plug-in: 50 % at 12.6 min, 60 % at 21 min, 70 % at 29 min, 80 % at 38 min, 90 % at 58 min,
    95 % at 77 min, 99 % at 116 min. Battery 35.5 degC at the plug-in (warm from the video), peak 43.3 degC
    at 60-70 %, 34.3 degC at the end; the guard stayed `normal`.
  - Not seen: the warm limit (the battery stayed under 45 degC), a charge from below 33 %, the end of charge
    of this run.
- **Awake power, first look, 7 Dec 14:19-14:35 (t103; v34 on the laptop port, screen on, backlight 2084/4095;
  system power estimated as 0.88 x USB input power minus the power into the battery, good for comparing).**
  - **Found: the codec service's `V4L2DeviceThread` spinning at 100 % of a fast core** (policy1 held at
    2,150,400 kHz; 85 % system time, no voluntary context switch in 5 s) with the gallery (Glimpse, ExoPlayer)
    paused in the background and still holding `c2.v4l2.avc.decoder`. Its CPU time (8,606 s at 14:21:31)
    places the start at 11:58, when the screen was turned off with the power button during playback; from
    09:23 to 11:58 (playing) the same thread used about 20 s. So it did not cost anything during the video
    loop, but it ran through the two hours of Quick Charge (the phone is awake there) and until 14:23.
    Home screen with the thread spinning: about 2.06 W; without it: 1.37-1.44 W, so **about 0.65 W** for it.
  - It ended when the gallery came back to the front (decoder released at 14:23:29). Not reproduced by
    MEDIA_PAUSE followed by Home after 30 s of playback. Not yet reproduced with the power button: the key sent
    over adb put the phone to sleep and onto its secure lock screen (adb only came back at a minute wake-up,
    four tries; the laptop port drops at every suspend, the known "USB while asleep" item).
  - **Likely mechanism (source read, not traced: no root shell).** `V4L2DevicePoller::devicePollTask`
    (external/v4l2_codec2, upstream code) polls the device with POLLIN|POLLOUT whenever buffer polling was
    scheduled, and re-arms it at once when no buffer was reported. The kernel's `v4l2_m2m_poll_for_data`
    answers EPOLLERR immediately while neither queue has a buffer queued. With the screen off during
    playback the output surface is gone, the capture buffers are all handed out and none comes back, the
    input runs dry: both queues are empty, poll returns at once, the task re-arms and loops. A pause with the
    capture buffers still queued in the driver blocks normally, which fits the failed reproduction.
    Fix to write: do not re-arm on POLLERR; the next queued buffer schedules the poll again (it already
    calls `schedulePoll`). Needs a vendor image (the service's library), not built.
  - Playback itself (30 s, 1280x720 H.264, hardware decoder): about 2.24 W against 1.4 W on the home screen.
    GPU at 370 MHz for 97 % of the time (19 MHz on the home screen), all eight cores 17-20 % busy (6-8 % on
    the home screen), gallery process 32 % of a core, SurfaceFlinger 17 %. On the battery this morning the
    same loop read 660-680 mA (about 2.6 W). The layer table during playback was not captured (the second
    start of the video failed: the gallery reopened on its grid).
  - Also seen on the home screen: `glink-smem` about 300 interrupts/s and 1,200 function-call IPIs/s with
    airplane mode on (`com.android.phone` and a `qmi_msg_handler` worker steadily busy); the three
    home-screen layers are all composed by the GPU (CLIENT). Not looked into.
  - Left on the phone: gallery force-stopped twice and reopened on its grid, screen woken, lock screen
    showing (needs the owner's unlock). Scripts `look-video-1..6.sh`.
  - Not tested yet on any version: a Quick Charge session from a low battery (all runs started at 92-98 %,
    where the charger tapers).
- **Screen-off during playback redone by hand, and the poll fix built as `v35-combined`, 7 Dec 21:01-21:25
  (t104; v34 on the laptop port). Not flashed.**
  - The owner's sequence: video started 21:01:31, power button 21:01:37, power button again 21:01:51. No
    spinning thread afterwards (no device thread left, no decoder held). It could not show the spin either
    way: on the laptop port the phone suspended 3 s after the screen-off (`PM: suspend entry` at kernel
    67165.85), which the Quick Charge adapter had prevented in the morning (v34 keeps the phone awake there).
  - What it showed instead is the consequence noted with v21: `A6L venus: system suspend with 1 session(s)
    open: 1 dropped (2 since probe)`. After the wake the gallery set a new surface, `VIDIOC_QBUF failed` on
    CAPTURE at 21:01:54.56, the decoder went `Decoding => Error`, ExoPlayer reported a playback error
    (`setSurface() is valid only at Executing states; currently at Released state`). **A video left open
    across a sleep has to be reopened by hand.** Open: needs the firmware's own power collapse (PC_PREP and a
    warm resume) or a decoder that re-creates its session.
  - The spin mechanism, now checked in the sources (still not traced on the phone): the thread is the
    poller (`V4L2DeviceThreadPoller`); in kernel 7.2.3 `v4l2_m2m_poll` only calls `v4l2_m2m_poll_for_data`
    when POLLIN/POLLOUT are asked, and that returns EPOLLERR at once while neither queue is streaming with a
    buffer queued; venus uses `v4l2_m2m_fop_poll`.
  - **Fix: v4l2_codec2 patch 0012** (commit `a0a1a04`). After such a POLLERR the poller keeps the request
    armed but waits without asking for buffers (10 ms doubling to 250 ms); `schedulePoll()` at every QBUF and
    `stopPolling()` interrupt the wait, a device event ends it. Chosen over "do not re-arm" so that a wake-up
    missed for any other reason costs at most 250 ms; idle cost 4 wake-ups a second. Two log lines:
    `No buffer queued on either queue for N ms: polling every 250 ms until one is queued` (after 1 s) and
    `Buffers queued again after N ms with none`.
  - Build: `external/v4l2_codec2` = HEAD + 12/12 of the series (0011, the bound on pending parameter sets
    committed on 20 Nov, applied and built for the first time; 0012 new). Only `libv4l2_codec2_v4l2.so` was
    rebuilt, in the release build directory (`out-user`, the one the spare's vendor comes from), with that
    build's own compile and link commands (`v35-ninja.sh`; ninja itself would also have rebuilt a libc object
    whose source file has a newer date and unchanged content, left alone). 0 warnings. `7acfe169` ->
    `9b0df48c`, same size, same NEEDED list and imports; the only export that differs is `V4L2Device::poll`
    (two more parameters), which no other file imports.
  - `v35-combined`: vendor `fa2f5773` = `22990ca3` with that one file (1,517 records compared), boot
    `903db5a0` unchanged. Kits `v35-combined` / `v35-combined-revert` (back to `22990ca3`) staged and
    verified on the laptop; `mk-flash-v35.sh`, `start-flash-v35.sh`, `poll-flash-v35.sh` written, not run.
  - To check after the flash: a video plays, seeks, pauses, resumes and ends as before; power button during
    playback on the laptop port (if the starved state arises within the 3 s before the suspend, the first log
    line appears); the same on the Quick Charge adapter, then the poller thread's CPU time after ten minutes
    (near zero expected, against one full core).
  - How the video reaches the screen: with the player open (`ViewActivity` in front, not playing after its
    error) SurfaceFlinger's table has four layers, all CLIENT, the video's surface (0,210-1080,2130)
    included; the home screen was all CLIENT too. So every frame is composed by the GPU and none goes to a
    display plane, which fits the GPU sitting at 370 MHz during playback. Why the composer puts nothing on
    planes: not looked into. Not captured while a video was actually playing.
  - Left on the phone: launcher in front, gallery in the background, no decoder held. Scripts
    `look-video-7..9.sh`, `show-v4l2-*.sh`, `v35-*.sh`, `build-v35.sh`, `repack-vendor-v35.py`.
- **`v35-combined` flashed on the spare, 7 Dec 21:30-21:34 (t105), with the owner's yes.** Vendor only
  (`fa2f5773`, read back and verified; boot, dtbo, system skipped as unchanged), `worker_exit 0`.
  - First boot (cable in the laptop) as v34: charger found inhibited at 10.9 s, restarted, `full-on` at
    12.5 s, Charging at 99 %; the wakeup source not taken; guard 2 lines; 135 modules, no load problem;
    warning counts identical to the v34 first boot; no freezer stall.
  - Codec service: running since boot with the rebuilt library (one start, no linker error in the log),
    its `c2.v4l2` codecs listed. Playback itself not tried: the phone is on its lock screen before the first
    unlock (still redrawing at 60 frames/s there: 301 frames in 5 s).
  - To do by hand: a video plays, seeks, pauses, resumes and ends as before; power button during playback
    on the Quick Charge adapter for ten minutes, then back on the laptop to read the poller thread's CPU
    time and the two new log lines.
  - Superseded v33 kits and image removed in WSL and on the laptop (`clean-kits-v33.sh`); kept: v34 and
    v35 kits with their reverts. Revert from v35: `flash-v35-revert.sh` (back to `22990ca3`).
- **Night on v35, plugged into the laptop port, screen kept on, 7 Dec 21:33 -> 8 Dec 08:58 (t106): 99 % ->
  72 %, warm, and one restart by itself at 02:15:42.** The owner found the phone warm and at 72 % in the
  morning (unplugged 08:55:31, unlocked 08:55:50, replugged 08:58:18). Read-only, `t106-*`.
  - **The drain is the lock screen before the first unlock, not v35.** Stay-awake (set to 15 for adb) kept
    the screen on, and the phone sat on that lock screen all night, restart included. Since the 02:16 boot
    (uptime 24,231 s at 08:59:40): `com.android.systemui` 23,342 s of CPU (main thread 12,521 s, RenderThread
    9,626 s), `surfaceflinger` 7,359 s, `hwc3-service.drm` 2,459 s; system UI drew 1,398,945 frames in
    24,266 s (58 per second), and 0 in 5 s once unlocked. All cores 24.8 % busy, the fast cluster at
    2,150,400 kHz 74 % of the time, GPU at 465 MHz 42 % and 588 MHz 52 %. Battery: 1 % every 25-27 minutes
    all night, about 91 mA out of the battery on top of the port's 470 mA at 4.88 V, so about 2.4 W drawn;
    battery 37-38 °C in the night (31.5 °C at 08:58), cached sensor values 45-49 °C on the SoC, skin 40.4 °C,
    no throttling state.
  - The codec service used 2 s of CPU since boot, has no poller thread and logged none of patch 0012's lines:
    it never opened a decoder. v35's fix is still untested on the phone.
  - **Restart at 02:15:42, cause not known.** Laptop: `usb 3-2` gone at 02:15:42.43, back at 02:16:05.78;
    nothing else in the laptop's journal, no job of ours running but the capture loop. What is established:
    - Not a reboot Android asked for: boot reason history `reboot` with no sub-reason (the flashes read
      `recovery`), `sys.boot.reason.last=reboot`, and the file systems were not unmounted (`metadata`:
      journal `recovery complete` and a full e2fsck pass, `userdata` full pass with an extent tree fixed,
      `fs_stat` 0xb = unclean shutdown; the 21:32 boot found `metadata` clean).
    - Not a kernel panic that reached the meter's notifier: PM660 reads PON_REASON1 0x11, POFF_REASON1 0x02
      (PS_HOLD), OFF_REASON 0x80, the record of an ordinary restart (same as 10 of the 14 earlier dumps
      kept), where a panic asks for a warm reset and leaves 0x10 / OFF_REASON 0x40 (t32, t65, t70). No new
      fault bit on either PMIC.
    - Not heat: 45-49 °C on the SoC, and a critical trip powers off, it does not restart.
    - Left: a reset the kernel did not announce (firmware watchdog or secure-world reset), or a restart
      call outside the panic path. `memory kept across the last restart: no (marker 0xffffffff)`, 0 crash
      records, drop box without a last kernel log, as at every restart on this port. `powerup_reason=HRST`
      on the command line is passed at every boot and says nothing. The hardware watchdog service is not
      enabled (`persist.vendor.a6l.watchdog`).
    - The laptop's capture loop had the kernel log up to about 02:15:40 and lost it: it keeps two snapshots
      and the first one of the new boot replaced them. Last Android battery-history flush before: 02:02:49.
    - First restart of this kind since at least 5 Dec 13:03 (the four entries of the history).
  - **To catch the next one (laptop side, running since 8 Dec 09:08):** `live-kmsg-loop2.sh` puts the last
    two kernel snapshots and the last 1,500 Android log lines aside under `kept/` when the phone stops
    answering, notes a restart when the uptime goes backwards (`live2.events`), dates its lines and runs
    7 days (stop: `touch live2.stop`). It only helps while the phone is on the laptop port.
  - **Video test on v35 by hand, 8 Dec 10:43-10:50 (t107): no spinning thread, but the fix's own path is not
    shown to have run.** Sequence from the logs: off the laptop 10:43:53, Quick Charge adapter 10:44:10 (QC3
    found, 9 V after 2.3 s, 2 A, `no system suspend until the cable is pulled`), video started 10:44:31
    (`c2.v4l2.avc.decoder`, 1280x720), power button 10:44:36.7 after 5.5 s of playback, screen back on
    10:49:56 (5 min 19 s off, not ten), adapter out 10:50:05 (`system suspend allowed again`), laptop 10:50:09
    (SDP, adb back).
    - 0 suspends during the test (the adapter hold works), the decoder session stayed open across it
      (`1 session(s) open, staying powered`), no `VIDIOC_QBUF failed`, no `Decoding => Error` after the
      screen came back (the t104 failure needs a suspend).
    - `V4L2DeviceThreadPoller`: 0.05 s of CPU for the whole session (1,757 voluntary switches), and 0
      switches in 10 s afterwards with the gallery in the background still holding the decoder: blocked in
      poll, not looping. On 7 Dec the same thread used a full fast core from the screen-off on.
    - Neither of patch 0012's log lines appeared, so the "no buffer on either queue" state did not last one
      second in this run: the run did not reproduce the 7 Dec condition (that one came after 2 h 35 of looped
      playback; this one after 5.5 s). The spin has been seen once and the fix has not been seen at work.
      A closer repeat: let a video play a few minutes (looping if possible) on the adapter before the power
      button. No way to hold the phone awake with the screen off on the laptop port without root.
    - Seen in passing: with the surface gone the service's `VideoFramePoolF` thread retries about 70 times a
      second (upstream retry delay capped at 16 ms) for as long as the gallery holds the decoder: 1.6 s of CPU
      in 7 minutes, small. Battery 84 % at 10:52, 30.3 °C.
  - **The lock screen redraw before the first unlock: found (t108, 8 Dec 10:56-11:15, spare restarted with the
    owner's yes, left locked). It is the date of the quick-settings header, which is not even visible there.**
    - Reproduced at once after the restart: 296 frames in 5 s, user `RUNNING_LOCKED`.
    - Trace (`atrace gfx view wm input`, 4 s, `t108-trace-1.txt`): 230 frames, all in the `NotificationShade`
      window; each frame of system UI's main thread is `traversal` = `measure` (11 ms) + `layout` + draw of the
      full window (damage 0,0-1080,2340), with no `animation` or `input` callback; the next frame is scheduled
      0.1-5 ms after the previous one ends, outside `doFrame`. So a posted callback asks for a layout after
      every frame.
    - Not the notification on the lock screen ("Discover Trust"): snoozed for 45 s (row gone), still 58
      frames/s. Not the clock nor the "Unlock for all features and data" text: system UI's own log buffers
      show both handled once a minute.
    - **The view:** three, then twelve view-hierarchy dumps (`cmd window dump-visible-window-views`, decoded
      by `t108-views-decode.py`): the only view that changes is `id/date`, a `VariableDateView` in the shade
      header (`split_shade_status_bar`, INVISIBLE, alpha 0 on the lock screen). Its measured width alternates
      0 / 180 px and its text layout is thrown away in every second dump, while it is laid out 0 px wide
      (left = right = 40).
    - **The mechanism (source read, `VariableDateViewController`):** the date picks a long pattern, a short
      one or an empty text from the width it is measured with, and posts the text change. Laid out at 0 px it
      switches to the empty text; with the empty text the next wrap-content measure offers the whole row, and
      the clause `lastWidth == 0 && shadeInteractor.isAnyExpanded` (true on the lock screen) lets that
      measure choose the long pattern again; the layout then gives it 0 px again. One text change, so one
      full layout of the 1,107-object shade window, per frame, for ever.
    - Why the date gets 0 px before the first unlock only: not established. The header's centre guidelines
      (`center_left`, `center_right`, meant to sit at the cutout edges 420 and 660: cutout 420-660, header
      1080 wide with 40 px paddings) are both at x = -957 in that state. To compare after an unlock.
    - **What it costs in real use: little.** The lock screen switches off after 10 s on its own
      (`userActivityTimeout=10000`); the night of 7-8 Dec needed stay-awake to hold it on. Without stay-awake
      the loop only runs while the lock screen is lit between a boot and the first unlock.
    - A fix is a change in system UI (frameworks/base), so a system image; not written. The shell cannot set
      `persist.debug.trace_layouts` on this build (SELinux), and system UI is not profileable: the view dumps
      were the way in. Scripts `t108-*.sh`; nothing left changed on the phone.
    - **After the owner's unlock (8 Dec 12:41-12:46, `t108-after-unlock.sh`, `t108-shade-2.sh`,
      `t108-shade-3.sh`): the misplaced guidelines are not a lock-screen state, they are there all the time.**
      - Home screen: 0 system UI frames in 5 s; the loop stops with the lock screen.
      - Shade pulled down (`cmd statusbar expand-notifications`, header state `QQS Header`): the date is still
        0 px wide (left = right = 40) in ten dumps of ten and does not flip; `center_left` and `center_right`
        are still both at x = -957. So the date is missing from the pulled-down shade on this build. With quick
        settings fully open the date is 180 px wide (40-220): that constraint set does not tie it to the centre
        guide.
      - Frames with the shade down: about 470 in the first 10 s, then 0 (counted every 5 s for 40 s). Those
        frames have `animation` callbacks and no `measure` / `layout` (3 s trace, `t108-trace-2.txt`): an
        animation that ends, not the date loop. What animates for 10 s is not looked at.
      - **Probable cause (source and library read, not yet shown on the phone):**
        `ShadeHeaderController.updateConstraintsForInsets` computes the guide offset as
        `(view.width - paddings - cutout width) / 2`. It runs from the inset listener, which is installed in
        `onViewAttached`, and again only when the insets change, on a density or font-scale change, or on a
        large-screen switch. If the first insets arrive before the header's first layout, `view.width` is 0
        and the offset is (0 - 40 - 40 - 240) / 2 = -160. The layout library ignores a negative offset
        (`Guideline.setGuideBegin` / `setGuideEnd` in constraintlayout-core 1.1.0-alpha05 only store values
        above -1, checked with `javap`), so both guides are left with no position at all, and the date, tied
        by `centerCutoutConstraints` to end at `center_left`, gets no room. The path taken is the centre one:
        the barrier sits at 900, yet the date is not given the 147-900 span the no-cutout path would give.
      - Not explained: why the text flips only before the first unlock (same 0 px afterwards, no flip), and
        why other phones with a centre cutout would not show the same (nothing here says they do not).
      - **Shown on the phone (8 Dec, with the owner's yes, `t108-density.sh`, `t108-density-2.sh`):** density
        400 -> 420 for 4 s and back (`wm density`, restored and checked; system UI pid unchanged, no keyguard),
        which re-runs the computation with the header laid out. The guides moved from -957 to 419 and 661. The
        date was then placed after the clock (155) but still empty: its controller was stuck on the empty
        pattern and nothing re-measured it. After one full opening of quick settings (where the controller
        always re-picks) the date stays 180 px wide next to the clock (145-325) with the shade down, in five
        dumps of five. So the guide offset computed at width 0 is the cause. This holds until system UI next
        starts; the build is unchanged.
      - The flip before the first unlock, read again with this: the date is re-measured only when its own text
        change asks for a layout, so the loop feeds itself on the lock screen (shade "expanded") and stops for
        good, stuck on the empty text, once a measure happens with nothing expanded (home screen). Fits what
        was seen; not traced.
      - **Fix written, not compiled, not flashed:**
        `rom/android/patches/frameworks/base/0008-a6l-shade-header-guides-at-real-width.patch`
        (`ShadeHeaderController.kt`, 19 lines added, 3 removed; in the Lineage tree too, all eight
        frameworks/base patches pass the pipeline's applied-check). It recomputes the guides whenever the
        header's width changes (layout listener, posted), and uses the no-cutout constraints while the offset
        is negative. With the guides right the date has 145-419 to live in, the long date fits, and the flip
        cannot start in either state. To check after a flash: before the first unlock, 0 frames on the lock
        screen and guides at 419 / 661; date visible in the pulled-down shade. It needs a system image.
  - **Before the next system image (wiring check, 8 Dec, read-only: `v36-wiring-check.sh` .. `-3.sh`,
    `v36-phone-build.sh`).**
    - The spare's system is the user build of 13 Oct (release-keys, `ro.system.build.date` 13 Oct 12:59); no kit
      since has touched the system partition. `out/` holds a system image of 8 Oct; the pipeline has no active
      prep.
    - Patch 0008 is in the repo and in the Lineage tree, and the pipeline's prep applies every `*.patch` under
      `rom/android/patches`. All 9 frameworks/base patch files match the tree byte for byte (files rebuilt from
      the project's HEAD plus the patches).
    - **But prep, as written, would stop in its patch loop on today's tree, before any build:**
      - Stacked patches: the loop tests each patch alone (`git apply --reverse --check`, else forward), which
        fails once a later patch rewrites the same lines. Aperture 0002 and Settings 0001-0003 fail that test
        although the tree matches the repo exactly. `audio/patches/apply-hal-patches.sh` already solves this
        for whole series (`--project`, `--patch-dir`); the loop does not use it for these projects.
      - Wrong path prefix: `external/tinyalsa_new/0001` and `frameworks/av/0001-0003` name their files from the
        tree root, but the loop applies inside the project. They are in the tree (applied by hand) and can
        never pass the loop.
      - Drift: `external/drm_hwcomposer/0003` was revised on 20 Nov; the tree still has the older text
        (`hwc/HwcDisplay.cpp`, 2 lines). `system/core/0001` (adb off by default on user, 20 Nov) is not in the
        tree; the loop would apply it.
      - Tree changes no patch under `rom/android/patches` carries: frameworks/base `HintManagerService.java`
        (no Power HAL: dummy support info; from 18 Sep, source in `research/framework-hint-v56/`),
        drm_hwcomposer `hwc3/CommandResultWriter.h` and `hwc3/ComposerClient.cpp`, and host-side fastboot files
        in system/core. A fresh tree would not have them.
    - **Repaired the same day (commit 398c575; `v36-edit-series.py`, `v36-edit-pipeline.py`,
      `v36-patches-align.sh`, `v36-look-*.sh`, `v36-owner.sh`):**
      - `audio/patches/apply-hal-patches.sh` takes several `--patch-dir` (one series, in the order given) and
        patches that create files; the pipeline's prep runs every project under `rom/android/patches` through
        it (drm_hwcomposer: eink 0001, switcher 0002, then rom/android, as one series). The per-patch loop and
        the two separate composer steps are gone. `check-android-overlays.sh` follows.
      - The four tree-root paths are project-relative now.
      - Tree-only changes exported as patches, tree unchanged: frameworks/base 0009 (hint manager without a
        Power HAL), drm_hwcomposer 0007 (simpledrm client target format, from 17 Sep), system/core 0000 (host
        fastboot), and `0001-a6l-tree-carry.patch` for build/make, build/soong, boringssl, google-highway,
        minigbm and skia. A scan of every project in `.repo/project.list` leaves one backup file
        (`build/make` `init.vndk-nodef.rc.a6l-orig`) that no patch names.
      - `hardware/interfaces` 0022 is contained in audio 0005 (its two files are identical with and without
        it); renamed `.absorbed-by-audio-0005`, no longer applied.
      - Tree: drm_hwcomposer `hwc/HwcDisplay.cpp` brought to the repo's 0003 (2 lines; old file kept as
        `v36-HwcDisplay.cpp.before`).
      - Ownership: about 10,000 files of the tree, of `/home/a6l/rom-v2` and 127 of `out-user` belonged to root
        (left by steps run as root, the v35 library rebuild among them) and stopped prep; `chown` to a6l.
    - **Release prep passed (tag `rel1`, 8 Dec 13:31, `build-release.sh prep`):** every project = HEAD + its
      whole series; prep applied the two pending reviewed patches (audio 0008, system/core 0001 adb off by
      default on user). The tree is now in release mode (`A6L_RELEASE=1`, SELinux prep applied). The 49
      workspace/tree differences it lists are the expected ones (diagnostic sources not synced, generated
      files, the SELinux prep's own rewrites of four rc files).
    - **The build has not started: `build-release.sh check` refuses on disk.** C: has 66 GiB free and the WSL
      virtual disk (890 of 1024 GiB) could grow by 134 GiB; the guard wants C: free minus that growth to stay
      above 8 GiB, so about 76 GiB more free on C:, or the owner's `A6L_ACCEPT_VHDX_RISK=1`. Inside WSL 301
      GiB are free, of which about 184 GiB are blocks the virtual disk already holds.
    - Disk on 8 Dec: 302 GiB free inside WSL, 69 GiB free on C:. The release check wants 185 GiB in WSL and
      refuses if the growth of the virtual disk could fill C:; to re-run (`build-release.sh check`).
    - **Guard corrected, build started (8 Dec 15:12).** The owner will not free C: and wants no full rebuild.
      The 185 GiB and "5-6 h" figures were for a build into an EMPTY output folder (12 Oct). `out-user` has
      held a complete user build since 13 Oct (350,000 ninja actions; tree not re-synced since 14 Sep), and
      its product folder is 13 GiB. `build-release.sh` now asks for 30 GiB when `out-user` is complete and
      stops the build if C: falls below 20 GiB (`A6L_C_FLOOR_GIB`; a stopped build resumes). The check passes
      with no override (af00821).
      - C: free space swings by tens of GiB with the Windows page file (17 -> 28 GiB in one minute while the
        WSL machine took memory; C: read 47 to 97 GiB during the afternoon). The virtual disk stayed at
        890.32 GiB and is not a sparse file.
      - WSL disk on 8 Dec: 654 GiB used. `out` (debug build of 8 Oct) 131, `out-user` 127, prebuilts 60,
        `.repo` 31, `/root` 129 (not this project), `/home/a6l/kernel` 27, `pm-retention-work` 16,
        `rom-v2` 9. The October cleanup tiers are gone already. The owner keeps `out` (8 Dec) so a debug
        build stays a short incremental one; about 25 tracked tools still name that folder.
    - **First runs of the release build found three defects, each before or early in compiling:**
      1. The pipeline exported `OUT_DIR` as an absolute path (20 Nov change, never run). soong's
         `test_package` (`continuous_native_tests`) rejects a host jar outside a relative `out*` path, and
         ninja would have treated all of October's relative-named outputs as foreign. Fixed: relative when
         inside the tree (79c814b).
      2. `kernel, needed by recovery.img, missing and no known rule`: `lineage_gsi_arm64.mk` sets
         `TARGET_NO_KERNEL_OVERRIDE := true`, which switches off Lineage's `kernel.mk`, the only rule that
         copies `TARGET_PREBUILT_KERNEL`. Fixed in `BoardConfig-release.mk` (edd0301).
      3. `radio/minradio/sim/RadioSim.cpp`: unnamed `serial` parameter under a log macro that reads it
         (20 Nov change, never compiled). Fixed (9b9d52b).
      4. `lineage.updater.uri cannot exceed 91 bytes`: the release address with `{device}.json` is 95 bytes
         (flagged on 29 Sep in `rom-r6-build-20260929.md`, left open). Now the same file with its name written
         out, `.../main/updater/a6l.json`, 90 bytes; the two tests that pin it follow.
      The third run was a real incremental build: about 9,750 actions, 32 min to reach 17 %. The fourth ran
      with ninja's keep-going (`A6L_JOBS="8 -k"`) and reported defect 4 as its only error.
    - **Build passed (8 Dec 16:28), sign passed (9 min, 217 key arguments, no APEX without a release key):**
      platform signer = release, otacerts (system and recovery) = the release certificate only, user,
      non-A/B, full recovery image with the installed `sdhci-msm.ko`. SystemUI recompiled (patch 0008 is in).
    - **The update packaging step (`ota`) then found four more defects:**
      5. `can't determine the cache partition size` then an assert in blockimgdiff: the release board file had
         `BOARD_CACHEIMAGE_PARTITION_SIZE` empty. Real size 268435456 (256 MiB,
         `firmware/raw-backup-20260914/partition-map.json`; adb on the user build cannot read partition
         sizes). Setting it is not enough: the build writes `cache_size` to misc_info only when it builds a
         cache image (`gsi_release.mk`: `PRODUCT_BUILD_CACHE_IMAGE := false`), so
         `make-ota-from-signed.sh` reads the board value and adds it to the copy it packages (4ebb10e, c37055d).
      6. VINTF check, kernel part: `No kernel entry found for kernel version 7.2`. With a kernel in the build
         the target-files record its version and config. `PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS :=
         false` in `release.mk` (4e92f01).
      7. VINTF check, manifest part: `Device manifest does not specify Shipping FCM Version`. The built vendor
         manifest has no `target-level`; assemble_vintf in this tree no longer derives it from
         `PRODUCT_SHIPPING_API_LEVEL` (the comments in `BoardConfig.mk` and `lineage_gsi_a6l.mk` that say so
         are out of date). The packaging step now passes `--skip_compatibility_check` (581967f). **Open:**
         declaring a target-level (202604) is a compatibility decision that changes what the phone reports
         and turns the HAL requirements of that level into build errors; not done, not assessed.
      8. Our own last check never matched: a literal backspace byte stood where `\b` was meant in the
         boot-path pattern of `make-ota-from-signed.sh` (since 20 Nov). Now an exact match of the quoted path.
      A trial on a copy of the signed build then passed every check of the script (package 1,635 MiB:
      system and vendor block data, our boot 903db5a0 body, recovery, `pre-device=a6l`, `post-sdk-level=37`).
    - **Release `rel1` complete (8 Dec 17:32): prep, build, sign, ota, images all PASS in one run** (12 min:
      build 3, sign 6, ota 2). Version `24.0-20261208-UNOFFICIAL-gsi_a6l`, user, release-keys,
      `ro.build.date.utc=1796746907`. In `/home/a6l/release-build/rel1` (7.9 GiB):
      - `ota/lineage-24.0-20261208-UNOFFICIAL-gsi_a6l-signed.zip` 1,714,800,866 bytes, sha256 `c79252f1…`,
        with `ota/a6l.json` (feed entry) and `ota/recovery.img`;
      - `images/`: `boot.img` 903db5a0 (the boot on the spare since 27 Nov), `dtbo.img` 69251122,
        `recovery.img` 16814dc1, `system.erofs` 2cad8b1b, `vendor.erofs` af1b1cd9.
      Receipts in `firmware/extracted/release-rel1/`. **Nothing of it has run on a phone**: not the system
      (patch 0008, adb off by default), not the vendor's 20 Nov fixes, not the recovery, not an update.
      Disk after the chain: C: 98 GiB free, vhdx 890 GiB (unchanged all day), 289 GiB free inside WSL. Six
      sleep-wake test kits that v35 superseded were removed from `rom-v2` (test, v3, v9, v15, v34 and its
      revert; 2.3 GiB); v35 and its revert stay.
    - **`rel1` system + vendor flashed on the spare, 9 Dec 09:16-09:22 (t109, owner's yes: "ok flash it
      then"). The spare boots `rel1` with its data and unlocks, but has no USB at all: nothing enumerates on
      the laptop port, with USB debugging off or on, before or after a restart. Cause found 11:10 over
      Wireless debugging: the framework's USB service has never run on this port (see the last sub-bullet);
      until `rel1` USB only existed because init forced adb on at every boot.**
      - Before: file-by-file comparison of the `rel1` vendor with the v35 one on the spare (927 files): 878
        identical, 2 new (`bin/install-recovery.sh`, `etc/recovery.img`; no `applypatch` and no
        `vendor_flash_recovery` rc in the image, so the ROM does not write the recovery by itself), 49
        changed. The 17 changed kernel modules differ only in their 20-byte build-id (same `srcversion`).
        Every other change is the newer side (20 Nov fixes, `/cache` in fstab, `stall_test=1` dropped from
        `misc.txt`, radio on by default in `init.qcom.rc`). System: 360 of 7201 files changed.
      - Kits `kit-r7c-rel1-20261208` and `kit-r7c-rel1-revert-20261208` (WSL `rom-v2`; laptop
        `rom-r7c-rel1-20261208`, `-revert-`), staged with the update tools of `main` like v35: keep-data,
        changed partitions system + vendor, boot and dtbo skipped as unchanged, same platform certificate
        (4fcf4243), offline dry run passed on the laptop. The revert kit goes back to system 4a2753bb +
        vendor fa2f5773 and starts from the diagnostic recovery.
      - Flash: predecessor verified, system and vendor written and read back (`readback_verified`),
        `invariants_unchanged` (recovery still 8ecb8e9e = the diagnostic one), `worker_exit 0`. The phone
        left the recovery at 09:22:17 (laptop kernel log) and nothing has enumerated on that port since:
        no adb, no fastboot, no USB device at all (10 min wait, then more). Before the flash: 100 %, adb on
        (`adb_enabled=1`), stay-awake 15.
      - Suspects, none confirmed: the gadget service of 20 Nov (`a6l_gadget_core.cpp`: an unbind that
        really unbinds, and `bind()` now fails and unbinds when the `soft_connect` write fails, where the
        13 Oct one only logged it); a boot that does not finish (first boot of two months of framework
        patches on kept data). The laptop capture loop `live-kmsg-loop2.sh` is running again and takes logs
        as soon as adb is back.
      - Owner, 09:40-10:52: the phone is on and unlocked (so the boot finishes); USB debugging was OFF in
        Settings; switched on by hand, still nothing on the port (two 9 min watches); restarted from the
        power menu with the cable in the laptop, still nothing (watched to 11:03).
      - Why USB debugging was off: `system/core` patch 0001 (20 Nov, first shipped in `rel1`) stops init
        from forcing `persist.sys.usb.config=adb` on a user build. On the 13 Oct system init set it at
        every boot (`ro.adb.secure=1`), the early-adb rule of `init.a6l.usb.rc` bound adb before the
        framework, and `AdbService` copied the property into the setting. USB on this phone has therefore
        only ever come from that early rule plus the gadget service ADOPTING its binding.
      - Reading of the source, not confirmed by a log: on `rel1` the gadget service has to build the gadget
        itself in both cases. Debugging off: the framework asks for MTP (the charging default) and nothing
        was bound. Debugging on: `usbd` asks for adb at `late_start`, a moment after the early rule bound
        it; the 20 Nov service adopts only a binding whose controller state is already `configured`
        (the host has not finished enumerating by then), so it unbinds (the unbind is real since 20 Nov)
        and rebuilds. That from-scratch path (unbind, unlink, apply, bind, `soft_connect`) has never run
        to the end on this phone: the 13 Oct service returned "apply failed" whenever it did not adopt,
        because its `none` unbind was always refused. Which step fails now is not known.
      - The spare keeps no log across a restart on a user build (`a6l_bootlog` is debug-only, pstore does
        not survive), so the diagnostic recovery cannot show it. Route chosen: Wireless debugging. The
        laptop's adb (28) cannot pair; adb 33.0.3 from the tree's `prebuilts/runtime` is now on the laptop
        as `~/A6L-usb-20260915/adb33`, run on its own server port 5038 with the built-in discovery
        (`ADB_MDNS_OPENSCREEN=1`) so the old server and the capture loop are left alone
        (`rel1-wifi-look.sh`). Discovery found nothing on this Wi-Fi (no announcements reach the laptop at
        all), so the owner read the address off the Wireless debugging screen; `adb33 connect` worked at
        11:07 with no pairing (the laptop's key was already trusted).
      - **Measured over Wi-Fi, 11:08 (`t109-kmsg-rel1-wifi.txt`, `t109-logcat-rel1-wifi.txt`; uptime 4667 s,
        so the owner's restart was at 09:50):** `24.0-20261208-UNOFFICIAL-gsi_a6l`, `user release-keys`,
        Enforcing, `/cache` mounted (ext4, 232M), USB powered 500 mA, 100 %. `persist.sys.usb.config=none`
        and `sys.usb.config=none` although `adb_enabled=1`. `service check usb`: **not found**; `pm list
        features` has no USB feature; no `UsbService`/`UsbDeviceManager` line in the logcat since boot, nor
        in the saved boots of the earlier builds (t84, t101, t102). The gadget service (pid 798) logged
        nothing: nobody called it. `usbd` ran 0.14 s and exited (it only asks for adb when the persistent
        property says adb). The kernel log has no bind and no `soft_connect` since boot. adbd, started by
        the Wireless debugging switch, loops on "timed out while waiting for FUNCTIONFS_BIND".
      - **Cause (source, this tree):** two gates keep the framework out of USB on this phone.
        `SystemServer` starts `UsbService` only with `android.hardware.usb.host` or
        `android.hardware.usb.accessory`, and the product declares neither (`hals/hals.mk`, which copies
        the accessory file, is not inherited; `usb/usb.mk` leaves it out on purpose: no AOA).
        `UsbService` then creates `UsbDeviceManager` only if `/sys/class/android_usb` exists, which is an
        Android-kernel class the mainline kernel does not have. So nothing has ever asked the gadget
        service for MTP or tethering, the USB debugging switch never reached the gadget (it is
        `UsbDeviceManager` that writes `persist.sys.usb.config` and asks for adb), and the 29 Sep design
        (docs/android-usb-20260929.md, "framework: UsbDeviceManager opens ... at boot") was never true on
        the phone. The 20 Nov init patch only removed the forced adb that hid this. The earlier reading
        above (gadget service failing from scratch) is withdrawn: that path has simply never been called.
      - Not fixable from the shell of a user build (no root; `svc usb` needs the missing service). Fix =
        next build: let `UsbService` and `UsbDeviceManager` start when the gadget service is declared
        (frameworks/base patch), then test what has never run: the service building MTP/adb from nothing,
        the UDC state monitor, the USB preferences screen, tethering. Wi-Fi debugging stays the way in
        until then.
    - **Release `rel2` = `rel1` + frameworks/base patch 0010, built and flashed on the spare 9 Dec (t109,
      owner's yes "Yes, flash it"). The phone now enumerates on USB as an MTP device: the framework USB
      service and the gadget service's from-scratch path work.**
      - Patch 0010 (`rel2-usbsvc-fix-write.py`, commit 69b0582): `SystemServer` starts `UsbService` and
        `UsbService` creates `UsbDeviceManager` also when the AIDL gadget HAL is declared; the HAL handler
        skips the `android_usb` state file when it does not exist.
      - Build 11:14-11:27 (`A6L_TAG=rel2`, prep, build 4 min, sign, ota, images all PASS):
        `24.0-20261209-UNOFFICIAL-gsi_a6l`, system 4659a220, vendor 6bf64b70, boot 903db5a0 and dtbo
        69251122 unchanged, recovery image 8a967d14 (not flashed), update package
        `lineage-24.0-20261209-UNOFFICIAL-gsi_a6l-signed.zip` in `/home/a6l/release-build/rel2`. Checked
        before staging: the patch string is in `services.jar` of the image; system differs from `rel1` in
        76 files (build.prop, `services.jar` and the recompiled service code); vendor in 22 (the embedded
        recovery copy and its script, `odm/etc/build.prop`, 17 modules that differ only in the build-id,
        same `srcversion`); still no `applypatch` and no flash-recovery rc.
      - Kits `kit-r7c-rel2-20261209` / `kit-r7c-rel2-revert-20261209` (revert = back to `rel1`), laptop
        `rom-r7c-rel2-20261209`, `-revert-`, both verified with an offline dry run. Flash 11:30-11:36: the
        spare was sent into the diagnostic recovery over Wi-Fi adb (`reboot recovery`), serial checked,
        predecessor verified, vendor and system written and read back, `invariants_unchanged`,
        `worker_exit 0`.
      - After the restart, laptop kernel log 11:37:25: `New USB device found, idVendor=18d1,
        idProduct=4ee1`, Product A6L, Manufacturer Hisense, one interface (class 6, "MTP"), 500 mA. That
        is the charging default with USB debugging off.
      - **USB tests on `rel2`, 12:08-12:14 (`rel2-usb-look.sh`, `rel2-usb-functions.sh`, `-2.sh`;
        `t109-kmsg-rel2-boot.txt`, `t109-logcat-rel2-boot.txt`):**
        - The owner switched USB debugging on at 12:08:40: MTP gone and `18d1:4ee7` (adb) on the laptop
          0.6 s later, already authorized; `persist.sys.usb.config=adb` is now saved. `service check usb`:
          found. State CONNECTED/CONFIGURED comes from the UDC monitor. No USB-related denial.
        - `svc usb setFunctions` with adb kept: mtp `4ee2`, ptp `4ee6`, rndis `4ee4` (laptop `rndis_host`
          interface), ncm `4eec` (`cdc_ncm` interface), default `4ee7`; each switch bound in about 0.1 s,
          every callback status 0.
        - File transfer, phone unlocked: the laptop's file manager backend mounted the phone (1 storage,
          14 top-level entries), a test file was copied to `Download`, read back identical, and removed.
        - The laptop's port reset by its MTP backend (12:10:12) closed adbd's FunctionFS; the gadget
          service logged "gadget unbound ..., waiting to re-bind" and was bound again 0.5 s later.
        - Laptop-side trap, not a phone fault: with two adb servers running (5037 and the Wi-Fi one on
          5038) the second one took the cable after that reset and the first showed no device. The 5038
          server is stopped now.
        - **Restart with USB debugging saved, 14:00:49 (`rel2-restart-test.sh`, owner's yes;
          `t109-kmsg-rel2-boot2.txt`, `t109-logcat-rel2-boot2.txt`): pass.** adb answered 25 s after
          `adb reboot` (phone uptime 17 s), boot completed after 68 s, and the laptop saw exactly one
          enumeration (`18d1:4ee7` at 14:01:11) for the whole boot. Order on the phone: init's early-adb
          rule starts adbd at 13.4 s, `usbd` asks the gadget service for adb at 15.9 s (bound at 16.1 s),
          and the framework USB service, started at 14:01:36, reads the functions back as "adb, applied"
          and leaves the gadget alone: no second bind. `persist.sys.usb.config=adb` and the switch survive.
          No USB-related denial.
        - Log noise seen at that start, none of it fatal: `UsbPortManager` finds no USB port HAL (none is
          declared; no Type-C role reporting, as before), `/dev/usb_accessory` is absent (accessory mode
          is left out on purpose), and the Lineage trust handler asked for the `usb` service once before
          it was published (a start-up race inside `UsbDeviceManager`, logged as a stack trace under
          `SystemServiceRegistry`; the trust USB restriction is not set; not seen on the 11:37 boot).
        - **Unplug and replug on the laptop, 20:53 (`rel2-replug-look.sh`; `t109-kmsg-rel2-replug.txt`,
          `t109-logcat-rel2-replug.txt`): adb comes back, but the charge guard did nothing at the unplug.**
          Laptop: disconnect 20:53:27, `18d1:4ee7` again at 20:53:38, authorized. Phone: battery unplugged
          at 24752.7 s, plugged at 24762.6 s, no suspend in between.
          - On v35 the guard logged `usb: cable out` about 1.8 s after every unplug and took USB data off
            (`t107-kmsg.txt`, three unplugs). Here: no guard line and no `soft_connect` write in the 10 s
            the cable was out. The UDC therefore stayed "configured" while unplugged, Android's USB
            service saw no disconnect, and at the plug-in the host's reset closed adbd's FunctionFS
            ("gadget unbound ..., waiting to re-bind", bound again 0.5 s later). The laptop case still
            ends well; the open risk is a wall charger, where USB data must be off for the detection.
          - Not explained. The guard runs (`ps`: its 1 s ticks), the script in the image is the repo's
            (`32dc70b8`), and the only denials are the two for `/dev/kmsg_debug` at its start. What is
            new on `rel1`/`rel2`: the guard runs in its own domain `a6l_chg_guard` (the release prep
            drops `seclabel u:r:vendor_modprobe:s0`), and this was its first unplug there. Built policy
            read (`rel2-guard-look.sh`): parameters, UDC and power-supply rules are present. Not
            readable from a shell on a user build: `usb_port`, the UDC state, the `vendor.a6l.chg.*`
            properties. Candidates: `usb_port` not read as `present=0` in this domain, or the pull-up
            handling switched off (`persist.vendor.a6l.chg.pullup`, never set on purpose).
          - Reading after the charger test below: the guard and its new domain are not the cause (two
            later unplugs were handled in 1.5 s and 2.6 s). At 20:53 the driver's own detection missed
            the unplug too: no "A6L_HVDCP cable in, polling APSD" at the plug-in, no SDP result logged,
            charging back after 3 s instead of 1 s. Both read the PMIC's plug-in status bit live, so
            that bit most probably stayed set for the 10 s while the power path was off (`online=0`).
            Why is open. What was particular: first unplug after a boot with the cable in, 6.6 h after
            the end of charge at 100 %. One miss in three unplugs.
          - Way to find it (guard Q13, for the next image; `sim-power.sh` PASS, 190 checks): when
            `online=0` and `present=1` hold over two evaluations 2 s apart, with the guard not
            suspending the input, the guard says so once per episode with the port and the input
            voltage. Diagnostic only, nothing is written to the pull-up.
        - **Quick Charge adapter, 21:00:44-21:18:19, then back on the laptop (`rel2-charger-look.sh`;
          `t109-kmsg-rel2-charger.txt`, `t109-logcat-rel2-charger.txt`): pass.**
          - Unplug from the laptop: `usb: cable out` after 1.5 s, USB data taken off twice (as on v35).
          - Plug into the adapter 2 s later: DCP after 1.0 s, detection done with USB data off, QC3
            authenticated after 3.2 s, 9 V requested and reached (8.93 V) 5.5 s after the plug-in, input
            limit 2 A, "no system suspend until the cable is pulled". The adapter stayed at 9 V for the
            17.5 min, no abort, no suspend. Battery at 100 %, so the current says nothing (0.39 A input).
          - Unplug from the adapter: back to idle, suspend allowed again, `cable out` after 2.6 s. Plug
            into the laptop 4 s later: SDP, detection done with USB data off, pull-up given back,
            `18d1:4ee7` and adb at 21:18:28. Android's USB service followed each step (DISCONNECTED at
            21:00:45, CONFIGURED at 21:18:27). No denial from the guard.
        - **USB tethering from Settings, 10 Dec 09:10:58-09:12:51 (`rel2-tether-after.sh`,
          `rel2-tether-laptop-net.sh`; `t109-logcat-rel2-tether.txt`, `t109-kmsg-rel2-tether.txt`): comes
          up and stops cleanly; traffic through the phone not measured.**
          - Phone: Settings asked for USB tethering, the USB service asked the gadget service for
            rndis + adb (bound in 0.1 s), `usb0` got its address server, upstream = `wlan0`. No tethering
            offload HAL (software path, as expected). At the stop: back to adb only. No error line, no
            denial in the window.
          - Laptop: `18d1:4ee4`, `rndis_host` interface, address from the phone 2.6 s after the link came
            up, and its network manager made the phone its default route and DNS 6 s later.
          - Not measured: a ping or a download through the phone. The laptop could not be reached from
            the PC from the moment tethering started until the owner restarted the laptop's Wi-Fi
            (09:16:21), 3.5 min after tethering had stopped. The laptop's logs show its Wi-Fi associated
            and nominally default again from 09:12:51, with no disconnect; the tether network did not
            overlap the home network. Cause not found, and nothing shows it on the phone's side.
        - Not yet tested: traffic through the tether (needs a recorder running on the laptop, since the
          laptop drops off the PC), Quick Charge from a low battery on a release build (current, heat),
          the "Use USB for" screen by hand.
    - **Update from Settings: route, and the recovery switch (10 Dec).** The owner dropped the tethering
      repeat (not a feature they use) and asked to move on to updates from Settings, the gate for the main
      phone.
      - What an update needs here (non-A/B): the Updater hands the package to the **recovery**, which
        writes system, vendor and boot and restarts. The Updater of this tree has "Install local update"
        (`UpdateImporter`), so a first test needs nothing published. It refuses a package only if its
        timestamp is **older** than the running build's (`InstallUtils.getBlockedReason`, strict `<`).
        `origin/main` has no `updater/a6l.json`, so "check for updates" on the spare shows an error until
        the feed is published (publishing needs the owner's yes).
      - The obstacle: the spare's recovery partition holds the diagnostic recovery V75-usb (`8ecb8e9e`,
        written 27 Sep through EDL entered from **stock** Android). It is the flashing tool's transport and
        the only proven rescue, and it cannot install an update. The Lineage recovery (`recovery.img` of
        the release, also `/vendor/etc/recovery.img`, byte-identical) has never run on the phone. Fastboot
        is unreliable on this ABL and has no RAM boot; EDL entry from our kernel is unproven. Writing the
        Lineage recovery over the diagnostic one would therefore have no proven way back.
      - **Recovery switch** (owner's yes, 10 Dec): `rom/release/recovery-switch/`. From the running
        Android, `adb shell setprop debug.a6l.recovery check|diag|lineage|diag-force|lineage-force` starts
        one init service that writes the chosen image plus zeroes up to 64 MiB into the recovery partition,
        drops the page cache, reads the partition back and compares its sha256 (three tries, then a loud
        failure); result in `logcat -s a6l_recsw`. `check` writes nothing. The partition hash with the diagnostic image is exactly the one the flashing
        tools pin (`8ecb8e9e…b304`): the image is shipped without its zero tail (21,323,776 bytes) and
        refused unless image + zeroes gives the hash of its manifest.
        - Policy: the script is labelled `vendor_install_recovery_exec` and runs in the platform's own
          domain for this job (`system/sepolicy/vendor/vendor_install_recovery.te`: recovery partition rw,
          drop_caches, vendor shell and toolbox). No rule is added. Images under `/vendor/etc`,
          `/dev/zero`, the by-name links, logd and reading `debug.*` are open to every domain; the shell
          may set `debug.*`. No ioctl is used (the partition size is probed by reading its last block and
          one past it).
        - A first version also let `check` read the bootloader message (one read-only rule on
          `misc_block_device`). The release build stopped on it at the policy link (09:58): the platform
          forbids misc to every domain but a named few (`neverallow`, `private/domain.te`). Rule and read
          removed. `check-a6l-sepolicy.sh user` had passed that rule: it linked against the userdebug plat
          of `out/`, where secilc fails at the known mediacodec mismatch and reports nothing after its
          first failure. The check now uses the user build's own intermediates (`out-user`) when they
          exist, and warns when it cannot. Proved at 10:14 (`sepcheck-negative.sh`): the tree passes
          with `intermediates=out-user`, and the same tree plus that rule fails on
          `misc_block_device` (`domain.te:1721`).
        - Opt-in at build time: `A6L_RECOVERY_SWITCH=1`, which `build-release.sh` sets unless told 0 (also
          recorded in the pipeline's prep record). **Open decision before the main phone**: with the
          switch, whoever may use adb on the phone (and any system-uid app) can install the diagnostic
          recovery, which gives a root shell.
        - Checked off the phone: `tests/sim-recovery-switch.sh` (toybox, dash) 26 checks with stand-in
          images and with the real two; `a6l_selinux_prep.py services --prep` (the service gets its
          domain); 8 checks in `rom/tests/test-rom-static.sh` (that test's 15 other failures, all in the
          debug boot-log simulation, are the same on the last commit).
      - **The bootloader message matters for the first start of the Lineage recovery.** In this tree
        `reboot recovery` makes init write `boot-recovery` into misc when the command field is empty
        (`init/reboot.cpp`), and only a recovery that runs the `recovery` program clears it. Every kit
        flash so far passed the tool's check "message empty or `bootonce-bootloader`" after
        `adb reboot recovery`, and misc is not all zeroes (1 MiB hash `ade06376`), so the spare most
        probably still carries `bootonce-bootloader` from an old `reboot bootloader`: init then leaves the
        message alone and the restart into recovery is one-shot (PMIC reboot reason). The first 4 KiB
        cannot be told from the records (the tool keeps only the 1 MiB hash, and misc has other content
        further in), and Android may not read misc outside a few platform domains. To be confirmed from
        the diagnostic recovery's root shell at the `rel3` kit flash, before the first restart into the
        Lineage recovery: with that command present, a Lineage
        recovery that fails to start costs one forced power cycle and Android is back. Once the Lineage
        recovery has run, it clears the message; from then on `adb reboot recovery` writes
        `boot-recovery`, which the diagnostic recovery does not clear (its root shell can).
      - Order of the test, each step with the owner's yes: flash `rel3` by kit (and read the first
        4 KiB of misc there); `check`; `diag-force`
        (rewrites the same image: proves the write path at no risk); `lineage`; restart into the Lineage
        recovery (screen, keys, adb, exit to Android); "Install local update" with a release package;
        `/cache/recovery/last_log`; `diag` to put the flashing transport back.
      - Builds of `rel3` on 10 Dec. 09:25-09:44 without the switch: all phases pass (never staged,
        replaced). 09:45-09:58 with the switch and the misc rule: stopped at the policy link (above).
        10:00-10:13 with the switch and no rule: check, prep and build pass (build 11 min); the
        unsigned target-files has the switch, partition hash with the diagnostic image `8ecb8e9e...b304`
        (the kit tool's value), with this build's Lineage recovery `1ec8f974...5a00`. **The sign phase
        was refused by the script's own disk check** (10:13): C: had 47.4 GiB free and the check wants
        48 (8 + the 40 GiB the vhdx might grow while signing). Not overridden without the owner.
      - **`rel3` signed and complete (10 Dec 14:02).** With the owner's yes, the sign phase ran with
        `A6L_ACCEPT_VHDX_RISK=1` for that one run (13:51-13:58); ota and images ran under the normal
        check. Images: boot `903db5a0` and dtbo `69251122` (unchanged), system `984c910d`, vendor
        `95305c25`, recovery `38704f49`. Recovery partition hash once written by the switch:
        diagnostic `8ecb8e9e...b304`, Lineage `4f2bbc72...881a` (the unsigned build's `1ec8f974` no
        longer applies: signing changes the recovery's keys). Package
        `lineage-24.0-20261210-UNOFFICIAL-gsi_a6l-signed.zip`, post-timestamp 1796893335.
      - Independent look at the finished vendor image (`rel3-image-look.sh`): switch script, rc and
        charge guard equal the repository; the Lineage recovery in vendor equals the release's
        `recovery.img`; diagnostic image and manifest give `8ecb8e9e`; file label present; no rule on
        misc; the simulation run on the image's own files passes (26). Against `rel2`: five files
        added (the switch), one policy line (its label), and 17 modules that differ by their 20-byte
        build id only (same size, sections, srcversion and vermagic; the same 17 differed between
        `rel1` and `rel2`).
      - Kits staged and verified in WSL and on the laptop (14:05): `rel3` (system + vendor, keep-data,
        the recovery partition is not part of a kit) and `rel3-revert` (back to `rel2`: system
        `4659a220`, vendor `6bf64b70`).
      - **`rel3` flashed on the spare 10 Dec 14:24-14:31 (t110, owner's yes).** Kit tool: predecessor
        verified, boot and dtbo skipped, vendor and system written with read-back, invariants
        unchanged. adb on USB 15 s after the restart, boot complete after 67 s, `24.0-20261210`,
        user/release-keys, Enforcing, data kept. Denials in the boot: the same 50 as the `rel2` boot,
        plus two from my own `ls`/`grep` as shell on the switch script and the guard. No fatal
        exception.
      - **The switch answers on the phone (14:33, `recsw.sh check`, writes nothing):** the service
        starts in its domain and finishes in 3 s; the partition holds the diagnostic recovery
        (`8ecb8e9e...b304`); the diagnostic image would give the same hash (manifest ok); the Lineage
        image would give `4f2bbc72...881a`, the release's record. No denial for its domain.
      - Bootloader message: the direct read in the diagnostic recovery printed nothing (one toybox
        start per block device, slow there, hit the script's 20 s limit; corrected in
        `mk-flash-rel3.sh` for the next visit). Settled by inference instead: the kit tool checks at
        every flash that the first 4 KiB of misc are empty or `bootonce-bootloader`
        (`RomUpdateEngineV1.py:83-85`), and it runs after an `adb reboot recovery`, on which init
        writes `boot-recovery` into an empty command field. The check passed again today, so the
        command field holds `bootonce-bootloader`, init leaves it alone, and a restart into recovery
        stays one-shot. misc as a whole (1 MiB hash `ade06376`) is unchanged since 9 Dec.
      - Kits: the `rel1` pair is kept after all: `rel1-revert` holds the only staged copy of the v35
        debug images (the last build with root). Kept pairs: `rel1`, `rel2`, `rel3`.
      - First recovery write by the switch, 10 Dec 16:57 (owner's yes for this write): `recsw.sh diag-force`
        rewrote the diagnostic recovery over itself. `writing diag (5206 blocks, then 11178 of zeroes)
        over diag`, then `RESULT mode=diag-force ok slot=diag sha256=8ecb8e9e... written and read back
        (was diag, tries 1)`, 4 s for the write and read-back, service stopped, no denial for
        `vendor_install_recovery`. A same-content rewrite reads back the same hash whether or not the
        bytes landed, so the proof is `/proc/diskstats` for the recovery partition (`recsw-diskstats.sh`,
        read-only): 131072 sectors written since boot = exactly one 64 MiB slot, in 131 writes.
        `check` afterwards: slot = diag `8ecb8e9e`, Lineage would give `4f2bbc72`. Phone unchanged:
        Enforcing, 100 %, up 2 h 27, no restart.
      - Known gap in the switch: it judges a write by the read-back hash only and logs the `dd` exit
        codes only when the hash is wrong. That is enough for `diag` / `lineage` (the hash must change).
      - **Lineage recovery written, 10 Dec 16:59** (owner's yes for this write): `recsw.sh lineage`:
        `writing lineage (6800 blocks, then 9584 of zeroes) over diag`, `RESULT mode=lineage ok slot=lineage
        sha256=4f2bbc72... written and read back (was diag, tries 1)`, 3.5 s, no denial. `check` afterwards:
        `partition holds lineage`. Disk counters: 262144 sectors written since boot (two full slots).
        Phone not restarted (Enforcing, 100 %). **From here the kit tool's transport is not in the slot**;
        `recsw.sh diag` puts it back while Android runs.
      - The Lineage recovery image, looked at off the phone (`lineage-recovery-look*.sh`): same kernel as
        `boot.img` (`7dbeed3a`), same command line; ramdisk loads `a6l_simplefb`, `edt-ft5x06` (touch) and
        `sdhci-msm` (the same file as in the boot ramdisk); USB and keys are built in. No panel/DRM driver:
        the screen depends on the bootloader's framebuffer (unproven until the first start). User build:
        `ro.adb.secure=1`, `ro.debuggable=0`, so adb is off until "Advanced > Enable ADB" on the phone
        (`recovery.cpp:651` sets `ro.adb.secure.recovery=0`). `otacerts.zip` holds the release certificate,
        the same one the rel3 package carries. fstab: system/vendor erofs, cache/data/metadata ext4.
      - **First start of the Lineage recovery, t111, 10 Dec 21:21-21:33** (owner's yes for the restart;
        `lineage-recovery-start.sh`: slot checked = lineage, Android's log saved, `adb reboot recovery`
        at 21:21:24). Result, from the owner at the phone:
          - It starts: the "Lineage Recovery" menu is drawn on the LCD and takes input (so
            `a6l_simplefb` on the bootloader's framebuffer and the touch/key input work there).
          - **/cache does not mount**: four lines "Failed to mount /cache: Permission denied" at the
            bottom of the screen. The recovery ramdisk has **no `/cache` directory**
            (`lineage-recovery-cache-dir.sh`: missing from the image and from `out-user/recovery/root`;
            the system root has one). The board config sets `BOARD_CACHEIMAGE_PARTITION_SIZE` but no
            `BOARD_CACHEIMAGE_FILE_SYSTEM_TYPE`. Most probable cause, not confirmed from the recovery's
            own log (not readable, below). The partition itself is fine: Android mounts it
            (`mmcblk1p45 on /cache type ext4 (rw,...)`, 1 % used). **Blocks the update from Settings**
            (uncrypt's block map and the recovery's command and logs live on /cache).
          - **No "Enable ADB"** under Advanced (entries: Enter fastboot, Reboot to bootloader, Reboot to
            recovery, View recovery logs, Power off). By design: `recovery_main.cpp:500` removes it
            unless the build type is userdebug. My earlier note that it would be there was wrong.
          - **No USB in "Apply update > Apply from ADB"**: 25 s watched, nothing on the laptop's bus, no
            line in the laptop's kernel log after the disconnect at 21:21:25. Cause open. Suspects:
            the ramdisk carries 3 modules (`a6l_simplefb`, `edt-ft5x06`, `sdhci-msm`) against the 135
            Android loads from vendor, `qcom_smbx` (charger, cable detection) among them; or the
            `soft_connect` gate in `init.recovery.qcom.rc` (kernel `a6l_manual_usb=1`) not firing or
            denied. The battery went 100 -> 97 % in the 12 min there on the laptop port (no charging,
            which fits a missing charger driver).
          - Exit by "Reboot system now": Android back at 21:33, rel3, Enforcing, boot reason
            `recovery`, adb fine, 46 denials (as before), no fatal exception. Slot still = lineage.
      - Consequence: the rel3 Lineage recovery can neither take an update from Settings nor receive one
        from a laptop. For rel4: a `/cache` mount point in the recovery ramdisk; USB in the recovery
        (modules and/or gate); and a way to see the recovery's logs from Android afterwards (with
        /cache mounted the recovery writes `/cache/recovery/last_log` and `last_kmsg`; reading them
        needs a domain that may, the shell cannot list /cache).
      - **Diagnostic recovery back in the slot, 10 Dec 21:38** (owner's yes for this write): `recsw.sh diag`:
        `writing diag ... over lineage`, `RESULT mode=diag ok slot=diag sha256=8ecb8e9e... (was lineage,
        tries 1)`; `check` = diag; 131072 sectors written since this boot; no denial; phone not restarted.
        The switch has now done the full round trip diag -> lineage -> diag from Android.
      - To handle at the next kit flash: the Lineage recovery ran once and left by "Reboot system now",
        so it has most probably cleared the bootloader message. `adb reboot recovery` will then make init
        write `boot-recovery`, which the diagnostic recovery does not clear and the kit tool's check
        refuses (it wants empty or `bootonce-bootloader`); misc's 1 MiB hash will also differ from
        `ade06376`. The flash script must read misc first and put the message right from the diagnostic
        recovery's root shell before the tool runs and before the restart.
      - **Causes of the two recovery defects, from the recovery's compiled policy** (10 Dec 22:00;
        `rel4-recovery-policy2.sh` / `-policy3.sh` decompile the ramdisk's `sepolicy` with the tree's
        `checkpolicy -b -C`). Both are denials; the denial lines themselves were not seen (no log).
          - /cache: the recovery domain may `mounton` `rootfs`, `tmpfs` and `metadata_file` directories,
            not `cache_file`. The build leaves `/cache` out of the recovery ramdisk when no cache image
            type is set (`IGNORE_CACHE_LINK` in `core/Makefile`), so the recovery's `init.rc` creates it
            (`mkdir /cache`) and init labels it `cache_file` from file_contexts. (My first wording, "no
            folder to mount onto", was half right: the folder exists at run time, with the wrong label.)
          - USB: with `a6l_manual_usb=1` the pull-up needs a write to the UDC's `soft_connect`. In
            Android it is written from `/vendor/etc/init` (domain `vendor_init`, which has
            `sysfs_udc:file` write); in the recovery `/init.recovery.qcom.rc` runs as `init`, which has
            only directory rules on `sysfs_udc`. The charger-driver suspicion is dropped: the DTS has
            `dr_mode = "peripheral"`, dwc3 and the gadget are built in.
          - Logs: no change needed. With /cache mounted, `copy_logs` writes `/cache/recovery/log`,
            `last_log` and `last_kmsg` (the recovery has `kernel:system syslog_read`) whenever an install,
            sideload or wipe was started, and Android's `BootReceiver` puts `log` and `last_kmsg` into
            dropbox (`SYSTEM_RECOVERY_LOG`, `SYSTEM_RECOVERY_KMSG`), which the shell reads with
            `dumpsys dropbox --print`. There is no pstore on this kernel (no `SYSTEM_LAST_KMSG`).
      - **Fix for rel4** (b390410): `rom/release/recovery/sepolicy/vendor/a6l_recovery.te`, two rules
        inside `recovery_only` (`allow recovery cache_file:dir { getattr mounton };` as the platform does
        for /metadata, and `allow init sysfs_udc:file w_file_perms;`), dir added in
        `BoardConfig-release.mk`. Android's own vendor policy does not change. Checked before the build
        (`rel4-recovery-policy-check.sh`): the last `recovery_sepolicy.conf` of out-user plus the two
        rules compiles with the platform's 1998 neverallow lines (exit 0), and the same check fails on a
        forbidden rule (`init cache_file:file execute`, domain.te:2052). `check-a6l-sepolicy.sh` does not
        cover these rules (it compiles with `target_recovery=false`). 4 new checks in
        `test-rom-static.sh`, all ok (the file's 14 older failures are unchanged).
      - **Bootloader message at the rel4 flash** (`mk-flash-rel4.sh <kit date>`, `sim-bcb-fix.sh` 9 checks):
        in the diagnostic recovery, before the kit tool, the script reads the first 4 KiB of misc; if they
        are exactly `boot-recovery` + zeroes (`8698abf4`) it writes back `bootonce-bootloader` + zeroes
        (`8ac9baa0`, the September-to-10-Dec state) and reads it back; any content other than empty,
        bootonce-bootloader or that block stops the script before the tool. One 4 KiB write to misc outside
        the kit tool: named in the question to the owner before the flash.
      - **rel4 builds, 10 Dec.** First build 21:50-21:59 (check, prep, build PASS; log
        `run-rel4-build-rules-dropped.out`): the built recovery policy had **neither rule**
        (`rel4-built-policy-look.sh` decompiles `out-user/.../recovery/root/sepolicy`). Cause: the rule
        block is one m4 quoted string and my comments inside it had apostrophes, which end the string;
        m4 dropped the rules, no error from m4 or the build (`recovery_sepolicy.conf` carried the file's
        marker and no rule). My pre-build check had taken the rules by grep, so it passed. Corrected
        (8b5947d): comments moved above the block, a static check (one apostrophe and one backtick in the
        file, four lines from `recovery_only(` on), and `rel4-recovery-policy-check.sh` now expands the
        file with the tree's m4: two rules with `target_recovery=true`, none with `false`, compile with the
        neverallows exit 0, both rules found in the compiled result; the first version of the file fails
        it. Second build 22:01-22:07 PASS: the built recovery policy has
        `(allow init sysfs_udc (file (write lock append map open)))` and `mounton` in
        `(allow recovery cache_file (dir ...))`. `vendor_sepolicy.cil` is `0c4297a5` in both builds, with
        and without the rules: Android's own vendor policy is not affected.
      - Not signed yet: C: has 45.0 GiB free and the sign phase's disk check wants 48 (vhdx still 890.3 GiB,
        unchanged through every release build). Overriding is the owner's call for each run.
      - Next: sign, ota, images; independent look at the signed image; kits `rel4` + `rel4-revert`; flash by
        kit with the owner's yes; then `lineage`, restart into the recovery, "Apply from ADB" (USB and saved
        logs), local update.
      - **rel4 signed and staged, 11 Dec 11:53-12:04.** The owner cleared their Downloads folder (C: 179.5
        GiB free), so sign, ota and images ran under the normal disk check (`run-rel4-sign.out`, all PASS;
        no override). Images: system `fe62ccf2`, vendor `508aac62`, boot `903db5a0` and dtbo `69251122`
        unchanged, recovery.img `23b2607a`; slot content the switch must report for the rel4 Lineage
        recovery = `6f2a7192f357cb05ca559df85b3acd75efe2731efcd5b0e4eda15fbc55bb1e1b` (diag stays
        `8ecb8e9e`). Update package `lineage-24.0-20261210-UNOFFICIAL-gsi_a6l-signed.zip`, 1,735,931,386
        bytes (same build date as rel3: the tree's date stamp did not move; post-timestamp 1796936555).
      - Independent look at the signed images (`rel4-image-look.sh`, PASS): the recovery inside the vendor
        image is the release's; unpacked, its compiled policy holds both rules (mount on `cache_file`,
        init write on `sysfs_udc`); same kernel as the rel3 recovery, same three modules, rc as in the
        repository, user/release-keys, update certificate = the package's. Switch simulation on the
        image's own files: 26 checks pass. Against the rel3 vendor image: no file added or removed;
        Android's vendor policy and file contexts identical; 22 files differ = 17 kernel modules (build
        id), `etc/recovery.img`, `bin/install-recovery.sh`, three build.prop. (One check line of mine was
        wrong on its first run: the recovery's prop file lists build type and tags twice.)
      - Kits `kit-r7c-rel4-20261211` and `kit-r7c-rel4-revert-20261211` (back to rel3: system `984c910d`,
        vendor `95305c25`) staged in WSL (`stage-kits-rel4.py`, stage PASS both ways, keep-data, system and
        vendor only) and copied to the laptop and verified there (`transfer-kits-rel4.py`, 14 MB sent, the
        rest hard-linked). Laptop: `flash-rel4.sh` / `flash-rel4-revert.sh` written by
        `mk-flash-rel4.sh 20261211` (syntax ok; one write outside the kit tool = the 4 KiB bootloader
        message repair). **Not flashed.**
      - C: space, measured 11 Dec at the owner's request (before the Downloads clean-up: 1862 GiB, 48
        free): `ext4.vhdx` 890.3 GiB but 676 GiB used inside, so about 214 GiB of the file is slack that
        only a compaction returns (owner's decision; not done). Inside WSL: `out` 132G (8 Oct debug output,
        owner keeps), `out-user` 133G, prebuilts 61G, .repo 32G, kernel 27G, release-build 16G. A6L on C:
        outside WSL: 39.8 GiB. The sign phase's 40 GiB "possible growth" has measured zero in six runs;
        the check could subtract the slack the file already holds (not changed: owner's yes needed).
      - **rel4 FLASHED on the spare, 11 Dec 12:09-12:24 (t112), boots.** Owner's yes "Yes, flash rel4" (kit +
        the 4 KiB bootloader-message repair). The flash script stopped three times at the repair step, each
        time before any write, and was corrected and resumed from the diagnostic recovery:
        1. the diagnostic recovery has no eMMC until `sdhci-msm.ko` is loaded (the kit tool loads it itself,
           later): the step now loads it first, wants exactly one partition named misc at the layout's start
           and size (17104896, 2048 sectors), and keeps its stderr (`sim-bcb-find.sh`, 5 checks, bash + dash).
           This is also why the read at the rel3 flash printed nothing;
        2. `/tmp` is mounted `nodev` there: a block node made in `/tmp` cannot be opened (read returned
           nothing, `e3b0c442`); the node is now made in `/dev` (`t112-recovery-node-look.sh`);
        3. no `/dev/zero` there: the block came out 19 bytes long and the script's size and hash check
           refused it; it is now padded with `truncate` (`t112-recovery-zero-look.sh`: 4096 bytes, `8ac9baa0`).
        Fourth run: misc held exactly `boot-recovery` alone (`8698abf4`, as predicted on 10 Dec), rewritten to
        `bootonce-bootloader`, read back `8ac9baa0`; kit tool: predecessor verified, boot and dtbo skipped,
        vendor `508aac62` and system written and read back, invariant regions unchanged, worker exit 0.
        Restart 12:23:53, adb on USB 12:24:08 (15 s), boot complete after 74 s. rel4 (`ro.build.date.utc`
        1796936555), user/release-keys, Enforcing, 52 denials at boot (same sources as rel3), 0 fatal, battery
        98 %. Switch `check` on rel4: slot = diag `8ecb8e9e`, Lineage image would give `6f2a7192` = the
        release's record. Laptop capture loop running. Stay-awake still 15 (owner's call).
        Lesson for scripts that run in the diagnostic recovery: no eMMC before the module, no `/dev/zero`,
        no device nodes in `/tmp`; never hide stderr there.
      - **Reviews started 11 Dec 12:10 at the owner's request** (four read-only agents; reports to
        `docs/review-20261211/`: `sleep-drain.md`, `camera-isp.md` (picture quality against stock first),
        `eink.md` (speed and clarity), `general.md`).
      - C: during these builds: Windows' page file grew from 3.9 to 24.1 GiB while soong regenerated
        (C: free 54 -> 31 GiB at 09:54) and was back at 8.2 GiB by 10:13 (C: 47.4) without a restart.
        `ext4.vhdx` stayed at 890.3 GiB through rel1, rel2 and all three runs today. Other sessions on
        this PC also write to C: (their scratch builds, about 1.7 GiB).
      - Laptop: `flash-rel3.sh` / `flash-rel3-revert.sh` written (not run). They send the spare into the
        diagnostic recovery over adb and read the first 4 KiB of misc there, read-only, before the kit
        tool runs.
    - `test-selinux-prep.sh` on 8 Dec: U1/U2 pass; T6 (two checks: `rc-enforcing.patch` is the 8 Oct
      reference, the rc files changed on 4-5 Dec) and W4 (looks for a pipeline line that no longer exists)
      fail, and failed before today's edits. Not fixed. `check-android-overlays.sh`: 47 pass, 0 fail.
    - OTA is unchanged since 4 Dec: scripts written, `check` passed, nothing after it run, nothing verified on
      a phone. An OTA-capable system must be built with `A6L_RELEASE=1` (Updater address, gatekeeper, Lineage
      recovery, `/cache`); the 13 Oct system can never see a feed.
  - Open from this night: the lock screen before the first unlock redraws at 58-60 frames per second for as
    long as it is shown (to find and fix: about 1 W); stay-awake hides nothing here but must go off when the
    sessions end.
- **Audit, 4 Dec: what a full ROM build would contain.** Every source change is committed on `review-20261120`
  (nothing pushed). The kernel modules, the dual-screen daemon and the e-ink clock come from the repository in
  a full build (`rom-v2-pipeline.sh` syncs them, `build-rom-runtime-modules.sh installed` builds the modules).
  **Not wired into the tracked build, only in the working folder's `build-v19.sh` and later scripts:** the new
  kernel Image `662f91f1` (MPM built in, RPM patches) and boot `903db5a0` (`tools/release/build-release.sh`
  still pins the October boot `ed338859` / Image `884deae2` and has never been run); the three sleep overlays
  (`a6l-psci-osi-domains`, `a6l-mpm-system-sleep`, `a6l-sleep-xo-consumers`), absent from
  `tools/build-rom-v2-dt.sh`; the meter's parameters `klog=1 ab_always=74,56,42` (about 3.5 mA), only in the
  test images' `misc.txt`. The repository's e-ink clock (24 h rule) is newer than the one on the spare and
  untested there. So a release built today would sleep at about 100 mA, not 14: to wire in before any release.
- **Wired, 4 Dec: a full build is now the build that sleeps.** What was only in the working folder is in the
  tracked tools:
  - Device tree: `tools/build-rom-v2-dt.sh` merges `a6l-psci-osi-domains`, `a6l-mpm-system-sleep` and
    `a6l-sleep-xo-consumers`, in that order, when `A6L_INSTALLED_KERNEL_VARIANT=mpm`, and pins the result to the
    DTB of boot `903db5a0` (`87a7ef9a`); without the variable it still gives `db567625`.
  - Kernel: `tools/rom-v2-pipeline.sh` sets that variable to `mpm` for `A6L_KERNEL=installed` (empty = the old
    kernel and DTB) and keeps it in the prep record; it selects Image `662f91f1` in `tools/Prepare-RomV2Boot.py`
    and in `tools/release/stage-release-prebuilts.sh` (recovery kernel). Both refuse a sleep DTB with another
    kernel, and the mpm kernel with a DTB without the overlays.
  - Release: `tools/release/build-release.sh` asks for the variant, checks that Image `662f91f1` is there, ships
    boot `903db5a0` in the OTA and the images (before: `ed338859`) and pins the recovery's kernel blob to
    `7dbeed3a` (the kernel blob of `903db5a0`; before `acc24a2e`).
  - Module list: tracked `rom/modules/misc.txt` now has `a6l_sleepmeter.ko klog=1 ab_always=74,56,42`.
    `stall_test=1` stays in test images only. `klog=1` publishes the kernel log's tail to adb shell without
    root: wanted while the sleep faults are open, to drop afterwards.
  - **A fault found on the way:** the pipeline's check at the end of a build compared the built modules with
    the installed set except a list of 8 deliberate rebuilds written in the script; the module build rebuilds 17
    since November (qrtr, the two codec modules, the sound card, the fuel gauge, gt9769, the three venus
    modules, the meter). A full build would have been refused there, after hours of compiling. The list is now
    read from the stage's own `INSTALLED-SET PASS` record.
  - Checked without a full build (`verify-wire-full-build.sh`, `verify-wire-entry.sh`, scratch directory only):
    the tracked DT build gives `87a7ef9a` byte for byte; the boot tool on it gives boot `903db5a0` byte for byte
    (the image on the spare); without the variable the old boot `ed338859` is still reproduced; the four
    mismatched pairs are refused; module staging as a dry run passes (135 modules, 17 rebuilt) and the pipeline's
    module check passes with the stage's list and fails with the old one; the release prebuilts give
    `7dbeed3a`; the SELinux prep handles the new charger service like the others (same text as in the v28
    image); `build-release.sh check` passes. Static test: 11 new checks pass, the same 14 bootlog failures as
    before. Vendor v28 against the repository (`audit-v28-vs-repo.py`): the only thing in the image that a full
    build would not put there is `stall_test=1`; all 17 modules that differ from the installed set are rebuilt
    from tracked sources.
  - Not covered by this: no full build has run (several hours; `build-release.sh` has still never run past
    `check`), and the Image `662f91f1` is an input pinned by hash, not rebuilt (its link is not byte-
    reproducible; it lives in WSL under `/home/a6l/sleep-wake-20261124/kernel-mpm/result` and inside boot
    `903db5a0`). A full build also brings what the repository has and the spare does not run yet: the newer
    `init.qcom.rc` and `a6l-modules.sh`, the `/cache` mount for OTA, camera autofocus feature, the e-ink
    clock's 24 h rule.
- **OPEN.** (00) `v25-combined` is on the spare (2 Dec 19:06) and judged (t78-t81): status right, touch right,
  21.3 h without restart, 14.7 mA average. `v26-combined` is on the spare since 3 Dec 21:51 (t82-t84): no
  suspend entered with the backlight on in 10.7 h, 13.4 mA average. **First: the 20 s stalls entering suspend
  that restart the dual-screen daemon (new with v26), and the battery SoC going down while charging (4 Dec).**
  For the stalls: `v27-combined` is on the spare since 4 Dec 09:42 (the meter keeps the kernel's list of tasks
  that refuse to freeze, the daemon's watchdog no longer kills it after a failed freeze): after the next night,
  read `summary` and `stalls`, and the daemon's `main loop away` lines. `v28-combined` (the charger fix
  for a boot with the cable in) is on the spare since 4 Dec 11:20 (t88: the detection before USB data works
  and says SDP; the laptop's port is a standard port, the CDP readings after a plug-in were the artefact).
  Owed on v28: the hand tests (both touchscreens, the 2 Dec sequence) and a night unplugged for the stalls.
  `v29-combined` (clean port detection at every plug-in, in the guard) is on the spare since 4 Dec 13:29
  (t89: boots as v28, the guard's lines are in the kernel log). The replug by hand (16:28) showed that the
  guard's pull-up write is refused (file mode, guard not in group system; so on every build since v24), that
  a phone asleep at the plug-in stays off adb (known "USB while asleep"; the spare is in that state, the
  power button wakes it), and that the charger driver can end at the 2 A wall-charger limit on a result
  that says standard port. `v30-combined` (guard in group system, refused writes logged) is on the spare
  since 4 Dec 17:05 (t90: boots as v29, the guard has group system; replug at 17:26: the write works, but
  adbd and the gadget service put USB data back up 175 ms later). `v31-combined` (second disconnect after
  that rebind) is on the spare since 4 Dec 21:36 (t91: boots as v30; replug after 17 min unplugged: USB data
  stayed off, the plug-in was detected with data off, SDP 500 mA, adb back; a Quick Charge 3 charger at
  22:00: detected with data off, 9 V, 2 A limit, but at 100 % so no real charging current seen, and Android
  labels it "USB"). Owed: a charge from well under 100 % on a wall charger, the charger type shown to
  Android (AC on a wall charger, the real voltage), a plain 5 V wall charger without Quick Charge,
  the driver correction for the 2 A case, then the same hand tests and night. `v32-combined` (on the spare since
  5 Dec 08:31; no charge after a boot with the cable in until the cable is pulled, a fresh plug-in charges) carries the corrections for the 2 A case, the charger type, the false 100 % of the t93 night
  and its 20 s stall (`khugepaged`); all four are to be seen on the phone. The new
  kernel, the sleep overlays and the meter's parameters are wired into the tracked build (4 Dec, above); the
  first full build is still to run. To look at:
  `sync_filesystems` (113 ms per suspend), the DCP reading on the laptop port, the e-ink supplies on only while
  the e-ink is used. To decide with the owner: a faster e-ink refresh mode for the minute updates.
  (0) `v23-combined` is on the spare and sleeps without restarting, plugged and unplugged (30 Nov,
  about 20 mA asleep with the e-ink clock paused). Still to judge: the current with the e-ink clock live (to tell
  the pins from the pause); the 660 s wake-up. Keeping memory across a crash does not work (warm reset on one or
  both PMICs ends in a PM660 fault and a power cycle): another way to get a crash log is needed. The freeze
  at boot of 29 Nov 10:28 was seen once: watch for it, and for the LCD touch failing its first probe (30 Nov,
  recovered by itself).
  (1) The 20 mA that neither the pins nor the radios explain: PM660L L6 cannot be switched off (v22); what it
  feeds is unknown. The other rails left on from boot (PM660 L14, the BOB) must not be switched blind in the same
  way: find their loads first (stock sources, board), and only test attended, one at a time. (2) If vlow/vmin stay 0 with the ADSP asleep: start the CDSP so
  it can report its own shutdown, or find what else the RPM waits for. (3) Wake by hall sensor, e-ink key and
  volume-up with the processor shut down: still to try by hand. (4) Regulator sleep-set votes (`qcom_smd-regulator`
  sends the active set only). (5) The e-ink clock wakes the phone every minute and powers the panel each time;
  the 2 s suspend loop while plugged with the screen off. Sleep current of the v15 state was never measured.

## Sleep-current hunt on the spare — 26 Nov 2026

State of the spare: **boot `0bd33e3c`**, **vendor `a5dbc5e9`** (v9: the meter with the restart recorder and the
kernel-log file, loaded with `klog=1`, and the sound-clock fix), system and DTBO unchanged, data kept, no SIM,
stay-awake 15 set by the owner for the session (to turn off at the end). Captures `t16` to `t32` on the laptop.

- **The ADSP sleeps now, and the sleep current is unchanged.** The internal codec master clock
  (`msm8916-wcd-digital`, enabled at probe forever) and the MI2S bit clocks (`sm8250.c`, set at stream start and
  never cleared) kept the ADSP awake; both are now released when no sound is in use (`kernel/audfix/`, commit
  `f2f7cc9`). Over a 2 h 43 unplugged run the RPM counts 6,871 ADSP shutdowns with its XO vote off 95 % of the
  time (before: 11 shutdowns, awake ever since the first minute). The meter still reads **98.5 mA** average (173
  suspends, 96 % of the run suspended) and the battery went 84 % to 73 %. A night at 1.6 %/h between the two was
  the gauge near full (100 % to 84 %), not a gain.
- **What is left is the application processor:** APSS 0 shutdowns, system `vmin` 0, `vlow` 0 after 10,360 s.
- **This TZ runs PSCI in OS-initiated mode** ("OSI mode supported", platform-coordinated refused with -3), which is
  why the composite ID asked by every CPU was rejected on the 25th. Overlay
  `kernel/a6l-psci-osi-domains.dtso` (commit `95b4629`) describes the hierarchical topology (one PSCI domain per
  CPU under one per cluster, cluster state `0x41000043`). Built into boot `6b1e6a71`. **Not flashed yet.** System
  sleep (`0x42000343`) will also need the MPM wake-up controller (`CONFIG_QCOM_MPM` is not set) and the RPM sleep
  votes.
- **No sound on the boot without `pd_ignore_unused`** (speaker, since 24 Nov 18:37; found on the 26th): the LPI
  pads gpio4-7 no longer hold what the pin controller programmed while the ADSP is down, so the amplifier starts
  without its I2S clock. Fix: the sound card re-asserts the LPI pads at every DSP back-end start (commit
  `2558d4b`), in vendor `5eb5b895`. **Not flashed yet.**
- One kit carries both: **`v12-combined`** (boot `6b1e6a71` + vendor `5eb5b895`), with its revert; verified on the
  laptop, `flash-v12.sh` ready.
- **Spontaneous restart, 26 Nov 08:31** (idle in the Play Store, about 1 s after the laptop's Wi-Fi came back):
  abrupt, no log, cause unknown. The meter now records what it can (commit `2cd505b`): PM660 / PM660L power-on
  and power-off reason registers at boot, a marker in reserved memory, the ramoops records, the kernel log.
  **A crash log still does not survive:** a warm reset set on the PM660 alone ends in a PMIC fault sequence
  (GP_FAULT0 / FAULT_N) and a power cycle. Both PMICs must be configured as downstream does.
- Camera: failed on one boot ("CameraCaptureSession configuration timed out"), worked after the next restart.
  Unexplained.
- Seen in the kernel log of the run, not yet acted on: `mdss_ahb_clk status stuck at 'on'` at most suspends (known
  since October); `dwc3-qcom-legacy: HS-PHY not in L2` at every suspend with the cable out, and the qusb2 PHY's
  runtime usage count grows by one per suspend (never runtime-suspended); the e-ink clock wakes the phone every
  minute for about 2 s.
- **26 Nov afternoon: `v12-combined` flashed, two failures and one hang.** State of the spare: boot `6b1e6a71`,
  vendor `5eb5b895`.
  - No cpufreq on that boot: the overlay put the PSCI domain first in each CPU's `power-domains`, and
    `a6l_cpufreq_osm` reads entry 0 to wait for the CPR driver. Fixed in the overlay (`469a82a`, "perf" first).
  - The LPI pad re-assert does not bring the sound back: 21 pads are rewritten at the back-end start and the
    amplifier still starts without its I2S clock. The cause on boots without the `*_ignore_unused` arguments is not
    the pads alone; nothing in the DT holds the LPI rails or a clock for the LPI pin controller.
  - The phone hung about 7 min after boot (black screen, SoC still powered, no log) until the owner forced a
    restart. Cause unknown; it ran 10 min without hanging after that restart. A loop on the laptop now keeps a
    copy of the kernel log every 3 s.
  - Staged, not flashed: `v14-combined`, boot `cb7ccda2` = the installed command line again (the three
    arguments gained nothing on the sleep current and cost the sound) + the corrected overlay; vendor unchanged.
  - `v14-combined` flashed 13:37 (state of the spare: boot `cb7ccda2`, vendor `5eb5b895`): cpufreq works on both
    clusters with the OSI topology. Logical CPU numbering, for the record: cpu0 = `cpu@0` (boot CPU, pwr
    cluster), cpu1-4 = `cpu@100-103` (perf), cpu5-7 = `cpu@1-3`; policies are `policy0` and `policy1`.
  - **The sound is still dead with the three arguments back, so they were not the cause.** What fits: the
    sound-clock fix of the 25th (`f2f7cc9`). Before it the codec held the ADSP MCLK from probe, so the ADSP and
    the LPI pin block were up when the amplifier probed and afterwards; now the ADSP sleeps and the LPI block
    reads its reset values and does not keep writes. Staged to test it, not flashed: `v15-combined`, vendor
    `7492b603` = the same modules loaded with `a6l_mclk_always_on=1` and `a6l_bclk_release=0`.
- **26 Nov evening: first sleep current on `v14-combined`.** Unplugged 2 h 37 min, screen off: 178 suspends,
  92.5 % of the time suspended, **78.6 mA average while suspended** (98.5 mA on the previous image), about 89 mA
  over the whole run; the gauge lost 6–7 %. The cluster power-down is the likely source of the 20 mA (one run
  each; it cannot be read from adb). No hang in 4 h 38. RPM still shows APSS shutdowns 0 and system vmin/vlow 0.
  Seen in passing: the ADSP entered sleep 2.76 million times on this boot (6,871 on the previous run),
  unexplained; the shallow CPU idle state (`cpu-sleep-*-0`) is rejected every time on every CPU.
- **`v15-combined` flashed 18:34** (state of the spare: boot `cb7ccda2`, vendor `7492b603`). The amplifier has
  its I2S clock again (`A6L_TFA_OK (playing)`, LPI pads `0d0` at probe), so the sound-clock fix of the 25th
  (`f2f7cc9`) was what killed the sound. The ADSP stays awake again. The owner confirmed that the sound works.
  `rom/modules/audio.txt` now carries the two parameters (`14462a9`), so a built ROM behaves like this image.
- **System sleep, first step prepared (not flashed): `v16-combined`**, boot `15185e1f` + vendor `d5922d55`
  (`ec93b93`). The 7.2 tree already has the MPM driver (`irq-qcom-mpm`, not enabled in the installed kernel) and
  the SDM660 MPM pin map. The image adds the driver as a vendor module (first module loaded), the `qcom,mpm` node
  with the stock values, the PMIC bus interrupt through MPM pin 87, and a system power domain above the two
  clusters with the stock state `0x42000343`, used by system suspend only. Limits: GPIO wake-up sources (hall
  sensor, e-ink key, volume-up) need the driver built into the kernel; modem/Wi-Fi wake untested; the ADSP is
  awake again and may keep the RPM from vmin. Sleep current on `v15-combined` not measured.
- **Done 27 Nov:** `v16-combined` was flashed and boot-looped; see the 27 Nov section above.
  Then: MPM built into the kernel + TLMM `wakeup-parent`; RPM sleep votes; how to let the ADSP sleep without losing the LPI block; the USB 2 PHY count leak; the MDSS clock;
  crash-log survival; what the camera failure was; the cause of the one hang on `v12-combined`.

## Sleep-current hunt on the spare — 25 Nov 2026

State of the spare: **boot `0bd33e3c`** (the installed boot without `clk_ignore_unused`, `pd_ignore_unused` and
`regulator_ignore_unused`), **vendor `64770965`** (test image + gt9769 suspend fix + the meter with the RPM sleep
statistics, A/B test off), system and DTBO unchanged, data kept, stay-awake off, no SIM (the owner keeps it in the
main phone between tests). Log, scripts and receipts: local
`firmware/extracted/sleep-wake-20261124/README.md`; captures on the laptop in
`~/A6L-usb-20260915/sleep-wake-session-20261124/` (`t4` to `t15`).

The sleep current is still **about 100 mA** and every change tried so far leaves it there:

| Change | Sleep current (meter) |
|---|---|
| Baseline, 24 Nov | about 100 mA |
| Airplane mode / Wi-Fi + Bluetooth off / e-ink clock off | 93 to 96 mA |
| Boot without `pd_ignore_unused` (2 h 30, 174 suspends) | 98.4 mA |
| + gt9769 focus actuator powered down in suspend (9.4 h, 604 suspends) | 97.8 mA |
| + boot without `clk_ignore_unused` and `regulator_ignore_unused` | about 100 mA |
| e-ink supplies gpio42 + gpio56 low in suspend (meter A/B test) | 2 to 5 mA less |
| front touch reset gpio66 / rear touch reset gpio65 low in suspend | no change |
| TPS65185 WAKEUP gpio80 + VIN gpio2 + camera 2.8 V gpio51 low in suspend | no change |
| LCD supply enable gpio74 low in suspend | about 4 mA less |

- The phone boots and works without the three `*_ignore_unused` arguments (screen, touch, Wi-Fi, charging, cpufreq
  checked; camera, audio, e-ink and calls not yet re-tested on that boot).
- The rails the meter lists with `enables=0` are `qcom_spmi` read-backs of the PMIC hardware state, not rails held
  by Linux; the list is identical with and without `regulator_ignore_unused` (46 of 67 enabled).
- With the screen off but the system awake the battery current does not go below about 105 mA either, so the floor is
  already there before suspend.
- **L2 power collapse through the DT does not work.** A boot whose CPU power-collapse idle state uses PSCI
  `0x41000043` (the stock composite ID, asked by every CPU) is rejected by the TZ on all eight CPUs (usage 0,
  290k-830k rejections 100 s after boot), which leaves WFI only. Reverted. Together with the October result for the
  mainline IDs this means the firmware takes a cluster state only from the last CPU of the cluster: it needs
  last-CPU (OS-initiated style) entry in the kernel, not a DT change.
- **The SoC never reaches a system low-power state, and the RPM says why** (meter file `a6l_sleep/rpm`, 30 min after
  boot of which 25 min suspended, `t15-meter.txt`): system `vmin` count 0 and `vlow` count 0; master **APSS 0
  shutdowns** (this kernel never tells the RPM it is down: no cluster / system sleep entry); master **ADSP 11
  shutdowns, the last one 65 s after RPM start, awake ever since**; MPSS 1,726 shutdowns and asleep 89 % of the
  time (the modem is fine); CDSP 0 (not started by the port); TZ 0. Two blockers: APSS and ADSP.
- The LCD bias (PM660L LAB/IBB) is already off in suspend (enable bit clear, status off); of the LCD supplies only
  gpio74 (stock `qcom,platform-lcd-vdd-en1`, absent from the port's DT) stays on.
- The meter's A/B test (`ab_sets`, one pin group driven low per suspend in rotation with plain suspends) is how the
  four GPIO rows above were measured. It is off unless the module is loaded with `ab_sets`.
- This recovery has no `reboot`/`poweroff`; after a kit the phone is restarted with sync + `echo b >
  /proc/sysrq-trigger` over adb.
- The owner reports that this spare arrived with water in the top of the box (earpiece dead since) and does not
  remember abnormal standby drain on stock. A hardware leak is not excluded.
- **OPEN.** What keeps the ADSP awake after the first minute (audio clock votes, sensors, fastrpc; this kernel has no
  smp2p `sleepstate` driver, which stock uses to tell the ADSP that the AP sleeps). APSS shutdown: last-CPU cluster
  entry and system-level sleep with the RPM handshake. Small fixes found on the way: gpio74 and the e-ink supplies
  off with their panels (about 4 mA and 2 to 5 mA).

## Sleep/wake test session on the spare — 24 Nov 2026, evening

State of the spare after the session: **boot `c5141074`** (the installed boot without `pd_ignore_unused`), **vendor
`788e4ea1`** (test image), system and DTBO unchanged, data kept, stay-awake off. Session log and kits:
local `firmware/extracted/sleep-wake-20261124/README.md`; captures on the laptop in
`~/A6L-usb-20260915/sleep-wake-session-20261124/`.

- **Calls and SMS wake the phone: verified.** With `qrtr.ko` patched, three SMS and a call each ended a real suspend
  at a time off the minute boundary and reached Android about 1 s later (meter history matched against the radio log).
- **cpufreq OSM module with the review changes: boots and scales** (minimum 633.6 / 1113.6 MHz, maximum unchanged).
  No soak test yet.
- **Sleep current measured with `a6l_sleepmeter`: about 100 mA**, and it does not come from the radios or the e-ink
  clock: airplane mode about 93 mA, Wi-Fi and Bluetooth off about 96 mA, e-ink clock off about 95 mA.
- The meter's report at suspend entry lists as active or pinned on: ipa, gpu + iommu, dwc3 + qusb2 phy, sdhci, an
  i2c bus, and the gt9769 focus actuator (held open by the camera service; fixed in source, `60af695`).
- The boot image without `pd_ignore_unused` boots normally. **Its sleep current has not been measured yet.**
- Vendor v2 (`7564d0c2` = test image + gt9769 fix) is staged and verified on the laptop for either boot image; not
  flashed.
- Seen in passing: after a SIM is inserted the Dialer visual-voicemail job holds a partial wakelock for minutes.

## Sleep measurements on the spare — 24 Nov 2026

Read from the spare (user build of 13 Oct, boot `ed338859`, vendor `4ddfbd57`) over adb; capture in
`captures/battery-20261124/` (local only). Nothing was flashed.

- **Sleep drain: about 134 mA average.** 99 % to 15 % in 23 h 46 min on battery (4.40 V to 3.56 V, about 3.5 %/h),
  with the system suspended 94 % of that time (batterystats uptime 1 h 20 min, screen on under 6 min). The 12 Oct
  measurement was 349 mA before the cpuidle fix, whose prediction was 30-55 mA. The CPUs do enter CPU power collapse
  in s2idle (cpuidle counters), so the remainder is hardware left powered; not yet attributed. Candidates:
  `clk_ignore_unused pd_ignore_unused regulator_ignore_unused` on the kernel command line, the GPU runtime-PM hold,
  no cluster/L2 power collapse, no RPM-assisted system sleep. A user build has no root to read the rails. **OPEN.**
- **Calls and SMS do not wake the phone.** In the owner's test the SMS (and one call) reached Android within
  milliseconds of the next wakeup, so the indication was already queued; 276 of 336 wakeups after a quiet period fell
  on seconds 00-02 of a minute, the e-ink clock tick. An incoming call or SMS is therefore up to 60 s late, and not
  delivered at all while that tick is off. Fix in source: `kernel/qrtr/a6l-qrtr-wake-voice-sms.patch` (qrtr.ko ends
  the suspend for packets from the QMI WMS and Voice services only; the modem's network-state indications arrive
  several times a minute and must not wake it). Compiled against the installed kernel, 0 warnings, module ABI check
  passes for the whole installed set. **Not yet on the phone.**
- **Test image staged, not flashed** (local `firmware/extracted/sleep-wake-20261124/`, README there has the session
  steps). Selective rebuild of the installed vendor `4ddfbd57` -> `788e4ea1`: 1,516 files compared, only ten kernel
  modules, the new `a6l_sleepmeter.ko` and its line in `etc/a6l/modules/misc.txt` differ. It carries the QRTR wake
  fix, the meter (`/sys/class/power_supply/qcom-battery/a6l_sleep/{summary,history,report}`: battery current during
  each suspend, and the devices, regulators and wakeup sources seen when entering suspend) and the rebuilt charger,
  cpufreq OSM, IPA, MBHC, tmd3702, imx576, touch and stk3338 modules. Four keep-data kits (test, revert, and a boot
  image `c5141074` = the installed boot without `pd_ignore_unused`, with its revert) passed stage verification in WSL
  with the flashing tools of `main`. They still have to be copied to the laptop (it was off).
- The framework's `ALLOW_DATA` retry loop is live on this build (1413 requests in 5.5 min of radio log); fixed in
  source on 20 Nov (`ce156e5`).

## Source review and OTA preparation — 20 Nov 2026

**Nothing from this review has been built into an image or run on a phone. No release (OTA-capable) build exists.
Updates from Settings > System > Updates do not work yet.** The phones still run the 16 Oct state below (boot
`ed338859`, vendor `4ddfbd57`, system `4a2753bb`). Every change was checked with host tests or offline compiles only.

Commits on `review-20261120` (working-tree changes from 3 Nov were committed as found):
- `54b2235` tools: resumable keep-data updates, exact-stream hashing, pipeline stamps.
- `aebe96b`, `ce156e5` radio, GNSS, Wi-Fi, USB and sensor HAL fixes (radio power retry and resync, cell broadcast
  config, MT call setup, wakelock).
- `d9758e1` audio: MM1 route check across PCM open, call fallback output. `f2ae34a` camera provider request cleanup.
- `9ab8f4f`, `bfdb7cd` e-ink: lock-screen background sequencing and retry, rear touch forwarded only while the e-ink is
  the active face; Codec2 keeps parameter sets across flush; hwcomposer no stale brightness after an off request;
  camera 720x480 profile dropped, input-fence-only close on HAL failure.
- `1abdc4d` kernel: charger HVDCP supervision, touch charger mode, stk3338, USB connect.
- `1e6d685` ROM: USB adb **off by default on user builds** (the 13 Oct build has it on), module load order, codec
  header bound. `7cecd81` docs.
- `83711af` /cache mounted in the ROM fstab (required for any non-A/B OTA install), recovery fstab aligned, OTA
  packaging and publishing scripts, empty feed `updater/a6l.json`.
- `aa33512` kernel: PMIC JEITA soft-limit charge current 0.85 A in the cool/warm zones (holds while asleep), IPA
  skb leak and resume state, MBHC mic bias release, tmd3702 powered down across suspend, imx576 controls; installed
  module manifest `installed-modules-ed338859.sha256` and `A6L_KERNEL=installed` staging.

Release path (same branch):
- `A6L_KERNEL=installed` through `tools/rom-v2-pipeline.sh` and `tools/Prepare-RomV2Boot.py`. **Proof:** with the
  recorded inputs (installed Image `884deae2`, its sdhci-msm `f50042c3`, DTB `db567625` rebuilt by
  `build-rom-v2-dt.sh`, the ramdisk fstab of commit `744d0ce`, the userdebug first-stage init `0a2cd371`,
  `A6L_SELINUX=enforcing`) the script reproduces boot `ed33885970bafa81...` **byte for byte**, and the captured-ABL
  emulation passes on it. The only difference without the switch `A6L_REPRO_ED338859=1` is one character: the 14 Oct
  repack (`idn-syscall-trace-20261014/package-vma-images.py`) wrote the cpio size field of sdhci-msm.ko in lower-case
  hex (`000107e0`), where gen_init_cpio writes `000107E0`. The v67, r5 and r5p-fencefix boot images are unchanged
  (old and new script compared byte for byte). The pipeline's gen_init_cpio path (`out-a6l-android-init`) no longer
  exists; an identical binary from another kernel out/ is used. No QEMU module set exists for this kernel.
- `tools/check-module-abi.py`: vermagic + every import CRC + depends. All 135 installed modules pass against the
  installed kernel (8307 imports); the r5 sdhci-msm and the V67 a6l_simplefb are refused.
- `tools/release/stage-release-prebuilts.sh`: the recovery kernel and modules now come from one build (`A6L_KERNEL`);
  any module that fails the ABI check stops the stage. Before, the recovery used the V67 Image with an edt-ft5x06.ko
  from another kernel that would not have loaded.
- `tools/release/build-release.sh` (new) and fixes in `make-ota-from-signed.sh`: zip reads that failed under
  `pipefail`; the 64 MiB-padded boot image, which releasetools' size check (>= 99 % of the partition) would have
  refused; the LineageOS extra recovery key, which the recovery would have trusted besides the release key (now
  mapped to the release key at signing); checks for non-A/B, no dynamic partitions, otacerts = release certificate,
  and the vendor copy of the recovery.
- `.github/workflows/ci.yml`: self-contained host suites on push/PR. `power/test/sim-power.sh` was stale against the
  9 Oct guard changes Q8/Q9 (7b7ebf7, 10fac64); the test was fixed, the guard script is unchanged.

Release build status: `build-release.sh check` passes in WSL except the disk-image guard (C: 111 GiB free, ext4.vhdx
890/1024 GiB: a build could grow it by 134 GiB). Compact the vhdx or free C: first, or accept the risk explicitly.

**Attended tests still owed** (spare phone first; none done). 10 Dec: items 2, 4 and 6 no longer go through
fastboot; the recovery is written from Android by the recovery switch of `rel3` (see "Update from Settings: route,
and the recovery switch" above), and the first update is installed from a local file.
1. First release build: `build-release.sh all`, then the offline OTA checks it runs.
2. Back up the `recovery` partition from the diagnostic recovery, then fastboot-flash the Lineage recovery and boot
   it from the bootloader menu: screen, volume/power keys, touch, adb. This test leaves Android untouched.
3. Install the release images by fastboot (boot `ed338859`, dtbo, system, vendor, recovery) without wiping data. Then
   check boot, user/release-keys, Enforcing, USB debugging off by default, and `/cache` mounted.
4. Updater: it reads the empty feed without an error. Then publish a second build and install it from Settings: the
   download, uncrypt, the recovery install and the reboot. Afterwards check `/cache/recovery/last_log`.
5. Hardware behind today's fixes: charging in cool/warm conditions and asleep on the charger (current), QC/HVDCP,
   touch while charging, rear touch only on the e-ink face, e-ink lock background, headset detection and mic,
   proximity/light across suspend (tmd3702, stk3338), mobile data after suspend (IPA), camera, video playback after
   seeking, brightness off/on, calls (MT setup), cell broadcast, GNSS, USB connect and adb.
6. Restore the diagnostic recovery from the backup (fastboot), and run one keep-data update to show the old
   maintenance path still works.

## GitHub reports reviewed — 27 Oct 2026

[Issue review](github-issues-20261027.md): Windows11 installation success is now
recorded in README. A startup capability-cache fix for missing keyboard/touch
haptics passed real-source sanitizer regression tests and a targeted library
build. A missing/empty radio-enable property now defaults on after persisted
properties load, preserving explicit0. The public vendor image already defaults
radio=1; the reporter's unset runtime value remains unexplained. Source changes are pushed to main; no updated ROM images have been published
or flashed. Reporter follow-ups are posted; hardware acceptance remains pending.

## Current status — 16 Oct 2026

Temporary wake diagnostics have been removed and normal booted338859 /
vendor4ddfbd57 restored, retaining the reviewed touch fix. Readback and protected
regions passed; Android boot completion verified at20:36UTC on16October.
The captured two-press sequence was a debugging-configuration effect: Stay Awake15
left Android awake behind zero-brightness DIM. Both Power presses worked.
Stay Awake is now0. The extra brightness candidate was cancelled, never flashed,
and withdrawn from production source. No collector or updater remains running.
See [wake investigation](wake-two-press-20261016.md).

Latest signed user ROM restored and verified on the spare: boot ed338859,
system 4a2753bb, vendor 4ddfbd57, DTBO 69251122; corrected Settings d5c04705
is a platform-signed system-app update. API37/user/release-keys/orange/Enforcing.
See [current handoff](handoff-20261005-claude.md) for exact hashes and installers.

La Poste's original app passed activation/SMS/login and the owner's INPI filing
with permanent per-app compatibility. App info has the optional switch; other
apps default off. This does not provide Google certification or signed hardware
attestation. See [feature details](per-app-bootloader-compat-20261015.md).

**Google Play access is restored**, confirmed by the owner on16October; cause
unknown. No full userdata wipe was performed by this agent. Preserve the working
account/registration state; the [earlier audit](laposte-change-audit-20261016.md)
remains historical evidence, not an instruction to resume resets.

The common-init quiet-console wake fix is installed. The captured two-press wake report is closed as a debug-configuration effect;
USB-connected touch passed the owner tests and charger-register readback. The temporary Power-counter diagnostic has been removed;
browser redirect work remains prepared only. Both source experiments are outside
automatic build paths.

The table retains the 13 October broad hardware acceptance baseline except for
these updated open items. Earlier development builds and full history are in
the [archive](archive/handoff-20261005-20261016-history.md).

Legend: **OK** = verified on the phone (by Pierre where noted) · **PARTIAL** = works with known gaps · **UNTESTED** = built in,
not yet exercised · **OPEN** = not working / not started.

| Area | Status | Evidence / notes | Next |
|---|---|---|---|
| Boot, restart | OK | Restart from Android works under enforcing (13 Oct, back in 45 s). | The first boot after the user wipe landed in the diagnostic recovery once; it was left with a sysrq reboot. The wipe flow should end with a reboot, not a power-off. |
| LCD display, touch, GPU | PARTIAL | Normal awake UI works; owner confirms missed touches improve when USB is unplugged. | Charger-mode touch candidate installed and booted 16 Oct; USB taps/swipes and touch after owner-reported 20-minute sleep passed; two-press report explained by debug Stay Awake; see touch-charger-integration-20261016.md. |
| E-ink mirror, LCD<->e-ink switch, e-ink key wake, lock clock | OK (Pierre, 29b enforcing) | Enforcing needed the mirror rule `gpu_device:dir search` (round 29b) and `hal_graphics_composer_default:fd use` (in the tree and the user build). TPS65185 latched-UVLO fix: tps65185.ko 0cc74f3b (round 29+), see `firmware/extracted/eink-tps-20261013`. | — |
| CPU frequency (CPRh + OSM) | OK | Both clusters reach the top frequency (1843/2208 MHz). | Closed-loop CPR. |
| CPU idle / suspend power | PARTIAL | Overnight drain on 12-13 Oct was 349 mA: the gold cluster busy-looped in s2idle on PSCI states the TZ rejects. Fix F1: `init.a6l.cpuidle.rc` (WFI + CPU power collapse only, `persist.vendor.a6l.cpuidle.pc_only=1`, round 29+). Live test: CLOCK_MONOTONIC frozen 93 % of the time while screen off. See `firmware/extracted/battery-20261012/README.md`. | Measure an unplugged overnight run (`measure/a6l-pm-log.sh`). Phase 2: L2 power collapse via DT (`dt-psci-idle/`). mdss_ahb fix. |
| Hardware video encoder / decoder (Venus) | OK (Pierre) | Gallery freeze fixed (Codec2 0010, round 27). | Video range tag. |
| Camera: 3 sensors, photo/video, AF, tap-to-focus, flash/torch | OK (Pierre, round 28) | Core r14 c78bfe0a, HAL r15 e3744657, tuning V2g. Tap-to-focus, fast AE, no colour dance. HAL NULL-settings bug fixed (0118). | Image quality is still slightly below stock. |
| Speaker, earpiece, wired headset, microphone | OK (Pierre) | In-call volume keys and headset routing fixed (round 27: audio r3, HAL 0006/0007, TFA 0005 health). | — |
| Wi-Fi (WCN3990 / ath10k) | OK | Works under enforcing. Needs the modem up (rmtfs). | `wlan0` MAC is not set ("mac-failed": `ip` is a system binary), so it stays random. |
| Modem / data / calls / SMS | PARTIAL (Pierre) | Data, SMS, calls, in-call speaker, volume and headset work. Enforcing blocker fixed in 29b: rmtfs/tqftpserv AT_SECURE dropped LD_LIBRARY_PATH; fix `allow a6l_radio_ctl ... noatsecure`. | VoLTE: the carrier (Orange) refuses Hisense devices; not a ROM bug. |
| Bluetooth, GNSS, sensors | OK (Pierre) | — | Hall/cover not checked. |
| Charging / battery status | OK (Pierre) | pmi8998_fg fix + guard Q8/Q9; QC3 9 V. | voltage_max for the speed label. |
| Thermal | OK | Skin mitigation in the thermal HAL (round 28). | Charging skin budget in the guard. |
| SELinux | **OK, enforcing** (13 Oct) | Feature pass on 29b enforcing: camera ×3, video, Gallery/YouTube, BT, Wi-Fi, e-ink, restart. Remaining denials are AOSP/GMS noise. | — |
| User build (release keys) | PARTIAL | Builds, signs and audits. The wipe install works. | The published build enables USB debugging by default because init uses `ro.adb.secure=1` to select ADB when no USB configuration is set. The A6L user-build default is fixed in source and requires a rebuilt image. During setup, unplug USB to avoid the Google "Copy apps & data" crash. |
| Google apps / Play Store | OK (owner,16Oct) | Access restored; cause unknown. Earlier controlled comparison remained blocked. | Preserve current account/registration state. |
| **Stability** | **OPEN** | SMPL resets under load on 9 Oct and 12 Oct, with no BCL/LMh current limiting. On 13 Oct, on the user build, two hard resets (`powerup_reason=HRST`, FSCK at next boot) during heavy use: an app crash loop, and the Play Store. The user build keeps no kernel log, so the cause is unknown. Round 29b was not soak-tested. | Soak 29b (userdebug keeps kmsg in /data via a6l_bootlog_data). Ramoops/pstore. BCL register path. |
| USB while asleep | OPEN | adb drops at every suspend (dwc3 not kept in L2). | Keep the link in L2 like stock. |
| /data encryption | WIRED, NOT BOOTED | 11 Dec 2026: releases from rel5 on use `fstab.qcom.fbe` (file-based encryption v2 on /data, software keys, no metadata encryption). Needs a data wipe on a phone installed unencrypted. | 405cdc7 |

---

## History (dated, older first-paragraph summaries)

Latest 4 October evening: r7c logger-only vendor update is installed. All29
runtime pins pass. Both fixed rings accept fresh CRC-checked markers through
38minutes awake with stable2.1MiB metadata headroom. Phone stays awake on LCD
while USB plugged; no unattended sleep or hardware-codec probe is performed.
RAM retention fails across both tested recovery resets, including explicit warm.
Sleep root cause remains unknown; PM_DEBUG kernel scope and module ABI audits pass.
Actual Android DT confirms Venus hardware-codec block disabled. Native software
AVC format probes encode about37-38ms/frame; both formats decode identically,
with no encode-only NV12 speed gain. C2 input candidate remains uninstalled.
Camera colors/framing/speed and e-ink notification artifacts remain open.
See logger-r7c-20261004.md and video-encoder-audit-20261004/README.md.


**Latest, 4 October:** r7c is installed and all 28 runtime pins pass. Saved front
video improves from about 3.7 to 9.3 fps and finalizes normally 2.643 seconds
after Stop. RGB preparation falls from about 250 to 58 ms; software compression
still takes about 57 ms. Native capture keeps pace at 48 kHz and closes normally,
without the prior sustained audio-gap pattern. Recording still falls short of
30 fps. A signed Camera-only update now bypasses the viewport GL pass and
physically delivers YUV to Codec2; its saved front video improves further to
16.463 fps with normal saving and contiguous AAC. This is an app trial on r7c,
not a new image; broader orientation/mode/camera acceptance remains pending.
Camera colors, audible speech/playback/calls, e-ink labels and lock/wake
reliability still need acceptance. No next build has started. Prior paragraphs
below retain their dated evidence. See [r7c report](rom-r7c-20261004.md).

**Current update, 4 October 2026:** LineageOS 24 r6z is installed, boots and
passes all21 runtime payload pins. Hardware graphics and touch work. Photo
previews measure about29/30/28fps; front VIDEO preview now measures29.995fps
after removing RAW resizing. Encoded HD video still measures4.099fps; conversion
versus software compression is being measured. Clean recordings save and close
normally, with about6s finalization delay. The PCM negotiation correction passes
73 hardware-buffer wraps without the former premature XRUN; audible playback,
fresh spoken recording and calls await acceptance. Launcher e-ink labels are
installed, optical result pending. Washed colors and intermittent sleep remain
open. Late recovery USB was partly its gadget watchdog, not proof of a four-minute
Android shutdown. Default-off r7a timing/calibration diagnostics are in preparation.
Current evidence: [r6z report](rom-r6z-20261004.md) and
[master TODO](master-todo-20260925.md). The chart below is the historical
23 September recovery/RAM baseline, not the installed Android acceptance list.

**Historical baseline, 23 September 2026** (after the V71 sessions of 21 Sep, the e-ink bridge work of 22–23 Sep and a review of
every attended-session report). Dated reports are the evidence.

**Phone state:** rooted stock Android (Magisk, boot partition) with the **V71 diagnostic recovery** in the recovery slot.
Everything below runs **from RAM** under V71 (bundles pushed over ADB); nothing of LineageOS is installed on the eMMC.
**Target:** a usable, installable LineageOS 24 image with both displays.

Legend: **Works** = shown on the phone by the user or by read-back; **Partial** = some parts shown, a known blocker left;
**Prepared** = offline work only; **Open** = nothing started.

## Status chart

| Area | Status | Shown on the phone | Next missing checkpoint | Evidence |
|---|---|---|---|---|
| Kernel / boot | Works (diagnostic) | Linux 7.2.3 phone kernel, V71 recovery, stable | production config, watchdog, reboot/suspend | attended-session-results-20260921-v71.md |
| USB / ADB | Partial | authenticated ADB, fast transfers | recovery USB sometimes not enumerating; MTP, OTG, charging negotiation | recovery notes |
| Internal storage | Partial | eMMC read, firmware hashes, read-only mounts | persistent install location (**Pierre's decision**), writable data, encryption | roadmap-to-working-image-20260920.md |
| **LineageOS UI** | **Works from RAM** | welcome screen → setup wizard played through, usable, boot ~2 min | real Android `init` + vendor image instead of the test supervisor; persistent install | phone-framework-first-boot-20260920.md, …-v71.md |
| LCD | Works | native DPU + DSI0 + FT8719 driver, colours, brightness | blank/unblank + resume | …-v71.md |
| **GPU** | **Works** | Adreno 512, Mesa freedreno GLES 3.1 drives SurfaceFlinger, no faults/underruns | Vulkan (turnip), GPU power management, HW video codecs | attended-session-results-20260921.md |
| CPU frequency | Open (known gap) | cores stay at the bootloader frequency (measured: not slow) | CPR3/OSM port for SDM660 (multi-day, voltage — attended only) | cpufreq-assessment-20260920.md |
| Front touch | Works | multi-touch in LineageOS | edges/rotation, suspend | android-input-v47 |
| Buttons | Works (events) | power, volume, e-ink key (code 616) | Android actions/wakeup | controls-v46 |
| Vibration | Partial | commands succeed, nothing felt | stock PM660 haptics config review | controls-followup |
| **Rear e-ink** | **Works** | kernel bring-up (V73 panel driver) + on-phone service `a6l_epdd` (stock TCON + panel waveform): 16 dithered greys, quality/partial/fast/fastest/clear modes, no ghosting after clear, stock-order power | Android integration (what goes on the rear screen), on-demand full clear, repeat on fresh boots | claude/fresh-eye-eink-bridge doc; attended-session-results-20260922-eink-bridge.md |
| Rear touch | Works (events) | ft5x06 3-0038, taps counted | face switching, inactive-face rejection | …20260921.md |
| Battery readings | Works | voltage, capacity, current, temperature | Health HAL accuracy | — |
| Charging / thermal / sleep | Open | — | charger policy, thermal, deep sleep | — |
| ADSP | Works | boots, QMI services on node 5 | — | …20260921.md |
| Motion sensors | Partial | SMGR up → IIO accel/gyro/mag | Android sensors HAL (IIO) | …-v71.md |
| Light/proximity | Partial | TMD3702 answers at 0x49 (front STK3338 never answers) | TMD3702 driver (none upstream) | …-v71.md |
| Audio | Partial | APR/q6 stack, pm660l codec, sound card "Hisense A6L" registers (0 route failures) | first playback (earpiece/headset); speaker needs a TFA9894 amplifier driver | …-v71.md |
| Modem | Partial | boots, all QMI services register (NAS, UIM, voice, WMS, WDS…) | crash after ~16 s: `dog_hb` diag task starvation → needs a diag router | radio-first-boot-20260921.md |
| Wi-Fi | Partial | ath10k_snoc probes | blocked by the modem crash + tqftpserv paths / `wlanmdsp.mbn` | radio-first-boot-20260921.md |
| Bluetooth | Partial | hci_uart + QCA load | `msm_serial c1af000` probe −22 (DT fix) | radio-first-boot-20260921.md |
| Cellular calls/data, GNSS | Open | — | after the modem is stable | — |
| Cameras | Open | — | — | — |
| Fingerprint | Open | — | needs TEE path | — |
| Installable release | Open | — | real init + vendor image, install location, enforcing SELinux, signing, recovery/OTA | real-init-container-design-20260921.md |

## Next steps, in order
1. Modem: diag router so the modem stays up → Wi-Fi (tqftpserv paths, `wlanmdsp.mbn`) → GNSS.
2. Bluetooth UART DT fix → `hci0`.
3. Audio: first playback on earpiece/headset through the pm660l codec; TFA9894 speaker driver.
4. E-ink into Android (service + display policy), rear touch routing, e-ink key.
5. Real Android `init` from RAM (container design) → then persistent install once Pierre picks the location.
6. Sensors HAL, TMD3702 driver, vibration, charging/thermal/suspend, cpufreq.
7. Cameras, fingerprint, release engineering.

After each meaningful test: update this chart, link the report, and separate "command succeeded" from "user saw it".

## 11 Dec 2026 (afternoon): owner's decisions after the four reviews

- **Branch.** `main` fast-forwarded to `review-20261120` (168 commits) and checked out; work continues on `main`.
  Pushed to origin at the owner's request ("make sure everything is committed and on GitHub"): origin/main = main.
  Before the push the 30,186 added lines were scanned: no key blocks, tokens, private addresses, Wi-Fi name, MAC or
  serial among them. NOT new, and still public from earlier pushes: the spare's USB serial (316 lines in 237 files),
  private LAN addresses (54 lines), a Wi-Fi name (2 lines), MAC addresses (36 lines), one phone number, and IMEI-like values in radio tests (real or not: not checked).
  Removing them from the history needs a rewrite and a forced push: the owner's decision, not done.
- **Camera hardware-ISP sources were never lost**, only never committed. Now in git (8b8dcf8):
  `device/hisense/a6l/kernel/camera/hwisp` (kernel m4 + the four patches) and
  `device/hisense/a6l/camera/libcamera/hwisp` (29 patches, the r14 core source). Provenance: rel4's `qcom-camss.ko`
  has exactly the eight `a6l_isp*` parameters of the m4 source; the tracked `libcamera.so` carries strings that exist
  only in r14. Not verified: that the patches on libcamera v0.7.2 reproduce the r14 tree.
- **Kernel work trees.** The two git checkouts of Linux 7.2.3 in WSL had uncommitted A6L changes (14 and 19 files);
  saved as patches in `device/hisense/a6l/kernel/local-trees` (394127a). Whether upstream 7.2.3 plus the tracked
  patches gives the shipped kernel is not checked (audit running: docs/review-20261211/outside-git.md).
- **Signing keys** backed up off the build machine (owner's instruction, location in the session notes):
  `a6l-release-signing-keys-20261211.tar`, 268 files, compared identical with the originals. Not encrypted further.
- **Charge guard N1** (81838f6): an unreadable fuel gauge no longer suspends charging. Owner: no protections that are
  unnecessary and can strand the phone. The charger chip keeps its own limits whatever Linux reads (`jeita_hard`
  0/55 C, `jeita_soft`, float 4.40 V; fcc-jeita patch). New rule: 5 V at once; the last decision is kept for
  `ND_GRACE` = 4 evaluations (about a minute; a glitch does not undo a hot/cold/warm hold); then charging at 5 V with
  the source's input limit. `A6L_POWER_SIM PASS` (9 new or changed checks). Not on a phone before rel5.
  What stock does was not measured; the statement about the chip's own limits is from our driver patch.
- **Encryption** (405cdc7): `build-release.sh` sets `A6L_FSTAB=fbe`; `fstab.qcom.fbe` = `fstab.qcom` + the
  `fileencryption=aes-256-xts:aes-256-cts:v2` flag on /data, nothing else (release check phase + static test FBE-1..3);
  recovery fstab same flag. Checked: installed kernel config has FS_ENCRYPTION, XTS, CTS, SHA512, HMAC; rel4 already
  ships KeyMint nonsecure + Gatekeeper nonsecure + keystore2; uncrypt and the Updater handle an encrypted /data
  (the Updater copies the package before uncrypt rewrites it); init restarts into the recovery asking for a wipe if
  an unencrypted /data meets this fstab. The boot image stays the pinned one (its ramdisk fstab is read for system
  and vendor only). Limits: software keys (no TEE), so a short PIN can be searched offline from a copy of the flash;
  no metadata encryption. The step rel4 -> rel5 needs `--wipe-data` (the tool refuses keep-data: "encryption
  differs"). rel4 on the spare today: `ro.crypto.state` = unsupported.
- **rel5** = rel4 + encryption + charge guard N1: build started 11 Dec (check prep build).
- **Flashing tools for any A6L**: audit agent running (docs/review-20261211/flashing-tools-generic.md). The tools' own
  tests pass on the tree that is now main (ROM_FLASH_GUARDS PASS, ROM_UPDATE_TESTS PASS).
- **E-ink**: the three proposals of the review are complementary (3 builds on 1). Owner: 1 and 2 for the first release,
  3 later. Implementation of proposal 1 (streamed scan-out, rail hold) started in an agent; nothing committed yet.
- Review item still open: the release cmdline has `panic=0` and only the shutdown path sets `kernel.panic=5`
  (init.a6l-rebootguard.rc), so a kernel panic while running halts the phone. Not changed.
- **Switch wrote the rel4 Lineage recovery** (owner's yes, 11 Dec 13:40): slot = `6f2a7192...`, the hash the build
  recorded, written and read back at the first try; 131072 sectors written; Android not restarted, Enforcing, no
  denial for the switch. Next: restart into it (owner at the phone; owner's yes).
- **rel5 build, first pass** (13:34-13:41, not signed): the built vendor fstab is `fstab.qcom.fbe`, the recovery
  fstab carries the flag, the charge guard is the N1 one. It will be rebuilt with the general fixes before signing.
- Owner (13:45): also do the camera improvements and all the general fixes. Agents started: camera (ABF session bug,
  video colour tag, lens shading from stock meshes, stock noise profiles, white balance; stock tuning tables stay
  out of git until the owner decides) and general fixes (panic=5 at boot, radio start retry, factory Wi-Fi address
  under enforcing, checks that cannot fail, reboot guard sync; low-battery analysis). Camera and e-ink changes are
  planned for rel6, which then serves as the update-from-Settings test from rel5.

## 11 Dec 2026 (evening): audits, agents' results, rel5 signed and staged

- **Work outside git** (audit: docs/review-20261211/outside-git.md): 12 of the 135 shipped kernel modules and parts of
  the kernel image had no tracked source. 258 source and patch files were copied into git (eb1157c; index:
  device/hisense/a6l/kernel/SOURCES-SAVED-20261211.md). Still open: the build reads the old working folders, not the
  tracked copies; the kernel base is a commit of a community branch (sdm660-mainline, qcom-sdm660-7.2.y), still an
  ancestor of that branch on 11 Dec, not secured by a fork or tag; a fuel gauge patch of 9 Oct has not shipped since
  1 Dec (saved as "not-shipped"; whether the drop was meant is open).
- **Flashing tools for any A6L** (audit: docs/review-20261211/flashing-tools-generic.md): 43 pins, a public path
  through the signed update package and the Lineage recovery, a 13-step plan. Steps 1 to 3 (phone identity, identity
  record in captures, model partition table) are written and host-tested (flash guards 13, keep-data 35, stage-kit
  7), on branch `tools-identity-steps-1-3`, NOT on main: the eMMC serial path has never been read on the phone and
  two stage scripts do not yet carry the new files. First try = a no-write backup-only run.
- **General fixes** (5a33ea6, on main, in rel5): kernel.panic=5 from early-init; radio prerequisites retried up to four
  times; factory Wi-Fi address set by a labelled helper (the driver's permanent address stays random: needs an
  ath10k patch); release checks that can fail; reboot guard syncs and powers off on a power-off request. Host tests
  only. Left out on purpose: the watchdog (attended test first) and low battery (analysis: off-mode charging cannot
  trigger with `androidboot.mode=normal` on the pinned cmdline; nobody has seen this phone run empty).
- **E-ink proposal 1** (streamed scan-out, frame pool, 1 s rail hold, real-time scan-out): written, 43 host tests
  pass, the scanned-out frame sequence is identical to the old daemon's in six configurations. On branch
  `eink-s1-streamed-scanout`, NOT on main, planned for rel6. Real-time priority needs an rc change
  (`rlimit rtprio` or CAP_SYS_NICE + a policy rule). Runtime switch: `stream 0|1|default` on the daemon's socket.
- **Camera A to C** (ABF strength carried across sessions; video dataspace; lens shading from stock meshes): written,
  host-tested (kernel 110, parser 379, dataspace 12), on branch `camera-iq-abf-lsc`, NOT on main, planned for rel6.
  The stock tuning tables are generated into a git-ignored folder and are not in the repository. D (stock noise
  profiles) and E (white balance) in progress.
- **Wipe mode and encryption** (def305f): the wipe-data update refused every encrypted target; it now accepts ext4
  that is plain or in the one wired mode (`fileencryption=aes-256-xts:aes-256-cts:v2`), both ways, and nothing else.
  New host test tools/tests/test-rom-wipe-compat.py.
- **rel5 signed** (14:15-14:34; `24.0-20261211`, build utc 1796995015): rel4 + /data file-based encryption + charge
  guard N1 + general fixes. The e-ink, camera and tools branches are not in it. Images: system `265acf02`, vendor
  `9239e689`, boot `903db5a0`, dtbo `69251122`; Lineage recovery slot hash to expect `6ad97b2a...`.
  Independent look at the signed images: PASS. The vendor fstab is `fstab.qcom.fbe`; the recovery fstab carries the
  flag; the recovery policy is rel4's; against the rel4 vendor image only the fstab, four scripts/rc files, the
  recovery and its install script, build stamps and 17 modules (build id) differ, and the vendor policy differs by
  source line markers only.
- **rel5 kits staged** in WSL: `rel5` (rel4 -> rel5) and `rel5-revert` (back to rel4), BOTH WIPE-DATA kits (first MiB
  of metadata and of userdata zeroed; the keep-data dry run refuses "encryption differs", as it must). Not flashed.
  Before the flash: the diagnostic recovery must be back in the recovery slot (switch, owner's yes), and the flash
  itself erases the spare's data (owner's yes naming the wipe).
- **Camera D and E** (branch `camera-iq-abf-lsc`, second commit; not on main, not run on a phone): D = ABF noise
  profile per sensor gain from the stock tuning (kernel 0007, libcamera 0123; stock selects by sensor gain on all
  three cameras; host tests kernel 156, abf 55, extract 551). E = white balance estimate held to the line of stock's
  reference illuminants (IPA patch 0124, 28 host tests): the rebuilt IPA module is built but NOT SIGNED. The
  libcamera IPA signing key of the earlier build rounds is readable by root only and build steps run as a6l, so
  signing it is the owner's decision; unsigned, it is not installed and the hold is absent. The camera module's
  EEPROM is not usable (no driver, no dump). `libcamera-vendor.mk` copies the stock tables from
  `A6L_STOCK_TUNING_DIR` when present; the release prep does not put them there yet. Built binaries (A-D) are in
  WSL, outside git, until integrated for rel6.
- rel5 kits verified on the laptop (wipe dry run passes; waived: "/data filesystem or encryption differs"); laptop
  scripts `flash-rel5.sh` and `flash-rel5-revert.sh` written, not run.
- **First start of the rel4 Lineage recovery** (t114, owner's yes, 11 Dec 18:13:50; owner at the phone):
  - USB: PASS. The laptop saw the recovery (18d1:d001) 14 s after the restart, adb "unauthorized" as a release build
    should be. On rel3 nothing ever appeared. So the UDC pull-up rule works.
  - /cache: PASS by the owner's eyes (no "Failed to mount /cache" lines). Not confirmed from a log.
  - Keys (volume, power): work.
  - Front touch: DID NOT RESPOND to a tap on "Apply update". Cause open.
  - The recovery "swapped" by itself when the owner picked the phone up: the laptop saw fastbootd (18d1:4ee0) from
    18:46:39 to 18:47:24, then the recovery again, then Android at 18:47:56 after a power-key press on "Reboot
    system now". So something selected Advanced > Enter fastboot. Hypothesis, not shown: the REAR e-ink touch panel
    is live in the recovery (edt-ft5x06 binds both controllers; Android lists "generic ft5x06 (8d)" 1080x2340 front
    and "(82)" 720x1440 rear) while the front one failed its probe (the known race: Android's module script re-binds
    1-0038 with the LCD on, the recovery has no such step), so a hand on the back of the phone drives the menu.
    If so a palm could also reach "Factory reset": until fixed, hold the phone by its edges in the recovery.
  - fastbootd starts and enumerates on USB (first time seen on this port); not exercised with a client.
  - "Apply from ADB" not reached. No recovery log: the recovery writes /cache/recovery/log only after an install or a
    wipe (save_current_log), so a plain visit leaves nothing for Android's dropbox (my earlier note that the next
    failure would not be blind was wrong for a visit without an install). Shell cannot read /cache or pstore on a
    user build.
  - Android back on rel4, Enforcing; slot still the rel4 Lineage recovery (6f2a7192). The recovery probably cleared
    the bootloader message again on its way out; flash-rel5.sh reads and repairs it in the diagnostic recovery.
  - For rel6: front touch in the recovery (re-bind step), the rear touch ignored there, and the recovery's kernel log
    saved to /cache at every start.
- **rel5 flashed on the spare with data erased (t113, 11 Dec 19:06 to 19:22; state on 12 Dec 12:20).**
  - 19:06:12 the switch wrote the diagnostic recovery back (read back, was lineage, tries 1). 19:06:59 flash started
    (`start-flash-rel5.sh`, laptop `flash-rel5.sh`). The bootloader message was `boot-recovery` again and was
    rewritten to `bootonce-bootloader` from the diagnostic recovery (one 4 KiB write to misc, as at the rel4 flash).
  - Kit tool (`--mode update --wipe-data`, adb-recovery): vendor 9239e689 and system 265acf02 written and read back,
    boot and dtbo skipped as unchanged, first 2048 sectors of metadata and of userdata zeroed and read back,
    protected regions unchanged. Waived by the wipe: ext4/none -> ext4/fileencryption=aes-256-xts:aes-256-cts:v2.
  - **Tool defect:** the run then stopped with `worker_exit 1` on its last step, `toybox poweroff`, which the
    diagnostic recovery (v74) does not have ("Unknown command poweroff", exit 127). Before 54b2235 (20 Nov) the
    power step ignored its result; since then it is checked, and this was the first update run to reach it on that
    recovery with the new code. Nothing was half-written. To fix: power off / reset by sysrq when the applet is
    missing. `flash-rel5.sh` stopped at FLASH_NOT_CONFIRMED and left the phone in the recovery.
  - 19:18:49 restarted by hand (`rel5-finish-restart.sh`: checks the report says exactly the above, then sync and
    sysrq b; the kit tool was not run again). USB: 18d1:4ee1 at +166 s, 18d1:4ee7 at +208 s, adb state `device`.
  - **Open, seen from the laptop only:** the laptop's adb gets the connection banner (product lineage_gsi_a6l) and
    state `device` on erased data, with no key shipped in a release image, but every service is refused (`shell`,
    `exec-out` and `sync` all "closed"). And the phone drops off USB and comes back about 77 times an hour, all
    night (19:00 to 12:00, every hour between 73 and 90), from the phone's side: the laptop's capture loop only
    polls. No log could be read. Cause not known for either.
  - 12 Dec: the owner sees the welcome screen (first-start set-up), so the system starts. Encryption state, general
    fixes and charge guard not verified yet: needs USB debugging switched on after the set-up.
  - Set-up option "Update Lineage Recovery alongside the OS": to be left off (the slot holds the diagnostic
    recovery; BoardConfig-release.mk says no service starts install-recovery.sh, not re-checked on rel5).
- **rel5 verified on the spare over adb (t113, 12 Dec 12:21), and the two open points of the night explained.**
  - `24.0-20261211` (build utc 1796995015), user, release-keys, Enforcing; boot reason `reboot,factory_reset`;
    uptime 17 h, so no restart since the flash. `ro.crypto.state=encrypted`, `ro.crypto.type=file`; /data ext4 on
    userdata, /metadata and /cache mounted; vendor fstab carries `fileencryption=aes-256-xts:aes-256-cts:v2`. No lock
    credential set yet (CredentialType NONE). Recovery switch check: slot = diag (8ecb8e9e). 0 fatal exceptions,
    0 native crashes, 75 denials in the buffers, none new in kind (kmsg_debug writes by a6l scripts, dex2oat,
    boringssl self test, shell reads from my own checks).
  - Not verified on a user build over adb: `/proc/sys/kernel/panic` (shell may not read it); the radio and Wi-Fi
    state properties read empty to shell (vendor_a6l_prop is not readable by shell); `a6l_radio` has run and stopped,
    wlan0 exists, SIM absent. The phone's clock was 5 h 04 min behind (new data, no network time yet).
  - **adb before USB debugging was on = Android's trade-in mode**, stock behaviour, not ours: on the first set-up
    screen adbd runs with authentication off (`should_enter_tradeinmode()` in packages/modules/adb daemon/main.cpp;
    adbd logged "authentication not required") in a restricted domain, and refused every service I asked for
    (shell, exec, sync). It ended when the set-up was completed; adbd then restarted with the normal prompt
    (`adbd_auth: sending prompt`), which the owner accepted.
  - **USB drops all night = the phone going to sleep on the laptop port.** Phone side: 1420 USB disconnects in
    10.6 h, about 135 an hour, 557 of them in second :00 and 137 in :59 of the minute (the e-ink clock's minute
    wake-up); none while the owner used the phone. Stay-awake was no longer set after the wipe. Before the wipe it
    was at 15, which hid this. Suspend counters are not readable on a user build, so the sleep itself is inferred.
    A stock phone stays awake while a computer has its USB port configured; to do for rel6: hold a wakeup source
    while the port is configured by a host (as v34 does on a raised Quick Charge adapter).
  - Stay-awake reads 15 again on 12 Dec 12:22 (set by the owner in Developer options).
- **Flashing tool: power step fixed (12 Dec).** `RomUpdateAdbV1.power()` returns what was done. A recovery without
  the applet (exit 127, "Unknown command") is no longer a failed update: `reset` falls back to sync + sysrq b and
  checks the phone left adb; `off` leaves the phone in the recovery and reports `power: left-in-recovery` (worker
  exit 0, a note is printed). Other failures stop as before. New `tools/tests/test-rom-adb-power.py` (12 checks);
  wipe-compat, flash-guards and keep-data suites still pass. Not run on a phone. The kits on the laptop still carry
  the old copy.
- **Camera white-balance module signed (13 Dec, owner's yes).** The IPA module with patch 0124 (white balance held
  to stock's reference points; WSL `camera-iq-20261211/out-de/ipa_soft_simple.so`, e25529d2) was signed as root in
  WSL with the libcamera build's own IPA key, used in place and not copied. Checked afterwards as the build user:
  the signature (29064a04) verifies with `prebuilt/ipa-public-key.pem`; that public key is inside both the new and
  the installed `libcamera.so`; a module with one byte changed is refused; the old signature does not fit the new
  module. No root-owned file was left. Nothing installed yet: the module goes into rel6 with the camera branch.
- **rel6 content decided and written (13 Dec).** rel6 = rel5 + e-ink S1 + USB stay-awake + recovery fixes. The camera
  work is NOT in rel6 (below). Nothing of this has run on a phone.
  - **E-ink S1 merged** (`eink-s1-streamed-scanout`, 4432bd4). Review: the streaming logic read line by line (frame
    hand-over under the job lock, underrun inserts the idle frame and never repeats a drive frame, no user of the frame
    store after an update); host tests run from an exported copy: 43 pass, the 917 drive frames of the scenario equal
    the source before S1 frame by frame in six timing configurations. Start-up: `rlimit rtprio 2 2` so the scan-out
    thread gets SCHED_FIFO 2 while an update is driven; `--vblank-fault 0` from the rc (a missed vblank is logged,
    not turned into a failed update and a full clear of the panel: it was only logged before S1, 9 of 403 updates);
    `persist.vendor.eink.stream` / `.vblank_fault` switch both. To measure on the phone: time between updates
    (0.84 s before, about 0.50 s expected from the timing model only), missed vblanks with the real-time priority.
  - **Camera branch reviewed, sent back** (`camera-iq-abf-lsc`, independent review agent; finding 1 confirmed by
    reading). 1: the lens shading compensation divides ALL exposure statistics by the mesh's mean gain (1.59 / 1.65 /
    1.94), so a clipped pixel reads at most 0.63 of white and the highlight limit and the clip detection can never
    trigger: bright skies would blow out. 2: the kernel's lens shading switch is read from sysfs with "on" assumed
    when unreadable. 3: no way to switch the new hardware features off on a release build (module parameters need
    root). 4: bank guard assumes 15 fps. Also: reloading tables while streaming has never run on hardware; merging
    the branch changes no image (prebuilts, module and tables are not staged, `check-rom-v2-image.sh` pins the old
    module). Checked and sound: sources equal base + patches byte for byte, host tests pass (kernel 156, libcamera
    119, extraction 547), sanitizer runs over frame sizes, tables and driver sequences without fault, locking,
    control layouts. A fix agent works on the branch (items 1 to 4, in `libcamera.so` so the signed IPA module stays).
    The camera goes into the image after rel6, in a round of its own.
  - **USB stay-awake (charge guard U1).** `/sys/power/wake_lock a6l_usb_host` while the cable is in and the finished
    detection says USB host; released at the unplug, on a charger, or when the computer has suspended the bus at two
    evaluations in a row; `persist.vendor.a6l.usb.awake=0` switches it off; a lock left by a previous instance is
    released at start and at SIGTERM. Policy: `wakelock_use(a6l_chg_guard)`. Host tests: 9 new checks in
    `power/test/sim-power.sh` (206 with the old ones). One old check (Q7, a path without `usb_port` that the new code
    leaves at its first line) failed once in three runs of the changed tree; the committed tree passed its one run.
    Timing-based test, cause not looked into.
  - **Recovery (rel6).** (1) the init file unbinds the rear touch panel (3-0038) before the menu starts; (2)
    `/a6l-recovery-aux.sh`, started once in the recovery's domain, binds the front touch (1-0038) again up to 10
    times 2 s apart when its probe failed (the menu takes a late touch device: minui watches /dev/input), and (3)
    saves the kernel log to `/cache/recovery/a6l_recovery_kmsg` at every start (previous one kept as `.1`), which a
    bug report from Android collects. Why the front touch probe fails in the recovery is NOT known: (2) is an
    attempt, (3) is how to find out. Five recovery-only rules on `sysfs_a6l_touch` (init: search + write; recovery:
    dir read, write, link read). Offline check `rel6-recovery-policy-check.sh`: m4 gives exactly seven rules in the
    recovery and none in Android, the rel5 recovery policy source compiles with them and refuses a forbidden one,
    and the platform rules the helper needs (transition from a rootfs file, toybox, syslog_read, kmsg, cache files)
    are in the compiled result. Host test `rom/release/recovery/tests/sim-recovery-aux.sh`: 10 checks pass.
- **rel6 built, signed, checked, staged in WSL (13 Dec 21:43 to 22:20). Not on the laptop, not on a phone.**
  - Build 16 min (incremental), sign 6 min, update package 2 min; disk check normal (C: 172 GiB free at signing, WSL
    disk file unchanged at 890 GiB). Version `24.0-20261213`, build time 1797194687 (rel5: 1796995015, so the Updater
    sees rel6 as newer). Images: system 9fe3cbb6, vendor c1290364, recovery 6a627914, boot 903db5a0 and dtbo 69251122
    unchanged. Slot hash the switch must report for the rel6 Lineage recovery: **2de90a44c7396f7c**; diagnostic
    8ecb8e9e as always.
  - Before signing (`rel6-built-look.sh`): guard, e-ink rc, e-ink daemon with S1, recovery init file and helper equal
    the repository; the recovery policy as built has our seven rules and the touch driver folder label; Android's
    policy lets the guard write `/sys/power/wake_lock` with `block_suspend`. Two checks failed at first and were
    wrong, not the image: the capability rule is written with `self`, and `allow init sysfs_a6l_touch:dir` is the
    platform's own rule for every sysfs type (identical in rel5). Android has no file rule on the touch driver for
    init or recovery.
  - After signing (`rel6-image-look.sh`, vendor image unpacked and compared with rel5's): PASS. Changed files: guard,
    `a6l_epdd`, `a6l_eink.rc`, the recovery image and its install script, the two policy files, three build.prop, 17
    kernel modules by build stamp; nothing added or removed. Vendor policy: 14 new lines, all naming the charge guard
    (`wakelock_use`), none lost. Recovery ramdisk against rel5's: helper, init file, policy, prop.default, and the
    touch module by build stamp. Update certificate = rel5's. Switch simulation on the image's own files: 26 checks.
  - Kits (WSL): `kit-r7c-rel6-20261213` (system + vendor, keeps /data) and `kit-r7c-rel6-revert-20261213` (back to
    rel5), both verified; tools from main d94a8c0, so with the power-step fix 5d5f7b1.
  - **Install from Settings, checked offline against rel5** (the release on the spare, whose recovery would do the
    install): the package writes system, vendor and boot (boot = the pinned image) and nothing else; its device check
    reads `ro.product.device`, which the recovery derives as `a6l`; `/misc` and `/cache` are in both fstabs;
    `uncrypt` and its three services are in the system image; /data is ext4, so the package is made readable for the
    recovery in place. Not checkable offline: the hand-over itself and the install.
  - The laptop did not answer on the network from 22:10 on (ping and ssh, gateway fine): kits and packages are not
    copied yet (`run-rel6-transfer.sh`, `transfer-ota-rel6.sh`).
- **Camera fix on `camera-iq-abf-lsc` checked and pushed (13 Dec, 9fdd363 kernel m8 + 45d490c libcamera 0125). Not
  in an image, not run on a phone.**
  - What changed: (1) the luminance histogram is built from real luminances; the bins from 0.88 x white up and the
    brightest 1 % stay where they are, the other samples move towards black so the mean is still mean / gain
    (`a6l_lsc_stats.h`, called from `swstats_cpu.cpp`; log line `A6L_LSCSTATS` every 75 frames). (2) a read-only
    kernel control "ISP State" replaces the sysfs read; statistics are compensated only when the kernel reports the
    block on in the running stream. (3) switches read at each camera open: `persist.vendor.a6l.hwisp.lsc`,
    `.lsc.live`, `.abf.live`, `.abf.stock`, `.awblocus`. (4) the bank guard waits 200 ms and three finished frames.
    (5) NaN gain guarded. The IPA module is the one signed on 13 Dec, unchanged (e25529d2).
  - My check (`camfix-verify.sh`, from an export of the branch tip): the 11 Dec libcamera tree + patch 0125 equals
    the tree the binaries were built from; kernel host tests 216 pass and fail (12) with the frame condition taken
    out; libcamera host tests pass (dataspace 12, lsc 48, statistics 210, abf 55, white balance 28, extraction 547)
    and the statistics test fails (83 of 207) when compensating the old way; both checksum files hold;
    `out/libcamera.so` (c50077b9) is the build folder's library stripped, and the build tool would redo nothing but
    its version stamp; the signature verifies. Scan of the 3690 added lines: no private data, no table data.
  - Not verified by anyone: behaviour on the hardware; the exposure control's formulas are copied into the test, not
    linked; with a large clipped sky the clipped share reads low (0.24 for 0.30), the limit still triggers; the look
    (exposure cut by up to 0.5 EV in more scenes than before).
  - **To do before an image carries it (rel7):** stage `/home/a6l/camera-iq-20261213/out/` (libcamera.so, HAL, IPA
    module + signature) into `camera/libcamera/prebuilt/`, build the kernel module m8 (49428fd7) into the image and
    update the pin in `tools/check-rom-v2-image.sh`, stage the stock tables outside git, install m8 and the new
    library together (never the 11 Dec `out-de` library), and make the `persist.vendor.a6l.hwisp.*` switches
    settable from `adb shell` on a release build (today a vendor-internal property type: refused under Enforcing).
- **rel6 on the laptop; the spare read before the update test (14 Dec 08:30 to 08:38).** Nothing written to the phone.
  - The laptop answers again (it was off the network from 13 Dec 22:10).
  - Kits `rom-r7c-rel6-20261213` (keeps data) and `rom-r7c-rel6-revert-20261213` (back to rel5) copied and verified on
    the laptop (`run-rel6-transfer.sh`: `PERSISTENT_KIT_VERIFIED` twice, `phone_touched: false`).
  - Update packages copied to the laptop's `ota-packages` folder and verified there (`transfer-ota-rel6.sh`,
    `A6L_OTA_TRANSFER PASS`): rel6 `d1f4d45e…` (1 735 937 915 bytes, the one to install from Settings), rel5
    `74ce84f2…` (1 735 947 900 bytes, the way back by "Apply from ADB").
  - Spare, read-only (`rel5-state-1214.sh`): `24.0-20261211`, user, release-keys, Enforcing; up 61 h since the flash
    (boot reason `reboot,factory_reset`), no restart; encrypted, file-based; battery 100 %; recovery slot = diag
    (8ecb8e9e); shared storage 102 GiB free; /cache 222 MiB free; Updater installed; 0 fatal exceptions. Stay-awake
    reads 0 (it read 15 on 12 Dec; not changed by this work). The clock is still five hours behind.
  - Offline facts added (`ota-facts5.sh`, `ota-facts6.sh`): the Updater keeps the package in `/data/lineageos_updates`
    (`encryption=Require`); /data has file encryption only, no metadata encryption, so `uncrypt` can rewrite the
    package in place for the recovery; `misc` and `cache` carry the platform's block device labels; the local import
    copies the file, runs `RecoverySystem.verifyPackage` and marks it VERIFIED, with no version or date condition.
  - Written, not run: `ota-push-rel6.sh` (copy the rel6 package to the phone's Download folder and verify it there;
    needs the owner's yes) and `rel6-verify.sh` (read-only check after the install).
  - Next, each on the owner's yes: `recsw lineage` (rel5's Lineage recovery, slot hash to expect 6ad97b2a), the
    package copy, then the install from Settings by the owner with the phone face up on a table.
- **Update test prepared in part (14 Dec 09:10 to 09:35, owner's yes for the recovery write and the package copy).**
  - The spare sleeps on the laptop port (stay-awake reads 0) and joins USB for 1 to 3 s at each minute (the e-ink
    clock's wake), often with `device descriptor read/64, error -71` on the laptop. Two first attempts reached
    nothing and wrote nothing.
  - Screen kept on from the laptop without changing a setting: `input keyevent KEYCODE_WAKEUP` alone holds only 10 s
    (the lock screen's own timeout; the wake key is not user activity once awake); adding `KEYCODE_SHIFT_LEFT` held
    it 72 s (`mWakefulness=Awake` at +12 s and +24 s).
  - **Recovery slot = rel5's Lineage recovery** (09:17:56, `prep-ota-switch.sh lineage`): `RESULT mode=lineage ok
    slot=lineage sha256=6ad97b2a…` written and read back, first try, was diag; 131072 sectors written to the recovery
    partition since boot (one slot); read-only check at 09:23:55 and 09:27:52 `slot=lineage`, same hash; 0 denials
    for the switch. The diagnostic recovery is NOT in the slot until `recsw.sh diag` (owner's yes).
  - **Package copy not confirmed** (`prep-ota-push.sh`): `adb push` sent all 1 735 937 915 bytes in 36 s (45.7 MB/s)
    to `Download/` but ended with "0 files pushed" because the phone left USB at 09:29:03, the second the transfer
    ended. Cause not known (the phone's log could not be read: no shell since, the USB windows are too short). The
    file's size and hash on the phone are not verified.
  - Next: the owner wakes and unlocks the phone (or sets stay-awake); then `ota-push-look.sh` (file hash, phone log
    around 09:29:03 laptop time), a new copy if the file is short, and only then the install from Settings.
- **rel6 package on the spare, verified; cause of the 09:29 drop read (14 Dec 12:58 to 13:00).**
  - The owner unlocked the spare and set stay-awake (reads 15); the phone stays on USB.
  - The first copy left no file in `Download/`. Phone log at the drop (phone clock = laptop clock minus 5 h 03 min 50 s):
    `Going to sleep due to timeout (… activityTimeoutWM=10000 …)`, `millisSinceLastUserActivity=10001,
    lastUserActivityEvent=other`, then `Waking up from Asleep (reason=WAKE_REASON_WAKE_KEY)` one second later, in a
    cycle. So the Shift key did not count as user activity either; only the wake key re-woke the screen after each
    10 s timeout, and once the key events were delayed during the copy the phone slept and suspended. It is the rel5
    sleep-on-a-computer-port behaviour, not a new fault.
  - Second copy (`ota-push-rel6.sh`, no key events): 1 file pushed, 1 735 937 915 bytes in 49 s;
    `A6L_OTA_PUSH PASS d1f4d45e…`, hash computed on the phone. Slot re-read: `slot=lineage sha256=6ad97b2a…`.
  - Ready for the install from Settings by the owner (Updater, Local update). After it: `rel6-verify.sh` (read-only).
- **First install from Settings (rel5 -> rel6): refused by the recovery, nothing written; cause found and fixed in
  the build (14 Dec 13:00 to 14:10).**
  - What worked: the Updater's "Local update" imported the package (1.7 GB in about 2 min) and
    `RecoverySystem.verifyPackage` accepted it; "Install" ran `uncrypt` to the end (81 s; block map of 15 ranges on
    `/dev/block/by-name/userdata` in `/cache/recovery/block.map`), the bootloader message was written and the phone
    restarted into the recovery by itself (laptop: recovery on USB 13:45:37 to 13:45:47). The recovery read the
    command (`--update_package=@/cache/recovery/block.map`), mounted /cache, mapped the 15 ranges, found no health
    service (41 retries in 5 s, then "Using fake battery capacity 100") and went on.
  - What failed (`/cache/recovery/last_log`, read from a bug report: `ota-recovery-log.sh`): `W:Zip: Found duplicate
    entry home/a6l/.android-certs/releasekey.x509.pem`, `Failed to open /system/etc/security/otacerts.zip: Duplicate
    entries in archive`, `Failed to load keys`, `error: 21`, `Installation aborted.` The recovery then restarted into
    Android: still rel5 (1796995015), data intact, boot reason `recovery`, slot still the Lineage recovery (6ad97b2a).
  - Cause: `tools/release/build-release.sh` mapped the LineageOS extra recovery key (vendor/lineage,
    `PRODUCT_EXTRA_RECOVERY_KEYS`) onto the release key, so `sign_target_files_apks` wrote the release certificate
    twice, under the same name, into the recovery's `otacerts.zip`. Android's Java zip reader accepts that; the
    recovery's (libziparchive) refuses the archive. Present in every release so far (checked in the signed rel5 and
    rel6 target-files: RECOVERY 2 entries, SYSTEM 1 entry). The sign phase only checked that every entry was the
    release certificate.
  - Consequence: no Lineage recovery built so far can install any package, from Settings or by "Apply from ADB". The
    way back named before the test (sideload of the rel5 package) would not have worked.
  - Fix: `lineage_gsi_a6l.mk` empties `PRODUCT_EXTRA_RECOVERY_KEYS` for a release; the sign phase no longer maps the
    key, refuses a target-files that still names an extra recovery key, and its certificate check now wants exactly
    one entry per `otacerts.zip`. The corrected check run against the signed rel6 files fails as it must
    (`otacerts-check-test.sh`: "RECOVERY/…/otacerts.zip: 2 entries, 1 certificate(s), NOT one release entry").
    NOT YET BUILT: whether the makefile assignment really removes the inherited key shows in the next build's
    `META/misc_info.txt` (`extra_recovery_keys=`), which the sign phase now checks.
  - Also read: the Updater refuses an install whose build date is older than the running build (`InstallUtils`,
    DOWNGRADE), so the earlier note "no version or date condition" holds for the import only.
  - Plan: rel7 = rel6 + this fix, flashed by kit (needs the diagnostic recovery back in the slot, owner's yes), then
    a later build installed from Settings as the update test.
- **rel7 build not started: disk check refused (14 Dec 13:58).** C: has 35.8 GiB free (172 GiB on 13 Dec evening); the
  check wants room for 30 GiB of vhdx growth. The vhdx is unchanged at 890.3 GiB (no growth in six release builds),
  WSL has 255 GiB free inside. The fall on C: is not this project: `Desktop\solidcraft` measures 305.7 GiB (139 GiB
  on 10 Dec), the page file 29.4 GiB (8 GiB before); `Desktop\A6L` is unchanged at 39.9 GiB. Setting the check aside
  is the owner's call for each run. Nothing was built; the tree's product makefile is not yet synced (prep did not run).
- **rel7 build stopped by the C: floor, nothing built (14 Dec 14:39).** Owner's yes for the disk check on this run;
  check and prep passed (the tree's `lineage_gsi_a6l.mk` = repository), then the build phase stopped at once: C: at
  19 GiB free, below the 20 GiB floor. C: went 35.8 -> 19.4 -> 17.7 GiB free between 13:58 and 14:42 (1.6 GiB lost in
  170 s). Not this project: vhdx unchanged at 890.32 GiB, no build running; 104.8 GiB of files written under
  `Desktop\solidcraft` and 20.3 GiB under `Desktop\stairwright` in the last three hours. No release work until C: has
  room again.
- **rel7 built, signed, checked and staged; not on a phone (14 Dec 18:10 to 18:35).** C: back at 257 GiB free (owner
  freed space), so everything ran under the normal disk check; the vhdx stayed at 890.32 GiB.
  - Build 8 min. The unsigned target-files' `META/misc_info.txt` has no `extra_recovery_keys` line: the
    `PRODUCT_EXTRA_RECOVERY_KEYS :=` in the release block of `lineage_gsi_a6l.mk` does remove the inherited key.
  - Sign + update package + images 9 min. The release script's own check: recovery `otacerts.zip` 1 entry, 1
    certificate, release only; system the same.
  - Images: system 08379eb5, vendor 2a9f72de, recovery c35fa9c4, boot 903db5a0 and dtbo 69251122 unchanged. Slot hash
    the switch must report for the rel7 Lineage recovery: 03aae47d672cd485...c58900. Update package
    `lineage-24.0-20261214-UNOFFICIAL-gsi_a6l-signed.zip` d6bd67a658c31b22, build timestamp 1797268306.
  - Independent check (`rel7-image-look.sh`): PASS. Recovery `otacerts.zip` has one entry with no repeated name, and
    the same test sees two in rel6; that entry is the package's certificate. Recovery ramdisk against rel6 differs in
    `otacerts.zip`, `prop.default` and the build stamp of one module only; recovery policy rules that differ: 0. Vendor
    against rel6: the recovery image, its install script, build props and the 17 stamped kernel modules. Switch
    simulation on the image's files: 26 checks pass.
  - Kits `rel7` (system + vendor over rel5, keep-data) and `rel7-revert` (back to rel5) staged in WSL and verified on
    the laptop; they carry main's tool with the power-step fix. The rel7 update package is on the laptop, verified.
    `flash-rel7.sh` written on the laptop from the rel4 keep-data script: it first wants the diagnostic recovery in the
    slot (switch check), keeps the 4 KiB bootloader-message repair, no wipe option. Not run.
  - Spare unchanged: rel5, encrypted, slot = rel5's Lineage recovery (6ad97b2a), battery 100 %, stay-awake 15 (owner's).
  - Next, each on the owner's yes: switch writes the diagnostic recovery back; flash the rel7 kit; switch writes rel7's
    Lineage recovery; then a later build (rel8) installed from Settings is the real update test.
- **rel7 flashed on the spare, data kept (t115, 14 Dec 22:18 to 22:31, laptop time); runs; the USB stay-awake (U1) does not work yet.**
  - Owner's yes for both steps ("Yes, flash rel7").
  - Switch `diag`: diagnostic recovery written and read back on the first try (slot 8ecb8e9e, was lineage); second read-only
    check agrees; 131072 sectors written to the recovery partition; no denial for the switch's domain.
  - `start-flash-rel7.sh`: kits intact, kit role system+vendor keep-data, battery 100 %; rel5 logs saved
    (`t115-kmsg-rel5-before-rel7.txt`, `t115-logcat-rel5-before-rel7.txt`, laptop). Flash started 22:22:57.
  - In the diagnostic recovery: the 4 KiB bootloader message read `boot-recovery` (8698abf4, left by the Lineage recovery
    visit) and was rewritten to the block the kit tool accepts (8ac9baa0), as planned.
  - Kit tool: predecessor verified (rel5), boot and dtbo skipped as unchanged, system and vendor written and read back
    (vendor 2a9f72de), invariants unchanged, **`worker_exit 0`: the power-step fix 5d5f7b1 has now run on a phone**.
    `STAGE FLASH_OK`, restart 22:30:34, on USB as adb 15 s later.
  - Verified read-only on rel7 (`rel7-verify.sh`): build `24.0-20261214` release-keys, utc 1797268306, Enforcing, boot
    completed at 61 s, boot reason `reboot,ota`; /data encrypted (file-based); Download still holds the rel6 package
    (data kept); battery 99 %, charging on USB; slot = diag; no fatal exception, no tombstone, system server started once;
    stay-awake 15 and USB debugging kept. E-ink panel bring-up line OK (attempt 1), rails on/off.
  - **U1 fails on its first run on a phone.** Guard line at 90.97 s: `awake: WARN no wakeup source (/sys/power/wake_lock
    refused): the phone drops off USB when it sleeps`. Cause read from the phone: `avc: denied { dac_override }` for
    `a6l_chg_guard` (2 at that moment). The node is radio:wakelock 0660 (platform init.rc); the guard's service is
    `user root`, `group root system`, with no dac_override. `CONFIG_PM_WAKELOCKS=y` in the running kernel and
    `wakelock_use(a6l_chg_guard)` is in the policy, so only the group was missing. a6l_epdd and a6l_einklock, whose wake
    locks work, are in group wakelock.
  - Fix for the next image (rel8), NOT YET BUILT: `group root system wakelock` in `power/rom/init.a6l-power.rc`, plus a
    static test for it. Until then rel7 behaves as rel5 on a computer port: it drops off USB when it sleeps unless
    stay-awake is on (it is, owner's setting).
  - Not checked on rel7: the guard's other lines on a real unplug/replug, e-ink S1 timing during an update (the daemon's
    properties are not readable by adb on a release build), the recovery fixes (they only show in the Lineage recovery,
    which is not in the slot).
  - Other denials seen in the first 100 s (not new with rel7 as far as compared: tmpfs writes of a6l_radio_ctl 14,
    a6l_modules 10 = the kmsg_debug node; hal_wifi_default -> a wifi debug property 3).
  - `test-rom-static.sh` reports 16 failures on main before and after this change (same list): stale expectations
    (B10, B13, B14, recovery policy rule counts and others), to be brought up to date; none is from this change.
  - Next, each on the owner's yes: switch `lineage` with rel7's recovery (slot hash to expect 03aae47d); build rel8
    (rel7 + guard group fix + camera round) and install it from Settings.
- **rel7's Lineage recovery in the spare's slot (15 Dec, owner's "flash the lineage recovery").** Switch `lineage`: written
  and read back on the first try, slot 03aae47d (the expected hash, was diag); a second read-only check agrees; 131072
  sectors; no denial. From now the kit tool cannot run on the spare until `recsw.sh diag` (owner's yes).
- **rel8 built, signed, checked and staged (15 Dec 08:46 to 09:19); not on a phone.**
  - Content: rel7 + the guard's wakelock group (174190c) + the camera set + six camera switches settable from adb shell.
  - Camera branch merged into main (341ff1b, no conflict). Host tests on the merged tree: kernel 216, dataspace 12,
    lsc 48, statistics 210, abf 55, white balance 28, extraction 547, all pass; both checksum files hold.
  - Camera set staged (61a35f3): `camera/libcamera/prebuilt` now holds the 13 Dec library c50077b9, HAL 9b7df2f6, IPA
    module e25529d2 and its signature 29064a04 (verifies with `ipa-public-key.pem`; the library holds that key).
    libcamera-base and the IPA proxy stay: the 13 Dec build's base exports the same 2356 symbols and every symbol the
    new files want from it is there. Kernel module m8 (49428fd7, built against the installed kernel's objects) copied
    to `firmware/extracted/camera-iq-20261213/module/` (git-ignored); the module manifest and the stage script take it
    in place of the installed m4 build (09eabba7). Stock tables: regenerated with the merged extractor, identical to
    the 11 Dec ones; the release prep copies them into the build tree at `vendor/hisense/a6l-stock-tuning` (outside
    git). The release script refuses a release that lacks any part of the set.
  - Switches: `persist.vendor.a6l.hwisp.lsc`, `.lsc.live`, `.lsc.ae`, `.abf.live`, `.abf.stock`, `.awblocus` get a
    system-owned property type (`a6l_hwisp_switch_prop`, system_ext policy) that the shell may set; the camera HAL
    reads it. The shell may never set a vendor property type (platform neverallow). vendor_init may set it too, through
    the platform's own rule for system public properties.
  - Build 11 min under the normal disk check (C: 248 GiB free before, 240 after signing); sign, update package and
    images PASS. Images: system 8524ea32, vendor f40256e7, recovery ce8c77f2, boot 903db5a0 and dtbo 69251122 unchanged.
    Slot hash the switch would report for the rel8 Lineage recovery: 201be63e (it differs from rel7's only by policy
    and property-context files). Update package `lineage-24.0-20261215-UNOFFICIAL-gsi_a6l-signed.zip`, 1736434114
    bytes, sha256 02febe9a1bff7b03..., post-timestamp 1797320893 (rel7 = 1797268306, so the Updater accepts it).
  - Independent check `rel8-image-look.sh`: PASS, 52 checks. Among them: guard service in group wakelock; module = m8
    (rel7 carried m4); library, HAL, IPA and signature = the repository's; base library and IPA proxy = rel7's; three
    stock tables = the extracted ones; six switches labelled; the shell may set the type and the system-side policy
    grants set to nothing else; vendor policy against rel7: one new rule (camera HAL reads the type) and the
    property_type set with the new type, nothing lost; vendor files changed outside the expected set: 0; recovery
    otacerts.zip one entry; switch simulation 26 checks.
    Two lines of the first run of this check were wrong, not the image: the IPA proxy is installed in `vendor/bin`
    (the `libexec` path is a link), and the property_type attribute line is replaced, not lost.
  - Kits `rom-r7c-rel8-20261215` (over rel7, keep-data) and `rom-r7c-rel8-revert-20261215` (back to rel7) staged and
    verified on the laptop; update package on the laptop, verified; `flash-rel8.sh` / `flash-rel8-revert.sh` written
    there, not run. Written, not run: `ota-push-rel8.sh` (package into the spare's Download; owner's yes),
    `rel8-verify.sh`.
  - Spare, read-only at 09:20: rel7, battery 100 %, stay-awake 15 (owner's), slot = rel7's Lineage recovery (03aae47d),
    Download still holds the rel6 package, 99 GiB free on /data.
  - Not verified by anyone: anything of rel8 on a phone (camera set, switches, guard lock), and an install from
    Settings end to end.
  - E-ink proposal 2 (capture path, review 5.2): started in an agent on its own branch `eink-p2-capture`; no result yet.
  - Next: owner's yes to copy the rel8 package into the spare's Download, then the owner installs it from Settings
    (Updater > menu > Local update > pick the file > Install), phone face up on a table; then `rel8-verify.sh`.
- **rel8 update package on the spare (15 Dec 09:42 to 09:43, owner's yes).** `ota-push-rel8.sh`: the rel6 package of
  14 Dec removed from Download; the rel8 package copied in 49 s and verified on the phone (02febe9a1bff7b03,
  1736434114 bytes). Nothing installed, nothing restarted. Spare: rel7, battery 100 %, stay-awake 15, slot = rel7's
  Lineage recovery (03aae47d, read-only check). Next: the owner installs it from Settings, then `rel8-verify.sh`.
- **E-ink proposal 2 (review 5.2) written by an agent on branch `eink-p2-capture` (d1c9d00, pushed, 3 commits on
  174190c); NOT on main, not built, not run on a phone (15 Dec).**
  - Step A (complete): NEON luma/compose and area resize in `eink_logic.c`, the scalar code kept as reference and
    fallback, switch `--neon` / `debug.a6l.eink.neon`. One scalar defect found and fixed on the way: `area_axis_build()`
    read past a 16-entry weight array for reductions above 14 (the phone's factors 1.5 and 1.625 were never affected).
  - Step B (written, default unchanged): a 720x1440 fence-completed picture from system_server over a socket
    (`frameworks/base` patch 0011, class `A6lEinkCapture`), mirror options `--capture drm|fenced|compare`
    (`debug.a6l.eink.capture`), default `drm` = today's path. `compare` drives the panel the old way and only measures
    the new picture against it. Two transports: hardware buffer (needs a small JNI library and binder access to the
    allocator HAL) or a copy through shared memory.
  - My check: branch tip pushed; only e-ink files and the new patch are touched, no scan-out or drive file; a trial
    merge into main (66c901a) has no conflict; scan of the 2136 added lines: nothing private. Host tests from a clean
    export of the tip: 46 pass, 0 fail, 1 skip (as on main). The NEON code ran only under qemu-aarch64 (11767 checks,
    same digest as the scalar run). I did not re-run the agent's one-off checks (patch 0011 applies after 0001-0010,
    the Java classes compile against the tree's framework, the user policy links with the new rules).
  - Not executed anywhere: NEON on the phone, the system_server side, the virtual display, the fence, the
    hardware-buffer transport, the policy on a device, a soong build.
  - Findings against the review: the compositor's buffers are write-combined here too (minigbm msm backend), so the read
    is not a cached one: estimate 30-80 ms per capture, not 20-40 ms (unmeasured). Compositor scaling is bilinear, so
    thin strokes may alias: to be looked at in `compare` mode before any switch. The socket is the first core-to-vendor
    socket in the tree and needs the `socket_between_core_and_vendor_violators` attribute. Windows marked secure are
    blank on the new picture by default and visible on today's path: owner's decision.
  - Left undone: an event wake (the mirror still paces itself), landscape pictures, a Settings switch.
  - Plan: not in rel8. After the rel8 update test, merge for rel9 with the default unchanged and run the on-phone
    comparison (agent's steps: boot line, NEON on/off timings, compare mode on still screens, denials, fenced mode).
- **rel8 installed on the spare FROM SETTINGS: the first update through the Updater and the Lineage recovery that works
  end to end (t116, 15 Dec 10:01 to 10:05, laptop time).**
  - The owner imported `lineage-24.0-20261215-UNOFFICIAL-gsi_a6l-signed.zip` in the Updater and tapped Install.
  - Laptop USB log: 10:01:10 the phone leaves USB (restart), 10:01:26 it is back as the recovery (18d1:d001), 10:04:23
    it leaves again, 10:04:45 it is back as Android. About 3 min in the recovery, 3 min 35 s from restart to Android
    on USB. The recovery that installed it is rel7's (the one with one entry in otacerts.zip).
  - Verified read-only (`rel8-verify.sh`, `rel8-look2.sh`): build `24.0-20261215` release-keys, utc 1797320893,
    Enforcing, boot completed at 70 s, boot reason `reboot,ota`; /data encrypted (file-based) and kept (Download still
    holds the package; USB debugging kept; stay-awake 15 at 107 s, although one read at 70 s returned 0); no fatal
    exception, no tombstone, system server started once; battery 95 %.
  - Recovery slot: still rel7's Lineage recovery (03aae47d). rel8's switch calls it `unknown` because it only knows
    the diagnostic recovery and its own Lineage recovery (201be63e); the install did not rewrite the slot.
  - **Guard stay-awake (U1) now takes its lock:** `A6L_CHG_GUARD awake: on a computer's USB port: no system suspend
    until the cable is pulled or the computer sleeps` at 91.9 s; no dac_override denial for the guard; 0 suspend entries.
    Not yet shown: the phone staying on USB while asleep with stay-awake off.
  - **E-ink S1 seen working in the log for the first time** (the daemon's lines are in logcat on rel8): update 6
    `(streamed)`, scan-out started with 5 frames ready, 39 frames scanned, 0 underruns, shown in 647 ms, missed vblanks
    during drive 0 (5 in total since boot).
  - Camera, as far as it can be read without opening it: kernel module m8 loaded (parameters `a6l_isp_lsc`,
    `a6l_isp_np`, `a6l_isp_abf_live` present), provider and cameraserver running, 3 camera devices, three stock tables
    in the image, no denial for the camera HAL. The six switches carry the new label and the shell can read them
    (unset = the library's defaults). Not done: opening the camera, a picture, the log lines of lens shading and
    noise profile, setting a switch.
  - The 09:55 USB drops (three in 30 s) before the install are not explained; they were before the restart.
  - This meets the condition set for the main phone ("the update from Settings must work first"). Still to do on the
    spare before that: the camera by hand, a night on rel8, the stay-awake test with the setting off.
- **Camera on rel8, first use by the owner (t117, 15 Dec about 10:09 to 10:11 laptop time): the corners are no longer
  dark; the log shows the four corrections running.**
  - Owner's report: "the corners are not darker anymore". Three cameras opened in turn in the camera app (IDs 2, 1,
    0), 5 full-size captures in the log, 9 files in DCIM/Camera.
  - Lens shading: `0125 lens shading in this stream: on (kernel state 0x3f), follows the gain` in each of the three
    streams; the kernel's `A6L_ISP` lines show `lens 00000dc4`.
  - Stock noise profiles: `0123 stock ABF profiles on (switch 1, live 1, tables read, scale 100%)`, profile following
    the gain (stock regions 1 and 5 seen).
  - White-balance hold: `A6L_AWB: 0124 hold to the stock reference points on, tolerance 15 %`; 84 of 89 sampled lines
    with 0 estimates held, 5 lines with 10 to 13 held. The lines come from the camera provider's own process and the
    proxy is never mentioned, so the signed tuning module is accepted and runs in-process.
  - Exposure statistics fix: 8 `A6L_LSCSTATS` lines; bright samples kept at their luminance (up to 7218 of 62208 in
    one scene), the others scaled by 0.31 to 0.62.
  - Trouble: no denial for the camera HAL, no fatal exception, no tombstone, no restart of the provider. 12
    `Request ... not successfully completed: 2` errors, each 0.1 to 0.2 s after a stream stop (requests still in
    flight when the camera is closed or switched). The same error is in logs from before rel8 (t106 of 7 Dec: 4), so
    it is not new; cause not looked at.
  - Not judged: noise, colours and exposure by eye (the owner only reported on the corners). Not tried: setting one
    of the six switches with `adb shell setprop`.
- **Owner's side-by-side of the rel8 camera against the stock phone (15 Dec): "not bad, but not as good as stock".
  Four differences, each matched to a known gap of the 11 Dec review (`docs/review-20261211/camera-isp.md` A1).**
  - Backlit scenes (a lamp behind a face; desk to window): stock keeps both the bright and the dark part visible,
    ours first clips the window, then darkens the room. Cause: stock runs tone mapping per frame (local on main,
    global on front); ours has one fixed tone curve per session and `drcStrength: 0.0` in all three tuning files,
    because the kernel could only reload the curve at stream start. The live reload exists in the kernel
    (`a6l_isp_live_lut`, default off, never run on a phone). The exposure control meters the whole frame, with no
    weight for faces. Log of the session (t117): on the front camera up to 7218 of 62208 samples (11.6 %) at the
    white level while the owner faced the window. This is review item A4 #5, not done in the December round.
  - Focus is slower: stock refocuses at once, ours takes a few seconds. Cause: stock has phase-detection AF on the
    main sensor; ours is contrast AF on CPU statistics at 7.5 Hz (every 4th frame), a 10-step coarse sweep with 3
    settle frames per step, 2 fine steps, and about 0.8 s + a 5-sample median before a rescan starts.
  - Colours a little washed out against reality (stock is more vivid than reality; the owner does not want that
    look, only a little more than ours). Main: stock matrices with saturation 1.15. Front and wide: one matrix
    each and no black toe in the tone curve. Which of saturation, contrast or veil is the cause is not measured:
    it needs a pair of pictures of the same scene from both phones.
  - Edges less accentuated than stock. The live view gets no sharpening pass at all (`0116 light frames
    (preview): no luma detail pass`); only captured pictures do (October: 0.45 to 1.0 of stock's band power). So
    the softer live view is separate from focus. The owner does not want stock's over-sharpening.
  - Owner's preference recorded: natural rendering, not stock's embellished one; a bit more colour than today.
  - Plan (camera round 2, for rel9, on its own branch): per-frame tone through the live curve reload so backlit
    scenes keep both ends; faster focus; modest colour and contrast correction per sensor; a light sharpening
    pass on the live view. Changes to exposure, focus and tone live in the tuning module, which needs the
    owner's yes to be signed again.
- **Sharpness in the owner's comparison was judged on the live view (owner, 15 Dec).** So the difference seen is the missing preview sharpening (patch 0116: light frames get no luma detail pass), not the saved photos. Camera round 2 keeps its scope: a light detail pass on preview frames, capture strength unchanged. Saved photos against stock have not been compared by eye yet.
- **Camera round 2 written by an agent on branch `camera-iq-round2` (tip 430e7a7, three commits on 0dfac5e), checked 15 Dec. Not merged, not in an image, nothing of it has run on a phone.**
  - Content: kernel hw-ISP patch 0009 ("m9": a tone LUT written while streaming is loaded into the unused bank, one channel per lock section, bank switch under the frame guard, only when user space asks through the new "ISP Live LUT" control; review K3 and K2); libcamera core patch 0126 and IPA patch 0127 (tone curve that follows the scene, exposure rule for clipped highlights and backlit scenes, focus measure on every frame, a "look" switch, a light sharpening pass on preview frames); five exact-name policy entries.
  - Switches (`persist.vendor.a6l.hwisp.*`, read at each camera open) and defaults: `tone` 0 (off), `affast` 0 (off), `look` 0 (off), `aeclip` -1 (tuning file), `lightsharp` 100 (ON: the only change active by default).
  - My check: 32 files, all under `kernel/camera/hwisp`, `camera/libcamera/hwisp` and the one `property_contexts`; no tuning yaml, no `prebuilt/`, no `tools/release/`; privacy scan of the added lines 0 hits, no stock table data; trial merge into main: no conflict. From a clean export of the tip (`cam-r2-verify.sh`, `cam-r2-verify-ipa.sh`): the rel8 core tree + 0126 = the agent's core tree; the r13 IPA tree (the tree of the module signed on 13 Dec) + 0127 = the agent's IPA tree; kernel host tests 317 checks, 0 failed, with four must-fail variants; libcamera `run-tests.sh` exit 0, 31 PASS lines, 0 FAIL (existing: dataspace 12, lsc 48, stats-lsc 232, abf 55, awb locus 28, extract 547; new: tone 119, sim_tone 32, sim_af 64, preview-sharp 15, each with must-fail variants); both SHA256SUMS files verify. I read the kernel diff: with the control not requested the LUT path is the stream-start load only; `a6l_isp_live_lut` default goes from 0 to 2 (= on request).
  - Not checked by me: the four cross-compiled binaries the agent left in WSL (`/home/a6l/camera-r2-work/out`, hashes as reported: library cc6fb6cf, HAL 9b7df2f6 = the 13 Dec HAL, IPA module fe56b040 UNSIGNED, kernel module 42b0d210, same vermagic as rel8's) were not rebuilt; the release build makes its own.
  - What is simulation only (agent's figures): backlit room 2.9 -> 52.6 output codes, face before a lamp on the front camera 36 -> 102; refocus after a pan 1.3-1.8 s today, 0.7-1.3 s with `affast` 1-3. The room/window balance (2 EV lift, 1.3 EV cut) is a guess for the owner's eye. The focus speed-up rests on an unmeasured assumption (noise of the focus measure from frame to frame at 30 Hz); the IPA logs it (`A6L_AF_FAST noise`) so the phone decides which level is safe. Preview sharpening cost on the phone is an estimate (4-6 ms per frame).
  - Agent's findings: front and wide have `clipBoost: 3.0` (main 1.0), which alone blacks out a room with a lamp in frame (`aeclip 10` gives them main's value); front and wide have no black point, so shadows sit lifted (2 % of range at code 39), the likely cause of the flat look there; the main sensor's stock register tables may already switch on phase-detection output (0x3e20, 0x3e37, from memory, not verified), but nothing exposes it: a large separate project.
  - Needs for an image (rel9): merge, kernel module m9 and library rebuilt and staged, the changed IPA module signed again (owner's yes; root-only key), the five policy entries.
- **rel9 built, signed, checked and staged (15 Dec, owner's "Yes, build rel9"); kits and update package on the laptop; NOT on a phone.**
  - rel9 = rel8 + camera round 2 (branch `camera-iq-round2` merged, dc88dd8) + e-ink proposal 2 (branch `eink-p2-capture` merged, de176c5; fenced capture off by default, NEON conversion on).
  - Camera binaries rebuilt by me in WSL `/home/a6l/camera-iq-20261215` (`cam-r2-rebuild.sh`) with the recipes of the 11/13 Dec work, from the rel8 core tree + 0126, the r13 IPA tree + 0127 and the m8 camss sources + 0009: `libcamera.so` cc6fb6cf and the IPA module fe56b040 are byte-identical to the round 2 agent's; the HAL is rel8's (9b7df2f6); the kernel module m9 is 9f870ecc (the agent's 42b0d210 has the same srcversion and identical .text/.rodata/.data/.modinfo/__versions; only the build id differs). 0 compiler warnings.
  - IPA module signed as root in WSL (`ipa-sign-r14-root.sh`, key used in place, never copied or printed; signature 57a58200), verified as the build user with the repository's public key; a changed module and rel8's signature both fail to verify. No root-owned file left.
  - Staged: three files in `camera/libcamera/prebuilt` (library, IPA module, signature; SHA256SUMS and BUILD-INFO updated), module in the git-ignored `firmware/extracted/camera-iq-20261215/module`; release preparation, module manifest and image check pin m9 (commit d74fd73). Link check: every libcamera symbol the HAL, IPA module and IPA proxy want is provided by the new core + the staying base.
  - Tests on merged main (`rel9-merge-tests.sh`): kernel hw-ISP 317 checks, libcamera `run-tests.sh` 31 PASS lines 0 FAIL (against the trees the binaries were built from), e-ink host tests 46 pass 0 fail, release-script tests 22 pass; `test-rom-static.sh` 187 ok and the same 16 stale failures (none about camera or e-ink).
  - Build under the normal disk check (C: 233 GiB free, vhdx unchanged at 890 GiB): check, prep, build 20 min (frameworks/base patch 0011 and `liba6l_einkcap_jni` compiled for the first time in the real tree, no change needed), sign 7.5 min, ota, images.
  - Images: system 1f10c535, vendor ae0ef06a, recovery a04e9ec5, boot 903db5a0 and dtbo 69251122 unchanged; update package f553e1341b09656cbedd123b1318dbc1fc29387192da72ec292bf4566289e524 (1736368874 bytes), post-timestamp 1797338819 (rel8: 1797320893), same file name as rel8's package (same day); Lineage slot hash to expect 3aafaec0.
  - `rel9-image-look.sh`: PASS. Camera set = repository prebuilt + m9, signature verifies, library holds the public key, three stock tables; eleven switches labelled and settable by the shell; e-ink mirror carries the capture and NEON switches (now needs libnativewindow), JNI library and `A6lEinkCapture` in the system image; vendor policy against rel8: 7 new allow lines, all the e-ink mirror's (socket to system_server, fd use, binder, allocator client), 0 lost; vendor files changed = the expected set; of 18 kernel modules that differ from rel8 only `qcom-camss.ko` differs in code (the rest by build id, as in rel8); recovery: our seven rules, one-entry otacerts, same certificate as rel8; switch simulation 26 checks.
  - Laptop (verified): kits `rom-r7c-rel9-20261215` (over rel8, keeps data) and `rom-r7c-rel9-revert-20261215` (back to rel8), package `ota-packages/rel9-lineage-24.0-20261215-UNOFFICIAL-gsi_a6l-signed.zip`, `flash-rel9.sh` / `flash-rel9-revert.sh` (not run), `ota-push-rel9.sh` prepared here (not run).
  - Spare at 14:25 (read-only): rel8, battery 100 %, stay-awake 15, slot = rel7's Lineage recovery (03aae47d, the one that installed rel8), rel8 package still in Download under the same file name.
  - Not verified by anyone: everything of camera round 2 and e-ink proposal 2 on a phone. First things to read after the install: the camera opens with the new signed IPA module in-process, `A6L_HWISP: round 2 switches` line, live view not stuttering with preview sharpening; the e-ink mirror starts (new library dependency) and the rear screen works as before.
- **rel9 update package on the spare (15 Dec 16:29 to 16:30, owner's yes).** `ota-push-rel9.sh <sha256> rm-old`: the rel8 package of the same file name removed from the spare's Download, the rel9 package pushed (1736368874 bytes in 49 s) and its sha256 read back on the phone = f553e134 (`A6L_OTA_PUSH PASS`). Download now holds only `lineage-24.0-20261215-UNOFFICIAL-gsi_a6l-signed.zip` (rel9). Nothing installed, nothing restarted: the spare still runs rel8 (build utc 1797320893), battery 100 %, stay-awake still 15 (owner's setting), recovery slot unchanged = rel7's Lineage recovery (03aae47d, "unknown" to rel8's switch). While the copy ran the owner asked whether the install can be done from the laptop instead of by hand in the Updater: two ways exist, the kit flash (`flash-rel9.sh`; needs `recsw diag` first, so two writes, each the owner's yes; hands-off, leaves the diagnostic recovery in the slot, revert kit to rel8 usable) or the Updater by hand; put to the owner, not decided.
- **rel9 installed on the spare from Settings (t120, 15 Dec, owner by hand; second working update through the Updater and the Lineage recovery).** The owner chose the Updater over a kit flash from the laptop. Read-only check from the laptop at 17:03 (`rel9-verify.sh`, log saved on the laptop as `t120-rel9-logcat.txt`):
  - Build `24.0-20261215`, build utc 1797338819 (rel9), release-keys, Enforcing, boot completed, boot reason `reboot,ota`, Android back on USB at 16:39:51 laptop time. Data kept: encrypted (file), 99G free, the package still in Download, USB debugging and stay-awake 15 kept. Recovery slot unchanged (03aae47d = rel7's Lineage recovery; it has now installed rel8 and rel9).
  - Health: crash buffer empty, 0 fatal lines, 0 link errors (`CANNOT LINK`, `dlopen failed`), the only "has died" lines are the two WebView loader helpers (normal). 46 policy denials, the same kinds as before: writes to `/dev/kmsg_debug` by our scripts and daemons and the boot self-test (31), my own shell reads from these checks (12), one Wi-Fi HAL property read, two thermal sysfs reads by `a6l-modules.sh`. None from the camera service or the e-ink mirror.
  - E-ink proposal 2: `a6l_eink_mirror` runs (so its new `libnativewindow` dependency resolves), `a6l_epdd`, `a6l_dualux` run; system server logged `A6lEinkCapture: listening on @a6l_eink_fcap`; lock clock updates shown in 636 ms, streamed, 0 underruns, as on rel8. The NEON conversion and the fenced path have no log line yet (the mirror has not been used since the boot).
  - Camera round 2: `qcom_camss` loaded, three cameras listed, at enumeration the library logs `A6L_HWISP: round 2 switches: tone 0 (off), focus measure on statistics frames, preview sharpening 100%`, the stock noise profiles are read, `A6L_AE2 ... clip boost 1` (main) and `clip boost 3` (front, wide: the agent's finding seen on the phone). No signature or isolation warning for the tuning module. The camera has not been opened yet, so no frame has passed through the new code.
  - Guard stay-awake lock: not re-read (its lines go to the kernel log, which a release build does not show to adb).
  - **Finding: the clock restarts from the build time at every boot when the phone has no network.** Phone clock 14:11 against 17:04 real time (PC and laptop agree, laptop NTP-synchronised): exactly boot time + (time since boot) counted from the build time 13:46:59. The log starts at 26 Jan (the PMIC clock's raw count, no stored offset), Android then raises the clock to the build time (its lower bound), and nothing corrects it: `Active default network: none` (Wi-Fi is on but the spare has no network set up since the 11 Dec wipe, no SIM), no NTP result, no time suggestion of any origin. With a network the clock is corrected within a minute, so this hid on the bring-up images; a normal phone keeps its time across a restart with no network. The rear e-ink clock shows the wrong time meanwhile. Open: keep the wall clock across restarts (offset kept on /persist or /data and applied at boot, as stock's time service does), for a later image.
  - Next: owner opens the camera (three lenses, live view) so the new tuning module and the preview sharpening are seen on frames; then the switches one at a time from the laptop and the e-ink compare mode, each with the owner's agreement.
- **Camera used on rel9 by the owner (t121, 17 Dec about 10:09; "looks fine").** `rel9-camera-look.sh`, read-only, log saved on the laptop (`t121-rel9-camera-logcat.txt`). The main log buffer had rotated: only the last 33 s of camera lines survive (one session, the front camera `s5k3t1` at 5-002d), so the main and wide lenses are confirmed by the owner's eyes only.
  - The session ran 1423 frames at a steady 33.3 ms interval (30 fps), all on the light (live view) path, statistics lag mean 1.2 ms, max 2.7 ms, 0 uncertain states; lens shading statistics, white balance (3178 to 3250 K, 0 held) and exposure lines as on rel8.
  - The new tuning module runs in the camera service: it prints its own new line `A6L_TONE: switch 0 (off), highlight cut up to 1.3 EV ..., backlight lift up to 0.7 EV ...`, and `A6L_AE2 ... clip boost 3` for this lens. The library prints `round 2 switches: tone 0 (off), focus measure on statistics frames, preview sharpening 100%`. The per-stream `preview sharpening N/64` start line fell outside the surviving window; the `detail mode 2 ...` lines adapt with gain every 5 s as before.
  - No crash (crash buffer empty, 0 fatal), no camera denial. Known and unchanged: three `Request ... not successfully completed: 2` at stream stop, one `Error queueing buffer to native window: No such device` from the camera service at the same moment.
  - Not shown by this log: the live-view sharpening cost per frame (the owner saw no stutter), a saved photo through the new code (0 full frames in the surviving session).
  - Phone state: uptime 41.5 h on rel9 with no restart, battery 83 % on the laptop port with stay-awake still 15 (screen on for two days), clock still 2 h 53 min behind (no network).
  - For next time: clear or enlarge nothing on the phone; read the log right after each test, the buffer keeps well under a minute of camera lines once the camera runs.
- **Camera switch `tone` set to 100 on the spare (17 Dec 13:52, owner's yes).** `cam-switch.sh tone 100` from the laptop: `persist.vendor.a6l.hwisp.tone` was unset (default 0), now reads 100; the other four (`aeclip`, `affast`, `look`, `lightsharp`) stay unset = defaults. Read at the next camera open; nothing restarted. The script also starts a capture of the camera library's log lines on the laptop (`t122-camlog.txt`, pid file `camlog.pid`; mine to stop) because the phone's buffer keeps under a minute of them. To look for after the owner's test: `A6L_TONE: the kernel loads LUT changes into this stream`, `A6L_TONE frame N: LUT n with tone gain x EV`; `not loaded after 90 frames` would mean the kernel load failed. Back off with `cam-switch.sh tone 0`.
- **Backlit-scene correction (`tone 100`) tried by the owner on the spare (t122, 17 Dec 13:53 to 13:54): "I can't tell if it changed. Maybe a bit."** Capture on the laptop `t122-camlog.txt`, statistics by `tone-stats.sh`. First run of the live tone curve on the hardware.
  - Mechanics work: every stream logs `the kernel loads LUT changes into this stream`; 2 to 39 curve loads per stream, 0 `not loaded after 90 frames`, 0 uncertain statistics states, statistics lag max 3.7 ms, no new error (only the known request errors at stream stop). The owner reported no flicker.
  - The highlight part acts: the exposure cut reached its 1.3 EV cap (front camera: 37 of 40 lines in the last stream; main camera 17 of 41), tone gain up to 1.3 to 1.5 EV giving the cut back to the rest of the picture.
  - The shadow lift almost never acts: it starts only when median/mean of the picture falls below `toneBacklightRatio` 0.5. Measured in the owner's scenes: main camera 0.53 to 0.88 (never below 0.5: lift 0 in all 94 lines), front camera 0.39 to 1.21 (below 0.5 in 14 of 81 lines, lift at most 0.10 EV, exposure boost at most +0.10 EV). The simulations assumed backlit scenes far below 0.5; the real ones sit at 0.4 to 0.8. So the part meant for "the face goes dark" is close to idle, which matches the owner's verdict.
  - The switch value scales the lift (0 to 200) but not the threshold, so `tone 200` would change next to nothing. The thresholds (`toneBacklightRatio` 0.5, `toneBacklightMax` 0.7, `toneMaxGain` 1.8) are defaults inside the signed tuning module, readable from the tuning file but not from a property: retuning needs a new image. Plan for rel10: retune from these measurements (a ratio near 0.8 to 0.9 would have acted in 35 to 41 of 41 lines on the main camera) and make the three numbers settable from the laptop for tests, so further tuning needs no image per try (changes the tuning module: new signing yes).
  - `tone` left at 100 on the spare for now (no harm seen); capture still running on the laptop.
- **Camera switch `aeclip` set to 10 on the spare (17 Dec 14:41, owner's yes).** `cam-switch.sh aeclip 10`: `persist.vendor.a6l.hwisp.aeclip` was unset (-1 = the tuning file: front and wide 3.0, main 1.0), now 10 (= clip boost 1.0 on every camera); `tone` stays 100, the others unset. Capture `t122-camlog.txt` still running (1306 lines before this test). To look for: `A6L_AE2: ... clip boost 1` on the front camera (5-002d) and the wide camera. Back with `cam-switch.sh aeclip -1`.
- **Lamp fix (`aeclip 10`, with `tone 100`) tried by the owner (t122, 17 Dec about 14:42): front camera better, wide camera "a bit overexposed" on a window.** Statistics by `ae-stats.sh 1307` from the laptop capture.
  - Front camera (5-002d), bulb behind the face: "it did not get so dark". Log: clip boost 1, clipped share of the picture 4.6 % on average and up to 13.9 %. At the old boost of 3 those samples would have added 0.09 to 0.28 to the measured brightness, so the old tuning darkened this scene by about 0.5 to 1.2 EV more. The fix does what it was meant to do. Shadow lift reached 0.52 EV here (median/mean 0.60 on average).
  - Wide camera (5-0020), window, 3 photos taken (3 full frames, 552 live-view frames): clip boost 1, clipped share 1.6 % on average, 3.5 % at most, exposure cut by the tone control 1.18 EV and given back by the curve, sensor gain 4.0 at the end (a dim room). At boost 3 the same scene would have been exposed 0.2 EV lower on average (0.4 EV at most). So the switch can explain "a bit", but the wide camera was also seen with `tone 100` for the first time in this test (the 13:53 test used the main and front cameras only), and a single brightness curve renders a window it has held back as very bright and flat. One test cannot separate the two.
  - Main camera unaffected by the switch (its tuning file already has 1.0).
  - Next: A/B on the wide camera by setting `aeclip` back to -1 (wide 3.0 again, `tone` unchanged) and the owner retaking the same window photo. Outcome decides the per-camera values for the rel10 tuning files (front 1.0 either way; wide 3.0, 2.0 or 1.0). The switch is one value for all cameras, so a per-camera setting needs the tuning files (no signing needed for those).
- **Camera switch `aeclip` set back to -1 on the spare (17 Dec 14:46, owner's yes) for the wide-camera A/B.** `cam-switch.sh aeclip -1`: reads -1 (tuning file: wide and front 3.0, main 1.0); `tone` stays 100. Capture at 2261 lines before the retake; read from line 2262 (`ae-stats.sh 2262`). To compare with the 14:42 wide session: clipped share, exposure and gain at the end, cut taken.
- **Wide-camera A/B and the owner's photos (t123, 17 Dec about 14:47; "still overexposed, see the pictures taken").** The owner asked me to look at the pictures: the nine test photos of today (3 wide at `aeclip 10`, 3 main, 3 wide at `aeclip -1`; `tone 100` throughout) were copied to the laptop and measured (`photos-look.sh`); small copies viewed on the PC. They stay outside git.
  - `aeclip` is not the cause on the wide camera: log (`ae-stats.sh 2262`) and photos are the same at boost 3 and boost 1 (raw mean 0.111 both times, cut taken 1.18 and 1.21 EV; photo luminance mean 165, 165, 151 against 167, 161, 141). While the tone control is cutting, its cut dominates the clip term.
  - What the wide photos show: not clipping (1 to 4 % of the pixels at 250 or above) but the whole picture too bright and veiled: luminance mean 141 to 167 and median 144 to 176 of 255, darkest 5 % at 48 to 74 (no black anywhere), mean saturation 0.17 to 0.22. A wide photo without any window (desk and wall) has the same milky look, so it is the wide camera's base rendering, made worse by the tone gain (1.2 EV of gain also multiplies the unremoved dark floor).
  - Main camera, same window, same switches: luminance mean 126 to 140, darkest 5 % at 25 to 63, saturation 0.30 to 0.40; room and outside both visible with normal contrast. The backlit-scene correction gives a good window picture there.
  - Cause in the tuning files: wide (`hi846`) and front (`s5k3t1`) still have gamma 3.2, contrast 1.3 and `blackPoint 0.0` (README section C: a level of 2 % of the range is shown at code 39; main with its black point: about 8). The `look` switch adds a black point for those two cameras at any value above 0; the too-bright midtones need the tuning files themselves.
  - Decisions for rel10 from today's tests: front camera `clipBoost` 1.0 (owner confirmed: face no longer dark before a bulb); wide stays at 3.0 (no difference seen); wide and front base rendering to be brought near the main camera's (black point, gamma), values to be chosen on the phone.
  - **Owner's request (17 Dec): temporary settings on the phone so they can change the test switches themselves.** Plan for rel10: a test screen under Settings listing the camera switches and tuning numbers (and the e-ink capture mode), and camera "round 3": tuning numbers readable from properties (tone trigger, lift, cut; gamma, black point, contrast, saturation), so values are chosen by eye on the phone and then written into the tuning files. The tuning module changes: new signing yes needed. Two agents started on branches `lab-test-settings` and `camera-iq-round3`; I check their work before it is merged.
  - Switch state on the spare now: `tone` 100, `aeclip` -1 (so the front camera darkens again for a bulb until it is set back to 10), others default.
- **Camera switches `look` 100 and `aeclip` 10 set on the spare (17 Dec, owner's yes).** State now: `tone` 100, `aeclip` 10, `look` 100, `affast` and `lightsharp` default. Capture at 3039 lines before the test; read from line 3040. To look for: `A6L_LOOK: switch 100: contrast ...` and the black point it gives the wide (5-0020) and front (5-002d) cameras; compare the wide photos' darkest 5 % and mean luminance with the 14:42 and 14:47 ones (48 to 74, 141 to 167).
- **Black-point switch (`look 100`, with `tone 100` and `aeclip 10`) tried by the owner on the wide camera (t123, 17 Dec about 15:10): "Better".** Three new wide photos copied and measured as before (the owner was told and did not object), capture read from line 3040.
  - Log: `A6L_LOOK: switch 100: contrast 1.3 -> 1.33, saturation 1 -> 1.05, blackPoint 0 -> 0.003` on the wide camera; on the main camera `contrast 1.125 -> 1.155, saturation 1.15 -> 1.2075, blackPoint 0.012 -> 0.012`. No new error.
  - Photos, wide, against the six earlier ones: darkest 5 % at 26 to 48 (was 48 to 74), pixels at 16 or below 0.8 to 3.0 % (was 0.1 to 0.2 %), mean saturation 0.19 to 0.31 (was 0.17 to 0.22; the desk scene 0.31 against 0.22), mean luminance 145 to 164 (was 141 to 167: unchanged, as expected). By eye: the monitor, keyboard and laptop are black where they were grey, the brick wall and the armchair have colour, the outside through the window is less milky; the picture as a whole is still bright (white wall near the top of the range).
  - So a black point of only 0.003 already removes most of the veil on the wide camera; the main camera's is 0.012. The remaining excess brightness is the gamma 3.2 of the wide and front tuning files. Both become adjustable on the phone in rel10 (`black`, `gamma`).
  - Switch state on the spare: `tone` 100, `aeclip` 10, `look` 100; `affast` (faster focus) is the one switch not tried yet.
