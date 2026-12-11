# Wi-Fi round 13e: "Failed to setup iface in nl80211=wlan0" (8 Oct 2026)

## T1 bisect from the round-19 trace (`t1-fix-dmesg.txt`, lines 14349+): the TXBF reset after VDEV_DOWN

Cause 1 (the deauth race) is refuted: the mgmt tx completion arrived at 2056.698860, before the peer delete.

Every WMI command in order. `tx` = the `snoc tx item` that actually put it on CE pipe 0. `credit` = the
`snoc rx ce pipe 2 len 16` HTC credit report that follows. On this firmware every command waits for the previous
credit (1 credit in flight).

| t | WMI | sent | firmware returned credit |
|---|---|---|---|
| .659783 | set psmode (PS off) | .659809 | .675489 |
| .693778 | peer flush | .693857 | .696128 |
| .694085 | mgmt tx (deauth, by ref) | .696343 | .698812, completion .698860 |
| .700896 | vdev install key (clear) | .700924 | .703206 (+ INSTALL_KEY_COMPLETE) |
| .701000 | peer delete | .703263 | peer delete response .705798, credit .705775 |
| .706048 | vdev param 44 ENABLE_RTSCTS 0x11 | .706058 | .707741 |
| .706070 | vdev param 26 (cts protection) 0 | .707924 | .709882 |
| .707950 | vdev param 7 SLOT_TIME 1 | .710483 | .712094 |
| .710516 | vdev param 8 PREAMBLE 1 | .712686 | .714383 |
| .712750 | **VDEV_DOWN** (`ath10k_bss_disassoc`) | .716691 | **.720479** |
| .716810 | **vdev param 45 TXBF = 0** (`ath10k_mac_vif_recalc_txbf`, after VDEV_DOWN) | **.720680** | **never** |
| .720725 | pdev param 3 TXPOWER_LIMIT2G 0x26 (`ath10k_mac_txpower_recalc`) | **never sent** (no credit) | n/a |
| .960841 | `fatal error received ... WLAN RT:f19c:PC=b00c9a48` | | |

**Reading the trace:**
- The firmware accepted everything up to and including VDEV_DOWN: its credit came back after 3.8 ms.
- It **never returned the credit for the TXBF vdev param** sent 0.2 ms later, and died 240 ms after that.
- The txpower command was never transmitted, so it is not the trigger. In round 15 the "wmi command 16387 timeout" is the
  same blocked txpower command.
- So the prime suspect is **`WMI_VDEV_PARAM_TXBF` (value 0) on a vdev that was just taken down**. That is, HL1.0 still
  touches the deleted BSS/peer beamforming state.
- The other reading is that VDEV_DOWN itself faults asynchronously, after it had already freed the HTC buffer. The A/B
  below separates the two.
- The ERP params (44/26/7/8) all got their credits, so they are unlikely triggers. They are still a switch below.
- The RT code differs every time (206b, 106e, f19c) while the PC is fixed. That fits a fatal-assert routine whose second
  field is a line/sequence id.

**Would a 2.4 GHz AP help?** Only for ruling out DFS/5 GHz. The TXBF reset is sent whenever the firmware advertises VHT
beamforming (`ar->vht_cap_info`), whatever the band, so a 2.4 GHz disconnect probably still crashes with
`disassoc_quirks=0`. Run it as a cheap extra (quirks 0, then 1) once the main A/B is done.

### Candidate: `ath10k-disassoc/ath10k_core.ko` (patch `0005-ath10k-wcn3990-disassoc-quirks.patch`, supersedes 0004)

New runtime parameter `ath10k_core.disassoc_quirks` (0644), **default 1**:

| bit | effect |
|---|---|
| 1 | do not send the TXBF reset on disassoc. Safe: `ath10k_bss_assoc()` recalculates TXBF from the new AP's VHT caps on every association |
| 2 | send the TXBF reset **before** VDEV_DOWN instead (only when bit 1 is clear) |
| 4 | skip the txpower recalc on disassoc. It is redone on the next BSS_CHANGED_TXPOWER / association |
| 8 | skip the ERP vdev params (44/26/7/8) in the bss_info_changed call that disassociates |

- `0` = upstream.
- `mgmt_flush_ms` from 0004 stays available, but **defaults to 0** now that cause 1 is refuted.
- MAC debug lines: `mac vdev 0 disassoc quirks 0x..` and `skip ERP params on disassoc`.

Build and checks:
- Built like 0004 (r5 clang/env, `M=` copy of `drivers/net/wireless/ath`, against `out-a6l-rom-r5`).
- vermagic `7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64`.
- **Export CRCs identical**, so it runs with the **shipped `ath10k_snoc.ko`**.
- Imports identical, plus `flush_work` 0x2f2c95c4, `usleep_range_state` 0xc3055d20 and `radix_tree_tagged` 0xa925b8e4,
  all matching vmlinux in `Module.symvers`.
- Stripped. sha256 `a956fd437869671f0af705c618737a4ddcf5d055e3791e6ec1246125a8521cb3`.

### A/B (swap as before; `echo 0x700132 > /sys/module/ath10k_core/parameters/debug_mask`; associated, then `cmd wifi set-wifi-enabled disabled`)

```sh
P=/sys/module/ath10k_core/parameters/disassoc_quirks
echo 1 > $P   # A: no TXBF reset.     PASS = trace ends "... vdev down", (pdev set param 3 sent + credited), no "fatal"
echo 2 > $P   # B: TXBF before DOWN.  crash on param 45 here too => TXBF itself is poison after peer delete
echo 5 > $P   # C: no TXBF, no txpower: if A still crashed right after "vdev down" => VDEV_DOWN itself (next: vdev stop before down)
echo 0 > $P   # control: crash expected (as round 19)
dmesg | grep -nE "disassoc quirks|vdev down|set param|pdev set param|fatal error|firmware crashed" | tail -20
```

