#!/system/bin/sh
# A6L Lineage recovery helper (rel6, 13 Dec 2026). Started once by /init.recovery.qcom.rc, in the recovery's own domain.
# First start of the rel4 recovery on the spare (t114, 11 Dec): the front touch screen did not answer, and the menu moved
# by itself when the phone was picked up (probably the rear touch panel under the fingers: two selections reach the
# fastboot screen, more reach "Factory reset"). The recovery kept no log of that visit: it only saves one after an
# install or a wipe.
#  1. Rear touch (FT5x06, 3-0038): unbound. The init file does it too, before the menu starts; here once more in case
#     the driver bound it later.
#  2. Front touch (FT8719, 1-0038, the touch half of the LCD's chip): if its probe failed, bind it again, up to 10 times
#     2 s apart, as Android does (rom/bin/a6l-modules.sh touch_rebind). The menu takes a touch device that appears later
#     (minui watches /dev/input). Why the probe fails in the recovery is NOT known; the log below is there to find out.
#  3. Kernel log: saved to /cache/recovery/a6l_recovery_kmsg (the one before: .1) once the recovery has mounted /cache,
#     and again 45 s later. Android reads it back in a bug report (adb bugreport collects /cache/recovery).
# Nothing here is needed for the recovery to work: every step may fail without effect on the menu or an install.
# A6L_SYSROOT, A6L_CACHE, A6L_KMSG, A6L_DMESG, A6L_SLEEP, A6L_WAIT: host test only (tests/sim-recovery-aux.sh).
D=${A6L_SYSROOT:-}/sys/bus/i2c/drivers/edt_ft5x06; F=1-0038; R=3-0038
C=${A6L_CACHE:-/cache}/recovery; K=${A6L_KMSG:-/dev/kmsg}; S=${A6L_SLEEP:-2}
say() { ( echo "a6l-recovery-aux: $*" >> $K ) 2>/dev/null; }
klog() { if [ -n "${A6L_DMESG:-}" ]; then cat "$A6L_DMESG"; else dmesg; fi; }
save() {
    L=$C/a6l_recovery_kmsg
    [ "$1" = first ] && [ -f $L ] && mv -f $L $L.1 2>/dev/null
    ( klog > $L ) 2>/dev/null && chmod 0644 $L 2>/dev/null && sync
}
[ -L $D/$R ] && ( echo $R > $D/unbind ) 2>/dev/null
n=0
while [ ! -L $D/$F ] && [ $n -lt 10 ]; do
    ( echo $F > $D/bind ) 2>/dev/null
    n=$((n + 1)); [ -L $D/$F ] && break
    sleep $S
done
if [ ! -d $D ]; then say "no edt_ft5x06 driver: no touch at all (keys only)"
elif [ -L $D/$F ]; then say "front touch $F bound (bind writes: $n)"
else say "front touch $F NOT bound after $n bind writes (keys only)"; fi
if [ -L $D/$R ]; then say "rear touch $R still bound: hold the phone by its edges"; else say "rear touch $R off"; fi
i=0; while [ ! -d $C ] && [ $i -lt ${A6L_WAIT:-60} ]; do sleep 1; i=$((i + 1)); done
if [ -d $C ]; then
    save first && say "kernel log saved to $C/a6l_recovery_kmsg (cache ready after $i s)"
    sleep ${A6L_LATE:-45}; [ -d $C ] && save again
else say "no $C after $i s: kernel log not saved"; fi
exit 0
