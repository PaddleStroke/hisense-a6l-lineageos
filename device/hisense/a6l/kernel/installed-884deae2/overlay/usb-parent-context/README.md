# A6L USB parent context restoration trial

Source-only, isolated candidate. It adds one guarded block to `dwc3_qcom_pm_resume()` in the retained `dwc3-qcom-legacy.c`. Keep the installed version-2 gadget startup check and baseline core.c; do not restore the historical outer core error-propagation hunks. No kernel build, production edit or phone action was performed by this agent.

## What the physical trace proves

Evidence: `../laptop-logs/recovery-20261005T094256Z/userdata/local/tmp/a6l-quiet-wfi-20261005T093451Z/`.

Same boot e53947cf, complete s2idle 349.378503–369.855643 (20.477140 s), console resume 0.284 ms. User reported correct wake without reboot; USB remained absent. At 369.867732 STARTNEWCONFIG succeeds; SETEPCONFIG at 369.870437 times out; gadget resume now returns -110. HAL rebind repeats STARTNEWCONFIG success at 370.359795 and identical SETEPCONFIG timeout at 370.370652. Parent/core runtime controls remain on/active with no runtime-suspended time; UDC is not attached despite configfs binding and FunctionFS/adbd readiness. Later recovery followed orderly user shutdown, not a demonstrated spontaneous reset in this test.

Working boot EP0 INIT at 29.038503 and 53.998336 uses the exact same command [401], params `00001000 00000500 00000000`, and succeeds. Endpoint descriptor/action values are therefore not the differentiator. SETTRANSFRESOURCE is never reached after the failed config command. The version-2 error check worked as intended.

## Source-supported hypothesis and limits

The exact packaged DT (`../usb-parent-review/packaged.dts`) has machine compatible `hisense,hlte730t`, high-speed/peripheral operation, only QUSB2 PHY, `qcom,select-utmi-as-pipe-clk`, and GCC USB_30_GDSC on the parent. The parent noirq power-domain callbacks run in system suspend/resume. As the parent review documents, `stay_on`/pd_ignore_unused does not prohibit system-noirq genpd power-off. This makes context loss plausible, but callbacks alone do not prove register loss.

The retained legacy driver selects UTMI-as-PIPE and VBUS override at probe. Its resume path enables clocks/interconnect and clears power events but never restores these QSCRATCH settings. The child then enables EP0. Core command handling already clears/restores USB2 SUSPHY and ENBLSLPM for high-speed commands, and QUSB2 initialization checks PLL-lock. Blindly adding another PHY reset or increasing poll loops is not justified by this trace.

Primary reference: Qualcomm-authored [PATCH v2 6/7, Support broken suspend for SA8255P](https://lists.openwall.net/linux-kernel/2026/09/03/2169), Message-ID `20260903153827.3463313-7-faisal.hassan@oss.qualcomm.com`, 3 September 2026; [primary-message mirror](https://lkml.iu.edu/2609.0/08235.html). It describes lost QSCRATCH UTMI mux/VBUS settings after system power loss on an HS-only controller, and restores the existing mux/override helpers. This is supporting evidence for the mechanism on another Qualcomm SoC, not proof that A6L has identical reset requirements. Its extra controller-reset, firmware resource and xHCI changes are excluded. The proposed series is not presented as an accepted A6L upstream fix.

## Minimal trial behavior

After successful legacy parent clock/interconnect resume and before its child callback:

1. Require pre-resume `pm_suspended && is_suspended`, exact machine, UTMI-as-PIPE property and peripheral mode.
2. Read only GENERAL_CFG/HS_PHY_CTRL/SS_PHY_CTRL at this existing mapped, clocks-active driver point.
3. Reuse the existing probe UTMI mux sequence, including its two 100–1000 microsecond waits and readback-flushed writes; reapply existing VBUS override.
4. Read the same three registers and emit one before/after diagnostic line per eligible system resume.

This restores the same board selection rather than experimenting with clock rates. No reset, rail, PHY tuning, runtime-resume, probe, host or OTG behavior is changed. No structure layout or exported ABI change is introduced. The diagnostic adds six register reads; the existing helpers also perform their normal read/modify/write/readback operations. There is no extra polling or register dump. Runtime resume still directly uses the unchanged inner helper.

Restoration is attempted even if context survived, briefly gating the mux using the existing sequence while the suspended child is stopped. The strict system/peripheral gate keeps it out of active runtime/host operation. Concurrent extcon behavior is not simulated; the tested board has fixed peripheral configuration. Existing warning-only ICC failure semantics remain unchanged.

## Validation and next physical acceptance

`verify.py` extracts complete actual bit helpers, VBUS override, UTMI sequence, inner resume and PM resume into a host fixture. Read/write, clock, delay and board properties are boundary mocks. The baseline demonstrates successful resume leaving injected lost context unrestored; this is a modeled context-loss case, not a physical register measurement. Candidate checks every gate combination, preserved unrelated bits, clock-before-MMIO and ICC ordering, both waits, pre/post log, preserved context, repeated callback, each clock-failure unwind and unchanged runtime/host/wakeup paths. Host and ASan/UBSan pass; the exact assertion count is in the logs/manifest. No kernel compile or hardware/concurrency claim follows from these fixtures.

Replay:

```
wsl -d Ubuntu-24.04 -u root -- python3 /mnt/c/Users/Pierre/Desktop/A6L/firmware/extracted/pm-logging-20261005/usb-parent-context-candidate/verify.py
```

The parent should review/compile this one source delta with installed version-2 gadget behavior, unchanged core/config/DT, then repeat the existing attended WFI-only/quiet-console test with endpoint command trace. Require the QSCRATCH line to show whether mux bit0/phystatus bit3 and HS VBUS bit20/select bit28 plus SS power-present bit24 were lost, and successful subsequent EP0 config/resource/setup followed by actual USB enumeration on the same boot. A fixed timeout after restored readback means this hypothesis was insufficient; preserve the evidence and stop rather than add guessed reset/delay changes. Prior unexplained reboot and non-WFI CPU-idle failures remain separate.