- After each Wi-Fi off, re-enable Wi-Fi and wait for it to associate before the next case. If the modem crashed, wait for
  `remote processor ... is now up` first.
- **If A passes:** ship this `ath10k_core.ko` (default 1) and add 0005 to the r5 series instead of 0004.
- **If only C passes, or nothing passes:** the next build would reorder the STA teardown to VDEV_STOP before VDEV_DOWN, as
  the downstream driver does. That is a bigger change, so I would not do it blind.

## T1 root cause: the WLAN PD crashes on teardown (round 16)

**Facts:**
- T1: a runtime Wi-Fi off while associated crashes the firmware:
  `EX:wlan_process:1:WLAN RT:106e:PC=b00c9a48`.
- Round 15, during suspend, crashed at the **same PC** (b00c9a48) with RT code 206b. So it is one firmware bug, hit by
  the teardown sequence whether or not the system is suspending.

**Where in the teardown it happens.** Round 15 timestamps, read against `drivers/net/wireless/ath/ath10k/mac.c`:

1. 9328.21: mac80211 logs "deauthenticating". The deauth is handed to ath10k as WMI **mgmt-tx-by-reference**
   (`ath10k_mac_op_tx` → `wmi_mgmt_tx_queue` → `ath10k_mgmt_over_wmi_tx_work`), tracked in `wmi.mgmt_pending_tx` until
   the firmware's completion event.
2. mac80211 `ieee80211_set_disassoc` then calls `flush(drop=false)` → `ath10k_flush` → `ath10k_mac_wait_tx_complete`.
   That function **only waits for HTT data frames (`htt.num_pending_tx`). It neither waits for nor flushes the WMI
   management queue or idr.**
3. `sta_info_flush` → ath10k peer delete (and wait). Then `bss_info_changed(!assoc)` → `ath10k_bss_disassoc`:
   WMI `VDEV_DOWN`, txbf vdev param, and `ath10k_mac_txpower_recalc` → `PDEV_SET_PARAM` (WMI 16387).
4. 9328.48: firmware fatal. The `PDEV_SET_PARAM` above then times out (9331.42 = 3 s after it was issued at about
   9328.42).

So **the fault happens in the disconnect sequence** (deauth / peer delete / vdev down / pdev txpower). It is **before**
`ath10k_core_stop` (PDEV_SUSPEND), before `ath10k_snoc_hif_power_down` (QMI MODE_OFF via `ath10k_qmi_wlan_disable`),
and before `ath10k_hw_power_off` (RF_CLK1 pin + L5/L6/L9/L19 off). In round 15 none of those had been reached when the
firmware died. MODE_OFF and the power-off ordering are therefore **not** the primary suspects. T1-trace will confirm the
same order for the runtime case.

### Ranked causes

| # | Cause | Why | Discriminating check |
|---|---|---|---|
| 1 | **Deauth still owned by the firmware when ath10k deletes the peer / downs the vdev.** The flush does not cover WMI mgmt-by-reference | Upstream gap described above (the 7.2 code is the same as mainline here). The downstream driver (qcacld LIM) only deletes the STA after the deauth tx completion (or its timer). That is the order this old HL1.0 firmware was validated with. Newer HL2.0/3.x firmware on sdm845/sm8150 evidently tolerates the race | trace: `wmi mgmt tx alloc msdu_id` → `wmi tlv peer delete` with **no** `wmi tlv evnt mgmt tx completion` in between. Patch 0004 below, A/B through `mgmt_flush_ms` |
| 2 | The firmware faults on `VDEV_DOWN`, or on the txbf/txpower params sent right after it, for this vdev state (e.g. STA power save active, or 5 GHz DFS ch 56 = 5280 MHz) | crash about 60 ms after those commands | trace shows the completion arrived before the peer delete and the crash still follows `wmi tlv vdev down` / `pdev set param`. Then test T1-ps (power save off) and T1-24 (2.4 GHz AP) |
| 3 | The stop path (PDEV_SUSPEND, MODE_OFF, then immediate clk/regulator off) | stock does not drop the rails while the firmware is up. But round 15 crashed before this point | T1-split: disconnect first (no crash), then Wi-Fi off (crash?) |
| 4 | DT quirks / MSA / IOMMU | `snoc-host-cap-8bit-quirk` and `no-msa-ready-indicator` only touch the boot QMI handshake. `snoc-host-cap-skip-quirk` is for firmware that rejects host-cap (not ours: it boots). A wrong MSA region or SID would fail at boot or in traffic, not only at disconnect | `dmesg \| grep -iE "smmu\|context fault"` at the crash: an SMMU fault would point at a late DMA to an unmapped (completed) mgmt buffer, which is again cause 1 |

**Mainline history checked:**
- WCN3990 firmware-crash workarounds upstream are the quiet-mode WMI at start (HL2.0 commit 53884577fbcef, and the 2026
  HL3.2 series) and MODE_OFF on debugfs restart (cdb78e5af491).
- I found no upstream fix for "crash on disconnect/ifdown" on HL1.0 (SDM630/660). Our start path is fine, so the
  quiet-mode crash is not this bug.
- Sources: https://lists.infradead.org/pipermail/ath10k/2026-March/016853.html ,
  https://lists.infradead.org/pipermail/ath10k/2026-April/016893.html ,
  https://patchwork.kernel.org/comment/22467263

