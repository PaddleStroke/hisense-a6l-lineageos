# Front touch misses touch-downs while USB is plugged in (16 Oct 2026)

**Current integration, 16 October:** the reviewed candidate is built, ABI-checked
and packaged for later testing, but has not been installed. One review correction
keeps failed read-back marked unverified; host tests now pass 80/80. The current
installed-kernel candidate module is **a5cf9191** (the original 6c9fcebb below is
historical). The ready vendor-only image is **4ddfbd57**. See
[the integration report](../../../../docs/touch-charger-integration-20261016.md)
for full hashes, kits, test plan and the stock switching-frequency findings.

The original Claude investigation and original build results follow. They do
not establish that this firmware implements 0x8b or that USB noise is the cause.
No phone action was performed during the subsequent review/build.

## Summary

| | |
|---|---|
| **Symptom** (owner, 16 Oct) | With USB plugged in (laptop port, SDP 5 V) the front FT8719 misses most touch-downs: getevent showed 10 `BTN_TOUCH DOWN` in a minute of heavy use, many contacts 8-18 ms long. Unplugged it works. The driver counters show no I2C error, abnormal frame or reset: the controller simply raises no interrupt (charger common-mode noise). |
| **Stock A6L** | The stock kernel driver **never writes the FocalTech charger-mode register** (0x8b): no write of 0x8b anywhere, no power_supply notifier, and the charger plug-in path does not call it. The stock DT sets `focaltech,support-usb-check`, but the driver only parses it (into pdata+0x84) and never reads it. Userspace only drives gesture/tpenable/glove/hall. §1. |
| **Reference** | FocalTech's own driver (`focaltech_touch`): `FTS_REG_CHARGER_MODE_EN` = **0x8B**, 1 = charger present, 0 = absent, set by `fts_ex_mode_switch(MODE_CHARGER, …)` and re-applied after a controller reset (`fts_ex_mode_recovery()`). §1.4. |
| **Fix** | `0001` (on top of the deployed `a6l-edt-ft5x06-ft8719-tddi.patch`): a power_supply notifier follows the external supplies. Any non-battery, non-device-scope supply that is `online` counts; on the A6L that is `pm660-charger`. The driver writes 0x8b on a change, with one log line (`A6L_TOUCH charger mode 1/0`). It writes it again 200 ms after every LCD power-on and every 0xff (restart) frame, and at probe. Every write is read back and retried. Unplug is confirmed after 1 s. `a6l_charger=0` turns it off for A/B. FT8719 only. |
| **Builds** | **`module/edt-ft5x06.ko` = 6c9fcebb**, for the **installed** kernel (boot ed338859, Image 884deae2). `module/r5/edt-ft5x06.ko` = 99dc11f7, for the r5 kernel of the WSL ROM-tree prebuilt. Both unmodified rebuilds are byte-identical to the module they replace. ABI passed: 97/97 import CRCs match. §3. |
| **Not proven** | That this FT8719 firmware implements 0x8b, and that charger mode is enough against this noise (stock never used it). The phone A/B test decides (§5). |

## 1. Evidence

### 1.1 What the stock driver writes (stock kernel disassembly, `evidence/01-…`)

The stock front-touch driver is Hisense's `ft5x06_ts` / `ft8xxx` (`compatible = "focaltech,ft8xxx"`, `ft8719_*`
firmware-upgrade functions). Below is every `ft5x0x_write_reg(client, reg = w1, value = w2)` outside the factory and
firmware-upgrade paths:

| Function | Register | Value | Meaning (FocalTech names) |
|---|---|---|---|
| `ft5x06_ts_suspend`, `ft8xxx_ts_suspend_for_lcd_async_use` | 0xD0 | 1 | gesture enable |
| same | 0xA5 | 3 | power mode = hibernate |
| `ft5x06_ts_resume_force` | 0xD0 / 0xC0 / 0xC1 | 0 / 1 / 1 | gesture off; glove and cover re-applied after resume |
| `set_glove_switch`, `set_hall_switch` | 0xC0, 0xC1 | var | glove, cover (hall) |

`#0x8b` does not appear even once as an immediate in either stock FocalTech driver (`ft8xxx` and the older `ft5x06`).

### 1.2 `focaltech,support-usb-check` is dead in stock (`evidence/02-…`)

The stock A6L DT (both DTBs appended to the stock kernel; the DTBO has no touch node) contains
`focaltech,support-usb-check;`.

