#!/bin/bash
# Host test of ../a6l-recovery-aux.sh against a fake sysfs and /cache (dash = a POSIX sh like the recovery's).
# usage: sim-recovery-aux.sh   -> A6L_RECOVERY_AUX_SIM PASS|FAIL n
A=$(cd "$(dirname "$0")/.." && pwd)/a6l-recovery-aux.sh; W=$(mktemp -d); fails=0
exp() { if [ "$2" = "$3" ]; then echo "ok   $1 ($2)"; else echo "FAIL $1: got '$2' want '$3'"; fails=$((fails + 1)); fi; }
mk() { rm -rf $W/r; D=$W/r/sys/bus/i2c/drivers/edt_ft5x06; mkdir -p $D $W/r/cache/recovery; : > $D/bind; : > $D/unbind; : > $W/r/kmsg; echo "line one" > $W/r/dmesg; }
run() { A6L_SYSROOT=$W/r A6L_CACHE=$W/r/cache A6L_KMSG=$W/r/kmsg A6L_DMESG=$W/r/dmesg A6L_SLEEP=0.1 A6L_WAIT=${WAIT:-2} A6L_LATE=${LATE:-0.3} dash $A; }
dash -n $A; exp "syntax (dash)" $? 0
# 1. the normal case: the init file has unbound the rear touch already, the front one is bound: nothing is written
mk; ln -s x $D/1-0038; run; rc=$?
exp "front bound, rear off: exit 0, nothing written to bind or unbind" "$rc/$(cat $D/unbind)/$(cat $D/bind)" 0//
exp "front bound, rear off: said in the kernel log" "$(grep -c 'front touch 1-0038 bound (bind writes: 0)' $W/r/kmsg)/$(grep -c 'rear touch 3-0038 off' $W/r/kmsg)" 1/1
# 1b. the rear touch is bound and the unbind does not take (the fake kernel leaves the link): written once, said
mk; ln -s x $D/1-0038; ln -s x $D/3-0038; run
exp "rear still bound: unbind written, warning said" "$(cat $D/unbind)/$(grep -c 'rear touch 3-0038 still bound' $W/r/kmsg)" 3-0038/1
mk; ln -s x $D/1-0038; run >/dev/null
exp "kernel log saved, readable, said" "$(cat $W/r/cache/recovery/a6l_recovery_kmsg)/$(stat -c %a $W/r/cache/recovery/a6l_recovery_kmsg)/$(grep -c 'kernel log saved' $W/r/kmsg)" "line one/644/1"
# 2. front unbound, binds at the third write
mk; : > $W/r/n
( k=0; while [ $k -lt 200 ]; do if [ "$(cat $D/bind)" = 1-0038 ]; then echo x >> $W/r/n; : > $D/bind; [ $(wc -l < $W/r/n) -ge 3 ] && { ln -s x $D/1-0038; exit 0; }; fi; sleep 0.01; k=$((k + 1)); done ) & run; wait
exp "front bound at the third write" "$(grep -c 'front touch 1-0038 bound (bind writes: 3)' $W/r/kmsg)" 1
# 3. front never binds: ten writes, then goes on and still saves the log
mk; run
exp "front never binds: said after 10 writes, log still saved" "$(grep -c 'NOT bound after 10 bind writes' $W/r/kmsg)/$(cat $W/r/cache/recovery/a6l_recovery_kmsg)" "1/line one"
# 4. a log from the visit before is kept as .1; the late save overwrites the first with what came since
mk; ln -s x $D/1-0038; echo old > $W/r/cache/recovery/a6l_recovery_kmsg
( sleep 0.15; echo "line two" >> $W/r/dmesg ) & run; wait
exp "previous log kept as .1, late save has the later lines" "$(cat $W/r/cache/recovery/a6l_recovery_kmsg.1)/$(wc -l < $W/r/cache/recovery/a6l_recovery_kmsg)" old/2
# 5. no driver directory, no /cache/recovery, unwritable kmsg: still exits 0
mk; rm -rf $W/r/sys $W/r/cache/recovery; WAIT=1 run; rc=$?
exp "no driver, no cache: exit 0, both said" "$rc/$(grep -c 'no edt_ft5x06 driver' $W/r/kmsg)/$(grep -c 'kernel log not saved' $W/r/kmsg)" 0/1/1
mk; rm -f $W/r/kmsg; mkdir $W/r/kmsg; ln -s x $D/1-0038; run; exp "kernel log channel unwritable: exit 0, log saved" "$?/$(cat $W/r/cache/recovery/a6l_recovery_kmsg)" "0/line one"
rm -rf $W
echo "A6L_RECOVERY_AUX_SIM $([ $fails = 0 ] && echo PASS || echo FAIL $fails)"; exit $fails