**Not verified:** whether stock sent MODE_OFF at Wi-Fi off. There is no stock icnss/qcacld source in the workspace. From
the downstream design: icnss `wlan_disable` = MODE_OFF is sent when qcacld stops its modules, and the vregs stay on while
the firmware runs. The decisive difference for causes 1 and 2 is qcacld's teardown order, which waits for the deauth tx
completion and the peer/vdev delete responses.

### Live checks (radio on, associated on the 5280 MHz AP). Capture with `dmesg -w > /data/local/tmp/tX.txt &`

```sh
# shutdown trace (WMI|MAC|BOOT|MGMT|SNOC|QMI|STA); stays set until reboot / module reload
echo 0x700132 > /sys/module/ath10k_core/parameters/debug_mask
iw dev wlan0 get power_save; iw dev wlan0 link

# T1-trace: same as T1, now traced
cmd wifi set-wifi-enabled disabled; sleep 5
dmesg | grep -nE "msdu_id|mgmt tx completion|peer delete|vdev down|vdev stop|vdev delete|pdev set param|pdev suspend|qmi wlan mode|power off|boot hif|wlan_process|fatal|smmu|context fault" | tail -60
#   -> the LAST WMI command before "fatal error received" and whether "evnt mgmt tx completion" preceded "peer delete"

# T1-split: disconnect only (no ifdown). Wi-Fi on and associated again first
iw dev wlan0 disconnect; sleep 3; dmesg | grep -E "wlan_process|fatal" ; iw dev wlan0 link
#   crash => cause 1/2 (disconnect path).   no crash => then: cmd wifi set-wifi-enabled disabled  (stop path alone, cause 3)
#   (the framework may reconnect after the disconnect; that is fine, the check is the fatal line)
# T1-ps: same as T1 with power save off first
iw dev wlan0 set power_save off; cmd wifi set-wifi-enabled disabled
# T1-24: T1 on a 2.4 GHz AP (rules DFS ch 56 / 5 GHz in or out)
echo 0 > /sys/module/ath10k_core/parameters/debug_mask   # afterwards
```

### Patch 0004: candidate fix for cause 1 (built and CRC-checked, NOT phone-tested)

`0004-ath10k-wait-wmi-mgmt-tx-on-flush.patch` (mac.c only):
- On a non-drop flush, `flush_work(wmi_mgmt_tx_work)`.
- Then wait, polling every 2-4 ms and **bounded** by the new module parameter `ath10k_core.mgmt_flush_ms` (default 500;
  0 = upstream behaviour, writable at runtime), until `wmi.mgmt_pending_tx` is empty.
- It stops early on WEDGED / CRASH_FLUSH. It only applies to mgmt-tx-by-reference firmware (WCN3990).
- It does not take `conf_mutex` while waiting (the completion runs in the WMI rx path).
- It logs `pending wmi mgmt tx not completed after N ms` on timeout, and the MAC-debug line `mac wmi mgmt tx drained`.

Built against `out-a6l-rom-r5` with the r5 toolchain/env (`make O=out-a6l-rom-r5 M=<copy of drivers/net/wireless/ath>/ath10k`).
The kernel source tree was not modified. Results:
- vermagic `7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64` (= shipped).
- **Export CRCs of ath10k_core identical** to the shipped `Module.symvers`, so the shipped `ath10k_snoc.ko` keeps
  working with it.
- Import CRCs are identical, plus three new vmlinux imports: `flush_work` 0x2f2c95c4, `usleep_range_state` 0xc3055d20,
  `radix_tree_tagged` 0xa925b8e4. All three match out-a6l-rom-r5 `Module.symvers`.
- `ath10k_snoc.ko` was rebuilt unchanged: import CRCs are identical to the shipped one. Ship only `ath10k_core.ko`;
  the snoc copy is there only for completeness.
- Stripped like the r5 set (`llvm-strip --strip-debug`). Unsigned, the same as the shipped modules (taint E).

```
385e39cf033513ec32f61422664af337102283dcd54a38d41895cd6d689a7d69  ath10k-mgmtflush/ath10k_core.ko
1785beb6a290bffd6e34f8c41bf6450524bc3d0ea027aac047a1aecaa86865f7  ath10k-mgmtflush/ath10k_snoc.ko
```

**Live A/B without a reflash** (root, permissive). Swapping the module itself goes through one firmware restart:

```sh
adb push ath10k_core.ko /data/local/tmp/
cmd wifi set-wifi-enabled disabled; sleep 20                 # (crashes + MSS recovers today; wait for the modem "is now up")
rmmod ath10k_snoc ath10k_core
insmod /data/local/tmp/ath10k_core.ko && insmod /vendor/lib/modules/ath10k_snoc.ko
sleep 10; ls /sys/class/net/wlan0 && cmd wifi set-wifi-enabled enabled; sleep 15; iw dev wlan0 link
cat /sys/module/ath10k_core/parameters/mgmt_flush_ms          # 500
echo 0x700132 > /sys/module/ath10k_core/parameters/debug_mask
cmd wifi set-wifi-enabled disabled; sleep 5; dmesg | grep -E "drained|not completed|wlan_process|fatal"
#   PASS = "mac wmi mgmt tx drained" (or the timeout warning) and NO "fatal error received"
# control: echo 0 > /sys/module/ath10k_core/parameters/mgmt_flush_ms ; re-enable, reconnect, disable -> crash expected again
```

- If it passes, stage `ath10k_core.ko` into `rom/prebuilt/vendor/lib/modules/` and add 0004 to the r5 kernel series.
- If it does not pass, and the trace shows the completion arriving before the peer delete, cause 2 is next. The next
  step would be to bisect the commands after `VDEV_DOWN` (txbf / txpower) with a debug patch.
- Keep WoWLAN (0003) in either case: with WoWLAN on, suspend never runs this teardown.

## Suspend with radio on (round 15, vendor 4974d510)