- `ft5x06_parse_dt` reads it with `of_find_property` and stores the result at `strb w0, [x20, #0x84]` (pdata+0x84).
- The property-name offsets advance exactly like the string table: fw-auto-cal, fw-vkey-support, ignore-id-check,
  support-usb-check, need-poweroff.
- No other instruction in either driver accesses pdata+0x84. The only other `#0x84` hits are stack slots (`[x29, …]`)
  in the firmware-upgrade code.

### 1.3 No charger hook anywhere in stock (`evidence/03-…`, `04-…`)

- `power_supply_reg_notifier` has 11 callers in the stock kernel: bcl, fg_gen3, qcom_batt, step_chg, qnovo, flash LED,
  smblib, tadc, usbpd, water_detect, wcd_mbhc. **None is touch.**
- The stock ft8xxx driver makes no power_supply, extcon or USB call.
- `smblib_usb_plugin_locked` (stock charger plug-in) calls only charger internals: votes, DPDM, extcon, power_supply,
  and `smblib_set_opt_freq_buck`.
- Stock userspace only chowns and writes `/sys/ctp*/ctp_func/{gesture,tpenable,glove,hall,irqawake}`
  (init.bsp.rc, services.vdex, HmctCoreService, PowerManagerAssist). There is no charger node. Raw `/dev/ft_rw_iic_drv`
  is opened only by the factory rc (FT_Terminal_Test).

**Conclusion: the stock A6L does not use FocalTech charger mode.** Stock evidence for 0x8b on this device does not exist,
so register and values come from the FocalTech reference driver (§1.4).

**Side finding (not acted on).** At every plug-in, stock re-programs the PMIC charger buck switching frequency
(`smblib_set_opt_freq_buck`). It takes the value from the smb2 driver's frequency table; the stock DT has no charger
`switch-freq` property (the only `qcom,switch-freq-khz` there belongs to the WLED). The mainline `qcom_smbx` we run has
no buck-frequency code, so it keeps the PMIC default. That changes the noise spectrum the TDDI sees, and it may
be why stock touch coped without charger mode. If 0x8b does not help, this is the next lead; it is out of scope here.

Earlier workspace notes (`docs/`, `research/`, `docs/archive/`) have no charger-mode or 0x8b touch notes. The FT8719
appears only in bring-up, touch-preparation and wake-touch notes.

### 1.4 FocalTech reference