Evidence: `audio-silent-20261008/round15-test2/dmesg-noavc.txt` and `lpi-test2.log`. Kernel source:
`/home/a6l/kernel/a6l-rom-r5-src`. `mem_sleep` is **s2idle**.

### What happened (kernel clock; the test clock = boottime)

| t (s) | event |
|---|---|
| 9327.90 | `echo mem`. Userspace frozen at 9327.94. This freezes rmtfs, tqftpserv and diag-router too |
| 9328.21 | `wlan0: deauthenticating ... by local choice (DEAUTH_LEAVING)`. This is `wiphy_suspend` with **no WoWLAN configured**, so cfg80211 runs `cfg80211_leave_all()` and mac80211 then removes the vdev and stops the device. The ath10k WMI/QMI teardown is: peer/vdev delete, txpower recalc, PDEV_SUSPEND, QMI wlan off |
| 9328.48 | **`qcom-q6v5-mss: fatal error received: err_qdi.c:459:EX:wlan_process:1:WLAN RT:206b`**. The WLAN firmware runs as a user PD (`wlan_process`) inside the modem. It took an exception during that teardown, and MSS reports a fatal error for the whole remoteproc |
| 9328.48 | `rproc_report_crash()` queues recovery on `rproc_recovery_wq`, which is **`WQ_FREEZABLE`** (remoteproc_core.c:2754). The recovery is deferred until thaw |
| 9331 to 9362 | ath10k, still inside its suspend callback, waits on WMI to dead firmware: `wmi command 16387 (PDEV_SET_PARAM) timeout`, `-108`, then 31 s more of vdev stop/flush/delete waits, then `could not suspend target (-108)`. **The suspend stalls for 34 s** |
| 9342.9 | the RTC alarm (+15 s) expires **inside that stall** (see question 2) |
| 9362 to 9399 | `watchdog: Watchdog detected hard LOCKUP on cpu 5/6`, PC in `cpuidle_enter_s2idle`. These are buddy-detector false positives: some CPUs are frozen in s2idle (local tick stopped) while CPU4 is still busy (ath10k restart work, which is not freezable). They are noise, not a cause |
| about 9399 to 9401 | real s2idle (about 64 s frozen) until the user pressed power |
| 9401 to 9433 | resume. `wiphy_resume` → `ath10k_start` → QMI wlan enable to the **dead** modem → `failed to send qmi config: -110` after `ATH10K_QMI_TIMEOUT` = 30 s. mac80211 logs "Hardware became unavailable upon resume", plus WARNs at util.c:1957 and driver-ops.c:41, and `wiphy_resume returns -110`. **The resume is blocked for 32 s with a black screen** |
| 9433.46 | thaw. Then MSS recovery runs (`handling crash #1`, `port failed halt`, MBA, mpss, `Handover signaled, but it already happened`), IPA re-inits and ath10k reprobes, but wlan0 stays down |
| suspends 2 to 4 | clean, and RTC wakes after 15 s every time. Wi-Fi was no longer associated (no deauth at entry). So **suspend with radio on is fine; suspend with WLAN associated and no WoWLAN is not** |

### (1) Why WLAN resume times out, and is the modem crash cause or effect?

- **The WLAN firmware fault is the cause. The modem crash is its consequence.** The fault is in `wlan_process`, a WCN3990 user PD on the modem Q6, and MSS escalates it to a whole-modem fatal.
- The resume `-110` is a pure **effect**: the modem is dead, and its recovery is held back by the freezer until thaw, so ath10k's QMI `wlan_enable` waits 30 s for nothing.
- The ath10k suspend itself does not "suspend the target" over QMI. Without WoWLAN, mac80211 just does a full stop, the same as `ifconfig down`.
- The SNOC HIF `suspend`/`resume` ops (snoc.c:1148) are used only on the **WoW** path. They only arm the CE wake IRQ and need `device_may_wakeup`, which `ath10k_wow_op_set_wakeup` sets once a WoWLAN config exists.
- This firmware advertises `features wowlan` (dmesg 9433.55), so ath10k registers `wiphy->wowlan` (DISCONNECT | MAGIC_PKT, patterns), and the WoW path is available.
- **Stock behaviour:** qcacld always suspends with WoW (the link stays associated, wake on unicast/ARP/NS). The firmware is never torn down at suspend, and a wlan PD fault is handled by PD restart rather than a full MSS restart. Our build uses the generic-Linux "disconnect at suspend" path, which stock never exercises.
- **Still open: is the teardown itself the trigger, or the teardown while userspace is frozen?** The modem-side services rmtfs, tqftpserv and diag-router are userspace and frozen at that point, whereas stock diag is in the kernel. T1 below decides this.

### (2) Why didn't the RTC alarm wake the SoC?

- **The RTC is fine.** `rtc-pm8xxx` requests the alarm IRQ, calls `devm_pm_set_wake_irq` and `devm_device_init_wakeup` (rtc-pm8xxx.c:643-655), and suspends 2-4 all woke at +15 s.
- In suspend 1 the alarm fired at 9342.9, **during the 34 s ath10k stall in `dpm_suspend`**, before the noirq phase arms wake IRQs.
- It was handled as a normal IRQ: `rtc_update_irq` → `pm_stay_awake`, and the alarm was consumed.
- That event only aborts a suspend when `events_check_enabled` is true. That flag is set **only** by writing `/sys/power/wakeup_count` (wakeup.c:1001-1006). The test wrote `mem` directly, so the event was ignored. The SoC then entered s2idle with no alarm pending and slept until the power key.
- Android's suspend HAL does the wakeup_count handshake, so in real use the suspend would have aborted, but only after the 34 s stall.
- **The two earlier "freezes"** are very likely the same chain under Android autosuspend:
  - a 34 s suspend stall plus a 32 s resume stall with the screen off, during which input is frozen;
  - then a modem restart and Wi-Fi gone.
  - After resume 1 there were also several `crash_dump64` reaps: servicemanager, statsd, audioserver, surfaceflinger. Check `/data/tombstones`. A surfaceflinger crash alone gives a backlit black screen.

### (3) Fix plan

1. **Primary fix: WoWLAN on, so suspend keeps the association and never tears the firmware down** (the stock-equivalent path). Patch `0003-wifi-wowlan-triggers.patch` adds `wowlan_triggers=disconnect magic_pkt` to `/vendor/etc/wifi/wpa_supplicant_overlay.conf`. The AIDL supplicant reads it as `confanother`, and `wpas_set_wowlan_triggers()` issues NL80211_CMD_SET_WOWLAN whenever wlan0 is added. **Apply it only after T3 passes.**
   - Next step after that: wake on any unicast frame (normal phone behaviour for push). Add a WoW pattern matching our own MAC as the destination, by running `iw phy phy0 wowlan enable disconnect magic-packet patterns <wlan0-mac>` from a small rc hook after the supplicant starts. Test it live first.
2. **If WoW also crashes the WLAN PD** (T3 fails), the remaining options are:
   - avoid sleeping with an associated WLAN until it is understood (mitigation B);
   - if T1 shows a runtime disconnect is clean (the crash needs frozen userspace), do the teardown before tasks freeze. That needs a kernel `PM_SUSPEND_PREPARE` notifier in ath10k_snoc, or moving the modem companions out of the freezer. That is a kernel change and is not written yet.
3. **Robustness (kernel, optional, not written):** fail fast on resume when the MSS has crashed, instead of the 30 s QMI wait. The SSR notifier `ATH10K_SNOC_FLAG_MODEM_STOPPED` (snoc.c:1520-1533) only fires from the frozen recovery work, so this needs a q6v5 fatal-IRQ hook. Lower priority once the crash is avoided.
4. **Test harness:** always do the wakeup_count handshake: `c=$(cat /sys/power/wakeup_count); echo $c > /sys/power/wakeup_count && echo mem > /sys/power/state`. If that write fails, an event is pending: retry.

### Live tests (in this order; radio on, Wi-Fi associated unless stated)

```sh
# T0 facts
cat /sys/power/mem_sleep; iw phy phy0 info | grep -i -A8 "wowlan support"
iw phy phy0 wowlan show                                  # expect "WoWLAN is disabled" today
cat /sys/class/rtc/rtc0/device/power/wakeup; grep -i alarm /proc/interrupts

# T1 is the plain teardown enough? (no suspend)
dmesg -C; cmd wifi set-wifi-enabled disabled; sleep 5; dmesg | grep -E "wlan_process|fatal error|ath10k|remoteproc"
cmd wifi set-wifi-enabled enabled                        # reconnect afterwards
#    crash here => firmware/driver teardown bug (independent of suspend);  clean => crash needs the frozen state

# T2 suspend, radio on, Wi-Fi OFF (expected clean, like suspends 2-4)
cmd wifi set-wifi-enabled disabled
echo +15 > /sys/class/rtc/rtc0/wakealarm; c=$(cat /sys/power/wakeup_count); echo $c > /sys/power/wakeup_count && echo mem > /sys/power/state

# T3 suspend associated, WoWLAN ON  (= live mitigation A; lost when the supplicant re-adds wlan0 or after reboot)
cmd wifi set-wifi-enabled enabled; sleep 15; iw dev wlan0 link
iw phy phy0 wowlan enable disconnect magic-packet; iw phy phy0 wowlan show
cat $(readlink -f /sys/class/ieee80211/phy0/device)/power/wakeup   # should now be "enabled" (set by ath10k set_wakeup)
dmesg -C; echo +15 > /sys/class/rtc/rtc0/wakealarm; c=$(cat /sys/power/wakeup_count); echo $c > /sys/power/wakeup_count && echo mem > /sys/power/state
dmesg | grep -E "wlan_process|fatal|ath10k|wlan0|wow"; iw dev wlan0 link    # pass: no deauth, still "Connected to"
#    optional: from another host send a WoL magic packet to wlan0's MAC while asleep (no RTC) -> must wake

# Mitigation B (test-only; costs battery): no autosuspend while radio+Wi-Fi are on
echo a6l_wifi_hold > /sys/power/wake_lock        # undo: echo a6l_wifi_hold > /sys/power/wake_unlock
```

### "Backlit black" on RTC-only wakes (lower priority, not analysed in depth)

- Every later suspend logs `mdss_ahb_clk status stuck at 'on'` in `mdss_pm_suspend`: MDSS is suspended with the display pipeline still active.
- A raw `echo mem` with the screen on bypasses surfaceflinger's screen-off. A resume into a never-blanked panel can give a backlight with no image.
- Re-test RTC wakes with the screen off first (`input keyevent KEYCODE_SLEEP`, wait 5 s) or through normal autosuspend. Also check the tombstones above (surfaceflinger).

## UPDATE after the round-14 test: the framework does not use wificond at all

The round-14 result (wificond silent, a 15 ms failure, no WifiNl80211Manager line) is explained by the Wifi module in
this tree:

- **The wificond to nl80211 migration is on.** In `WifiInjector` (lines 380-396):
  `useWificond = !(isSdkAtLeastC && Flags.wificondToNl80211Migration() && config_wificondMigrationEnabled)`.
  - On `cp2a` the flag `wificond_to_nl80211_migration` is ENABLED READ_ONLY
    (`build/release/aconfig/cp2a/com.android.wifi.flags/`).
  - `nl80211_proxy_enabled` is also ENABLED.
  - `config_wificondMigrationEnabled` defaults to true.
  - So `Nl80211Native` talks nl80211 itself from system_server (`Nl80211Proxy`). wificond is never called, which is why
    restarting it changed nothing.