- `focaltech_common.h` / `focaltech_core.h` of FocalTech's `focaltech_touch` driver (as carried in vendor kernels):
  `#define FTS_REG_CHARGER_MODE_EN 0x8B`, next to `FTS_REG_GLOVE_MODE_EN 0xC0` and `FTS_REG_COVER_MODE_EN 0xC1`.
  These are the same 0xC0 and 0xC1 that the stock A6L driver writes for glove and hall, so the register map matches
  this controller family. Copies:
  - [Nest kernel focaltech_common.h](https://nest-open-source.googlesource.com/manifest_repos/kernel/+/4f18c0c0649c21299b096883d4328736d60f04cc/drivers/input/touchscreen/focaltech_touch/focaltech_common.h)
  - [Orange Pi 5 focaltech_common.h](https://cgit.radix-linux.su/orangepi/linux-orangepi-5.10.y.git/trunk/drivers/input/touchscreen/focaltech_touch/focaltech_common.h)
- `focaltech_ex_mode.c`: the charger mode is `fts_ex_mode_switch(MODE_CHARGER, enable)`, which writes 1/0 to 0x8B. Its
  sysfs show reads 0x8B back, so the register is readable. Copy:
  [Orange Pi 5 focaltech_ex_mode.c](https://cgit.radix-linux.su/orangepi/linux-orangepi-5.10.y.git/trunk/drivers/input/touchscreen/focaltech_touch/focaltech_ex_mode.c).
- Re-apply after a reset (`fts_ex_mode_recovery()` from the reset/resume and the "0xff, need recovery" path) and the
  200 ms post-reset wait (`fts_reset_proc(200)`) are taken from that same driver family. **Caveat:** the fetch of the
  full file bodies failed (HTTP 403/502), so these two points are from knowledge of the driver and were not re-read
  verbatim.

## 2. The change (`0001-edt-ft5x06-a6l-ft8719-charger-mode-follows-external-power.patch`)

The patch is +168/-2 lines in `drivers/input/touchscreen/edt-ft5x06.c`. It is incremental on top of
`device/hisense/a6l/kernel/a6l-edt-ft5x06-ft8719-tddi.patch`; `cumulative/` has base→new in one step for reference.
All of it lives in the A6L block and runs only for `focaltech,ft8719` with `a6l_tddi=1`; the rear `edt,edt-ft5406` is
unchanged.

| Part | What |
|---|---|
| Presence | `power_supply_for_each_psy()`: charger = any supply that is not `POWER_SUPPLY_TYPE_BATTERY`, not `SCOPE_DEVICE`, and has `online > 0`. On the A6L that means `pm660-charger` (qcom_smbx, type USB; online = USBIN valid). It is name-agnostic, so it also works for DCP, CDP and QC and if the charger driver is renamed. With no external supply registered (charger group not loaded) it gives 0, exactly today's behaviour. `power_supply_is_system_supplied()` was not used: it reports 1 when no supply exists, and its SCOPE query bypasses the property check (`qcom_smbx` would log "invalid property" on every call). |
| Events | `power_supply_reg_notifier()`. The callback only queues `a6l_chg_work`, and ignores BATTERY supplies (fuel-gauge updates are frequent). `qcom_smbx` calls `power_supply_changed()` at plug-in/out, at the APSD result (+1.5 s) and at ICL changes. Registration also signals (deferred register work). |
| Write | `a6l_chg_work` runs under `a6l_lock`, the same lock as the ISR and follower callbacks. It does no I2C while the LCD is off (the touch half is down). It writes 0x8b = want, reads it back, and retries every 50 ms, 6 tries at most. On a failed write it logs and waits for the next LCD on or change. On a write that succeeds but reads back wrong it logs `0x8b reads back 0x..` and stops at the retry limit, while keeping `chg_applied` unverified. |
| Re-apply | `panel_prepared` (every LCD power-on: the panel driver resets the TDDI) and the 0xff restart frame both mark 0x8b as lost and write 1 again after `A6L_CHG_APPLY_MS` = 200 ms, the vendor post-reset wait. `panel_unpreparing` marks it lost. Probe evaluates once, which also logs the initial state. |
| Debounce | Online 0 must last `a6l_chg_off_ms` (1000) before 0 is written. pm660-charger reports online=0 for a moment during USB host enumeration (docs/rom-r6d-20260930.md, chg-guard Q7). Plug-in applies at once. |
| Log | One line per state change: `A6L_TOUCH charger mode 1`, or `0`. A change seen with the LCD off adds `(LCD off: written after the next LCD on)`; with the parameter off it adds `(a6l_charger=0: not written)`. Re-applies at LCD on are silent; they are counted in `a6l_stats`. |
| Stats | `a6l_stats` gets `chg=<-1/0/1> chg_applied=<0/1> chg_writes=N chg_errors=N` at the end of the line; the existing fields are unchanged. |
| Params | `a6l_charger` (bool, default 1, 0644; takes effect at the next LCD on or change). `a6l_chg_off_ms` (uint, default 1000, 0644). |
| Teardown | Unregisters the notifier first, then cancels the work (`cancel_delayed_work_sync`). A late run returns early (`a6l_dying`). |

Behaviour of the existing A6L code (follower, settle, replay, kick, frame checks, point report check, stats fields,
`lcd on` line) is unchanged.

## 3. Build and ABI

**The installed phone does not run the r5 kernel.** It runs boot `ed338859` = Image `884deae2`
(`CONFIG_ANON_VMA_NAME=y`, docs/handoff-20261005-claude.md). That kernel changed 8326 export CRCs, and all 135 vendor
modules were rebuilt for it (`idn-native-trace-20261014.md`).

The installed vendor `00e7eb2c` ships `edt-ft5x06.ko` **3614169a**, checked by a read-only mount of the 16 Oct kit's
`vendor.erofs`. It has the same source as the WSL ROM-tree prebuilt a0b67751 (srcversion `CF7DFDD3A63AF8E8772F448`)
but different CRCs. So there are two builds:

| Build | For | Recipe | Baseline check | Result |
|---|---|---|---|---|
| `build-installed.sh` → `module/edt-ft5x06.ko` | installed boot ed338859 / vendor 00e7eb2c | VMA receipt group "touch": `make -C pm-debug-kernel-20261004/source O=/home/a6l/idn-vma-20261014/out M=custom/touch modules`, clang r584948, LLVM=1, LOCALVERSION=+, strip-debug; overlays on idn-vma and the source tree | rebuild of the installed source = **3614169a byte-identical** | **6c9fcebb**…258c, 75568 B |
| `build.sh` → `module/r5/edt-ft5x06.ko` | r5 kernel (`out-a6l-rom-r5`), i.e. the WSL ROM-tree prebuilt | wake-touch recipe: r5 tree + recorded tddi patch, then 0001; overlay on /home/a6l/kernel | rebuild = **a0b67751 byte-identical** to `rom/prebuilt/vendor/lib/modules/edt-ft5x06.ko` (srcversion CF7DFDD3) | **99dc11f7**…8ebc, 75616 B |

- **Both builds:**
  - one object, 0 warnings, also at `W=1`;
  - same source, srcversion `71231B5237F26FAC6FBE96C`;
  - only `edt-ft5x06.c` was written in the overlays.
- **ABI** (`tools/verify-module.py` → `module/abi-check.json`, passed for both):
  - vermagic `7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64` and the empty depends are the same as the
    module each build replaces.
  - Installed build: 97/97 import CRCs match `vmlinux.symvers` a7029848 of Image 884deae2 and idn-vma
    `Module.symvers`.
  - r5 build: 97/97 match `out-a6l-rom-r5/Module.symvers` and the earlier running Image 1bb823c8 `vmlinux.symvers`
    (83d17fed).
  - New imports (4, all vmlinux `EXPORT_SYMBOL_GPL`): `power_supply_for_each_psy`, `power_supply_get_property`,
    `power_supply_reg_notifier`, `power_supply_unreg_notifier`.
  - Every CRC the module already imported is unchanged. No exports, not signed.
- **Do not swap the two builds.** insmod refuses a CRC mismatch, and the helper then reverts.
- **The WSL ROM-tree prebuilt a0b67751 is itself r5-ABI.** A vendor rebuilt from that tree as it is would not match
  boot ed338859; this is pre-existing and not changed here.

Rebuild everything: `wsl -u root -e bash .../touch-charger-20261016/build-installed.sh`, then `build.sh`, then
`python3 -I tools/verify-module.py`. `tools/make-patches.sh` regenerates the patches from `src/`.

### Logic test

`tests/run-tests.sh` (gcc + ASan/UBSan) compiles the real source text against `mock_kernel.h`: **75/75 checks**. That is
the 31 wake-touch checks, unchanged, plus 44 new ones (`tests/run-tests.log`):

- probe unplugged and plugged; plug-in with the LCD on;
- not written before 200 ms after an LCD on, re-applied after it;
- no I2C with the LCD off, and a charger change during LCD off is applied at the next on;
- 0xff restart frame;
- 300 ms online=0 glitch ignored, unplug applied after 1 s;
- battery, device-scope and other events ignored; no charger driver → 0;
- `a6l_charger=0` never writes;
- write errors retried and bounded, unreadable 0x8b bounded;
- teardown.

## 4. How it can ship

- **Installed user build** (release keys, enforcing): no root, so no live module swap. It can only ship through a
  **vendor rebuild**:
  - `module/edt-ft5x06.ko` (6c9fcebb) replaces `/vendor/lib/modules/edt-ft5x06.ko` in the vendor that pairs with boot
    ed338859 (the 00e7eb2c lineage);
  - this is a hash-only, keep-data vendor install, like the earlier kits;
  - `a6l-modules.sh` needs no change, since the default is on.
- **Userdebug ROM:** the live swap from wake-touch-20261011 works; `phone/tc.sh` is that `wt.sh` adapted. It accepts
  either build and refuses anything else; pick the build that matches the running kernel, and a wrong pick fails at
  insmod and reverts.

  ```sh
  adb root; adb shell mkdir -p /data/local/tmp/tc
  adb push firmware/extracted/touch-charger-20261016/module/edt-ft5x06.ko /data/local/tmp/tc/   # or module/r5/
  adb push firmware/extracted/touch-charger-20261016/phone/tc.sh /data/local/tmp/tc/
  adb shell sh /data/local/tmp/tc/tc.sh install            # LCD on; short wakelock, removed by the script
  adb shell sh /data/local/tmp/tc/tc.sh status             # params, a6l_stats (chg=...), power_supply online
  ```

  Revert: `tc.sh revert` (LCD on), or reboot. The ROM module is untouched.
- **Workspace record after a good test:** `git apply 0002-…` adds `device/hisense/a6l/kernel/a6l-edt-ft5x06-ft8719-charger-mode.patch`,
  which is applied after the tddi patch.

## 5. Test plan (about 15 min, USB on the laptop port)

1. Expected kmsg after install with USB plugged in: `A6L_TOUCH charger mode 1`. `a6l_stats` should show `chg=1
   chg_applied=1 chg_writes>=1 chg_errors=0`.
   - `0x8b reads back 0x..` means the firmware ignores the register; report it.
   - `write failed` means I2C trouble; also report it.
2. **A/B with USB plugged in, same gestures** (taps and swipes for 1 min each). Count downs with
   `adb shell getevent -lt <front event node> | grep -c "BTN_TOUCH *DOWN"`, as on 16 Oct.
   - **A** `a6l_charger=1`.
   - **B** `echo 0 > /sys/module/edt_ft5x06/parameters/a6l_charger`, then screen off/on: the reset clears 0x8b.
   - Then back to 1 and screen off/on.
   - **Pass:** A gives roughly one DOWN per tap, as unplugged; B reproduces the 16 Oct failure.
3. Screen off/on 5× while plugged in. Each LCD on should increase `chg_writes` by 1 within ~0.3 s, and touch should stay
   good right after the wake.
4. Unplug: `A6L_TOUCH charger mode 0` about 1 s later, and touch stays normal. Re-plug: `charger mode 1`.
5. Wall charger (DCP/QC 9 V), if available: same as step 2 A. Expect `charger mode 1`.
6. Unchanged: rear touch, e-ink forwarding, and the wake-touch behaviour (first swipe after wake).

**If A fails like B:** the firmware does not help by itself. Next, in order:

- the charger buck frequency, as stock programs it (§1.3);
- a FocalTech threshold / frequency-hopping register, which needs the FT8719 register map.

## 6. Uncertainties

- **Firmware support.** Stock never writes 0x8b, so it is not proven that this FT8719 firmware acts on it. The readback
  shows whether the register exists; the A/B shows whether it helps.
- **Timing.** The first write comes 200 ms after `panel_prepared`. If the touch firmware resets later than that, the
  write could be lost without the readback noticing. A screen-on with chg_writes+1 followed by bad touch would point
  here.
- **Online semantics.** `qcom_smbx` online = USBIN in use and valid. When chg-guard suspends the input (hot/cold/OV/warm
  hold), online can read 0 with the cable still in, and charger mode then goes to 0 after 1 s. The common-mode noise may
  remain in that case. This is rare; confirm or widen the presence test if it matters.
- **Charger driver loading.** Charger mode follows the charger only when the charger group is loaded
  (`persist.vendor.a6l.charger=1`, the rom.mk default). Without it there is no external supply, so the value is 0 (as
  today).
- **Reference citations.** The 0x8B define and the charger switch are confirmed in public copies. The recovery and 200 ms
  details are from the same driver family, not re-read verbatim (§1.4).

## Files

| File | What |
|---|---|
| `0001-edt-ft5x06-a6l-ft8719-charger-mode-follows-external-power.patch` | kernel patch, kernel-record format (`From:`/`Subject:` + unified diff), r5 tree `patch -p1` after the tddi patch |
| `0002-device-a6l-kernel-add-the-edt-ft5x06-ft8719-charger-mode-patch.patch` | bookkeeping: adds 0001 as `device/hisense/a6l/kernel/a6l-edt-ft5x06-ft8719-charger-mode.patch` (`git apply`) |
| `cumulative/edt-ft5x06-a6l-cumulative.patch` | canonical r5 source → new source (tddi + charger), reference only |
| `module/edt-ft5x06.ko` | **for the installed kernel** (boot ed338859), sha256 6c9fcebb…258c |
| `module/r5/edt-ft5x06.ko` | for the r5 kernel (WSL ROM-tree prebuilt ABI), sha256 99dc11f7…8ebc |
| `module/abi-check.json`, `module/installed-*.log`, `module/r5/*.log` | ABI report, build logs |
| `src/edt-ft5x06.c{,.wake-touch,.base}` | new source / deployed source (= base + tddi patch, checked) / canonical r5 |
| `build-installed.sh`, `build.sh`, `tools/verify-module.py`, `tools/make-patches.sh` | builds (WSL root), ABI check, patch generation |
| `tests/` | host logic test (`run-tests.sh`, `a6l_logic_test.c`, `mock_kernel.h`, `run-tests.log`) |
| `evidence/`, `tools/stock-evidence.sh`, `tools/stock-reg-writes.py` | stock evidence and how it was extracted (inputs in `/home/a6l/touch-charger-20261016/stock`, hashes in `evidence/00-inputs.sha256`) |
| `phone/tc.sh` | userdebug live swap / capture helper (wake-touch `wt.sh` + both build hashes, charger params, supply status) |