- **The proxy is initialized once and never again.** `Nl80211Native.initialize()` is called only from
  `WifiServiceImpl.checkAndStartWifi()` at `PHASE_SYSTEM_SERVICES_READY`, before `sys.boot_completed`. It calls
  `Nl80211Proxy.initialize()`, which resolves the nl80211 family and the scan/regulatory/mlme groups. When cfg80211 is
  loaded later by `a6l-radio.sh` (after boot_completed), this fails and `mIsInitialized` stays false. No code path calls
  `initialize()` again.
- **That makes setup fail silently.** `Nl80211Native.setupInterfaceForClientMode()`, at line 995:
  `if (!mIsInitialized) return false;`. It logs nothing, and WifiNative immediately logs "Failed to setup iface in
  nl80211=wlan0", which matches the 15 ms gap.

**The fix is the same patch 0001** (cfg80211 in the early-init base group). It covers both the Nl80211Proxy path and the
wificond path. If round 14 already loaded cfg80211 at early-init, look for one of the logged init failures listed below.

### Every early return between allocateIface and "Failed to setup iface in nl80211"

`WifiNative.setupInterfaceForClientInScanMode` has no interface-name check against the HAL list before the nl80211 call.

| Path | Early return | Logged? |
|---|---|---|
| `Nl80211Native` (active here) | null iface, executor or callback | yes, tag `Nl80211Native` |
| `Nl80211Native` (active here) | **`!mIsInitialized`** | **no** (this is the round-14 case) |
| `Nl80211Native` (active here) | `getInterfaceInfo` == null | yes: `Failed to get interface info for wlan0`, plus `Nl80211Utils: Failed to get interfaces` |
| `Nl80211Native` (active here) | `getWiphyInfo` == null | yes: `Failed to get wiphy info for N` |
| `Nl80211Native` (active here) | netd `setInterfaceUp` fails | logged, but setup continues and returns true |
| `WifiNl80211Manager` (wificond, inactive) | (no early return) | always logs D `Setting up interface for client mode: wlan0` first. That line is absent in round 14, which proves this path was not taken |
| `WifiNl80211Manager` (wificond, inactive) | wificond binder unavailable | yes: `Failed to get reference to wificond` |
| `WifiNl80211Manager` (wificond, inactive) | RemoteException / NPE | yes |
| `WifiNl80211Manager` (wificond, inactive) | null IClientInterface | yes: `Could not get IClientInterface...` |

### Live commands (round 14 image)

```sh
logcat -b all -d | grep -E "Nl80211Native|Nl80211Proxy|Nl80211Utils" | head -30
#   expect at boot: "Nl80211Native: useWificond: false", Nl80211Proxy "Unable to request family information" /
#   "Unable to retrieve the Nl80211 family id" / "Missing required multicast group" / "Feature is not enabled",
#   then "Nl80211Native: Initialization status: false"
dumpsys wifi | grep -A2 "Dump of Nl80211Native"     # mIsInitialized: false, mUseWificond: false
cmd wifi list-interface-names                       # "Failed to get interface names" when not initialized
aflags list 2>/dev/null | grep -E "wificond_to_nl80211_migration|nl80211_proxy_enabled"
getprop ro.boottime.system_server; dmesg | grep -m2 -E "insmod (rfkill|cfg80211)"   # order: system_server vs cfg80211
cmd wifi set-verbose-logging enabled                # Nl80211Native/Nl80211Proxy verbose (no log.tag needed)
# causality test without a rebuild: radio up, cfg80211 loaded -> framework soft restart, then enable Wi-Fi
stop; start            # (root) system_server re-runs Nl80211Proxy.initialize(); a6l-radio.sh re-run is idempotent
cmd wifi set-wifi-enabled enabled; sleep 8; cmd wifi status; dumpsys wifi | grep -A2 "Dump of Nl80211Native"
```

`service check wifinl80211` and `dumpsys wifinl80211` only tell you about wificond. That is no longer the path that
matters here.

**Not recommended:** an overlay `config_wificondMigrationEnabled=false` would put wificond back, but it has exactly the
same "cfg80211 must exist at boot" requirement. Patch 0001 fixes both paths.

---
(Original analysis below. The wificond mechanics are correct but do not apply because of the migration above.)

Source-only analysis (Android tree `/home/a6l/android/a6l-lineage24`, read-only). Nothing was run on the phone.

## Verdict

**Root cause (high confidence): wificond starts before `cfg80211.ko` exists and never retries resolving the `nl80211`
family.**

- `cfg80211.ko` (and `rfkill.ko`) are only in `rom/modules/radio.txt`. `a6l-radio.sh start` loads them, and it runs on
  `sys.boot_completed=1 && persist.vendor.a6l.radio=1`.
- wificond is `class main` (`/system_ext/bin/wificond`, pid 1549, so it started early in boot). `main()` calls
  `NetlinkManager::Start()` once. `NetlinkUtils` and `ScanUtils` call it once more from their constructors, also at startup.
  Nothing else ever calls it.
- `Start()` → `DiscoverFamilyId()` sends CTRL_CMD_GETFAMILY "nl80211" → ENOENT (no cfg80211 yet), and `Start()` returns
  false. Then:
  - `started_` stays false.
  - No multicast groups are subscribed.
  - `supports_split_wiphy_dump_` is computed as false.
  - `message_types_["nl80211"]` is missing. `GetFamilyId()` uses `operator[]`, which inserts a `MessageType` whose
    `family_id` is **uninitialised** (`MessageType() {}`).
- Toggling Wi-Fi then follows this path:
  1. `WifiNative.setupInterfaceForClientInScanMode` gets the HAL STA iface "wlan0". This works: the
     `WifiHAL-a6l ... initialized` lines appear.
  2. `WifiNl80211Manager.setupInterfaceForClientMode` calls `IWificond.createClientInterface("wlan0")`.
  3. `Server::SetupInterface` calls `NetlinkUtils::GetWiphyIndex`. That function sends GET_WIPHY with the bogus family
     type. The result is either no reply (type < 0x10 is silently dropped by `netlink_rcv_skb`), so it waits 2 × 4 s
     (`kNl80211CmdRetryCount=1`, `kMaximumNetlinkMessageWaitMilliSeconds=4000`), or an ENOENT error.
  4. `GetWiphyIndex` returns false, and wificond logs "Failed to get wiphy index".
  5. `createClientInterface` returns `Status::ok()` with a **null** binder.
  6. `WifiNl80211Manager` logs `E WifiNl80211Manager: Could not get IClientInterface instance from wificond`.
  7. `WifiNative` logs `Failed to setup iface in nl80211=wlan0` and calls `teardownInterface`. That produces the
     teardown errors (nothing was registered) and HAL cleanup ("event loop exited").
- `iw` works from a root shell because it resolves the family on every run.
- This is the only difference from AOSP db845c, which runs the same WCN3990/ath10k_snoc with stock wificond. There,
  cfg80211 is loaded from vendor_boot long before `class main`.

**Fix:** load `rfkill.ko` and `cfg80211.ko` in the early-init `base` group (patch 0001).
- cfg80211 by itself does no RF. The RF gate stays `persist.vendor.a6l.radio`, which controls the modem and ath10k_snoc.
- `firmware_class.path=/vendor/firmware` is written in `on early-init` before `start a6l_modules_display`, so
  `regulatory.db` still loads. `/vendor` is a first-stage mount.
- `post-fs-data` blocks on `a6l_display_wait`, and `base` is loaded before `display`, so cfg80211 is in before `class main`.
- `radio.txt` and `bt.txt` skip the modules because they are already loaded (`loaded()` check).

## Why wificond looked "silent"

- wificond logs through `android::base::LogdLogger(android::base::SYSTEM)`. Its messages go to the **system** buffer, not
  main, with tag `wificond`. `log.tag.wificond` has no effect on its LOG(ERROR) or LOG(INFO), and LOG(DEBUG) is never
  printed.
- With this root cause it is **not** actually silent. You should find:
  - At boot (if the system buffer has not rotated): `Received error message: No such file or directory`,
    `Failed to get NL80211 family info` and `Failed to start netlink manager`, logged several times.
  - On each enable attempt: `Failed to poll netlink fd:N time out` (or `Receive ERROR message`),
    `Failed to get wiphy index, retry again`, `NL80211_CMD_GET_WIPHY dump failed`, then `Failed to get wiphy index`.
- A capture with `-b main`, or with the a6l_logcat W/E filter, misses these lines.
- If `logcat -b all` really shows nothing from wificond, the framework never reached it. That is cause B below.

## Confirm (live, root shell)

```sh
# 1. ordering: wificond start time vs cfg80211 load (both relative to boot)
getprop ro.boottime.wificond                        # ns since boot when init started wificond
dmesg | grep -m3 -E "insmod (rfkill|cfg80211)\.ko|cfg80211"   # A6L_ROM_RADIO insmod lines carry the timestamp (s)
#    wificond time < cfg80211 time  => confirmed

# 2. the logs (system buffer!)
logcat -b system -d -s wificond | head -20          # boot: "Failed to get NL80211 family info" / "Failed to start netlink manager"
logcat -b all -d -v monotonic | grep -E "wificond|WifiNl80211Manager|WifiNative" | tail -60
#    expect "Setting up interface for client mode: wlan0" -> ~8 s gap -> "Could not get IClientInterface instance from wificond"

# 3. wificond's own view (Server::dump queries GET_WIPHY + GET_REG)
dumpsys wifinl80211                                 # broken: slow, "Failed to get country code from kernel."
service check wifinl80211                           # must be "found" (else cause B)

# 4. optional: is wificond stuck in a netlink poll right now? / its netlink sockets
debuggerd -b $(pidof wificond) | grep -A8 "main"    # SendMessageAndGetResponses/poll during an attempt
ls -l /proc/$(pidof wificond)/fd | grep socket; awk 'NR==1||$2==16' /proc/net/netlink   # proto 16 = generic; match inode

# 5. CAUSALITY TEST, no rebuild (Wi-Fi OFF, radio up, wlan0 present). system_server logs "Wificond died!" (harmless when off)
setprop ctl.restart wificond; sleep 2
logcat -b system -d -s wificond | tail -5           # no "Failed to start netlink manager" this time
dumpsys wifinl80211 | head                          # "Current country code from kernel: .."
cmd wifi set-wifi-enabled enabled; sleep 8; cmd wifi status
logcat -b all -d | grep -E "createClientInterface: wiphy_index|Successfully setup|SupplicantStaIfaceHal|wpa_supplicant" | tail -20
cmd wifi start-scan; sleep 6; cmd wifi list-scan-results | head
```

## Ranked causes

| # | Cause | Likelihood | Confirm | Fix |
|---|---|---|---|---|
| A | wificond started before cfg80211: nl80211 family never resolved (above) | very high | steps 1, 2, 3, 5 | patch 0001. Until rebuild: `setprop ctl.restart wificond` after the radio is up |
| B | Framework never got the wificond binder (`E WifiNl80211Manager: Failed to get reference to wificond`) | low (wificond is running, its addService is CHECKed) | `service check wifinl80211`, grep WifiNl80211Manager | servicemanager/SELinux (permissive now, so unlikely) |
| C | Name or ifindex mismatch between the HAL and wificond | ruled out by code | `iw dev` must show `Interface wlan0` with `ifindex`/`wiphy 0` | none. Details below |
| D | Non-split GET_WIPHY too big for wificond's 8 KiB receive buffer (mainline ath10k) | low | wificond `Remaining buffer is smaller than...` / `message overrun` | n/a. db845c runs the same stack with stock wificond. Fixing A also makes `supports_split_wiphy_dump_` true |
| E | `ready:mac-failed` or MAC race | not a cause | HAL accepts any `ready*`. `iw scan` works on the random MAC. wificond does not use the MAC | see the MAC section |
| F | nl80211 socket permissions | not a cause | dumps are unprivileged. wificond has NET_ADMIN/NET_RAW. SELinux is permissive | stock wificond policy covers enforcing |

Details for C: the HAL's `wifi_virtual_interface_create` stub returns NOT_SUPPORTED, so `WifiLegacyHal` only checks
`if_nametoindex("wlan0")`. `allocateStaIfaceName` uses `wifi.interface=wlan0`. wificond matches by name in its
GET_INTERFACE dump and skips the netdev-less `p2p-dev-*` wdevs.

## `vendor.a6l.wlan.state=ready:mac-failed`

- **a6l_macs is not involved.** The state comes from `rom/bin/a6l-radio.sh` line 158:
  `ip link set wlan0 down && ip link set wlan0 address "$mac"` (the else branch at line 161).
- a6l_macs runs only in `bt` mode (`vendor.a6l-bt-addr`). It reads `wlan_mac.bin` only to derive the BT address. Its avc
  denial is that read: under `fstab.qcom`, persist has no `context=`, so files keep their stock xattr label
  `mnt_vendor_file`, which is not the `a6l_persist_file` that our policy expects.
- It does **not** block Wi-Fi.
- `ip`'s stderr is already in dmesg (the `a6l_radio` service has `stdio_to_kmsg`):

```sh
dmesg | grep -B4 -A1 "wlan0 mac set failed"         # the "RTNETLINK answers: ..." / "ip: ..." line just above
/vendor/bin/a6l_macs show                           # parsed + validated persist MAC (rejects multicast/zero/WCNSS placeholder)
/vendor/bin/a6l_macs wlan -n                        # dry run
# manual repro, Wi-Fi OFF:
ip link set wlan0 down; ip link set wlan0 address <mac from show>; echo rc=$?
```

| Error text | Meaning | Fix |
|---|---|---|
| `Cannot assign requested address` | Persist MAC invalid (the script's grep does not validate; a6l_macs does) | Do the MAC step with a6l_macs |
| `Device or resource busy` | wlan0 was up | Run the step only while wlan0 is down |
| `not found` / `Permission denied` / linker error | Vendor script exec of `/system/bin/ip` | Move the step to `a6l_macs wlan -i wlan0`. This is already planned for enforcing (the `a6l_radio.te` note, release-prep 3.4) |

- Not changed blind. Moving the step to a6l_macs also needs `rom/tests/test-a6l-radio-start.sh` updated (cases F38
  expect `ip.log`, and a6l_macs is faked as an empty script) and `domain_auto_trans(a6l_radio_ctl, a6l_macs_exec, a6l_macs)`.
  Do it once the dmesg line is known.
- Patch 0002 adds `r_dir_file(..., mnt_vendor_file)` for `a6l_radio_ctl` and `a6l_macs`. It is enforcing prep only and
  does not change behaviour in permissive.
- The alternative is `context=u:object_r:a6l_persist_file:s0` on the `fstab.qcom` persist line, as `fstab.qcom.fbe`
  already does. That also relabels files for the other persist readers.

## Patches (against the tree, `patch -p1` from `/home/a6l/android/a6l-lineage24`; dry-run OK)

| Patch | Changes | Status |
|---|---|---|
| `0001-wifi-load-cfg80211-before-wificond.patch` | Appends `rfkill.ko`, `cfg80211.ko` to `rom/modules/base.txt` **and** to the installed copy `rom/prebuilt/vendor/etc/a6l/modules/base.txt` (rom-files.mk ships that one). Checked: `cfg80211.ko depends=rfkill`; vermagic 7.2.3-a6l-probe+ | The fix |
| `0002-sepolicy-persist-mnt_vendor_file.patch` | `a6l_radio.te`: read `mnt_vendor_file` for `a6l_radio_ctl` and `a6l_macs` | Enforcing prep, optional |

The workspace copies of these three files are identical to the tree, so the patches apply there too.

### After the rebuild, verify

```sh
grep -E "^(rfkill|cfg80211) " /proc/modules          # present even with persist.vendor.a6l.radio=0
dmesg | grep -iE "regulatory|cfg80211" | head        # regdb loaded (no "failed to load regulatory.db")
logcat -b system -d -s wificond | head               # no "Failed to start netlink manager"
iw reg get                                           # country follows the framework hint once Wi-Fi is on
```

Then toggle Wi-Fi. The next layers to watch:
1. wpa_supplicant lazy AIDL start: `getprop init.svc.wpa_supplicant`, tag `SupplicantStaIfaceHal`.
2. `/data/vendor/wifi/wpa/wpa_supplicant.conf` gets created.
3. The rc passes `-m p2p_supplicant.conf` with `p2p_device=1`, so it creates `p2p-dev-wlan0`. If the supplicant chokes on
   P2P, drop `-m...` because P2P is not declared anyway.
4. Netd observer registration.
5. DHCP.
