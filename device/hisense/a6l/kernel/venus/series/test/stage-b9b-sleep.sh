#!/system/bin/sh
# venus-impl stage B9b-SLEEP: system suspend with the prod3 venus modules loaded (after stage-b9b-pc.sh, same boot).
# Case A (keep_on=0, the default): core already cold between sessions -> suspend/resume must not touch it, next session
#   cold-boots. Case B (keep_on=1): pm_runtime_force_suspend takes the COLD path at suspend and force_resume cold-boots
#   at resume. Each case: screen off (keyevent 26), ~60 s wall clock, wake (keyevent 224), suspend counter must grow,
#   1080p encode. Wake source: an RTC alarm 70 s ahead (this script is frozen while the phone is suspended); waits are
#   wall-clock (a plain sleep stops counting during suspend). The screen is allowed to go off only during the cycle.
# Case C (optional, SESSION=1): suspend attempt while a session is open -> venus refuses (-EBUSY) and the suspend aborts
#   cleanly; logged, nothing should hang. Restores firmware_class.path at the end.
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench *.sh 2>/dev/null
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out9b; mkdir -p $O; L=$O/sleep.log; B=$K/venus-enc-bench
P=/sys/module/venus_core/parameters; R=/sys/devices/platform/soc@0/cc00000.video-codec/power/runtime_status
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
enc=""; for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-encoder ] && enc=/dev/${d##*/}; done
[ -n "$enc" ] || { log "FAIL: no encoder node (run stage-b9b-pc.sh first)"; exit 4; }
FWP=/sys/module/firmware_class/parameters/path
[ -e /vendor/firmware/qcom/venus-4.4/venus.mdt ] || { echo -n $K/fw > $FWP; log "firmware path -> kit"; }
FAILS=0
wall_wait() { t_end=$(( $(date +%s) + $1 )); while [ $(date +%s) -lt $t_end ]; do sleep 1; done; }
sleep_cycle() { # label
    s0=$(cat /sys/power/suspend_stats/success 2>/dev/null); f0=$(cat /sys/power/suspend_stats/fail 2>/dev/null)
    log "$1: keep_on=$(cat $P/a6l_keep_on) runtime=$(cat $R) suspends=$s0 fails=$f0; screen off"
    svc power stayon false; settings put global stay_on_while_plugged_in 0
    echo 0 > /sys/class/rtc/rtc0/wakealarm 2>/dev/null; echo +70 > /sys/class/rtc/rtc0/wakealarm 2>/dev/null
    input keyevent 26; wall_wait 60
    input keyevent 224; sleep 3
    svc power stayon true; settings put global stay_on_while_plugged_in 7
    s1=$(cat /sys/power/suspend_stats/success 2>/dev/null); f1=$(cat /sys/power/suspend_stats/fail 2>/dev/null)
    log "$1: woke; suspends $s0 -> $s1, fails $f0 -> $f1, runtime=$(cat $R)"
    $B -D $enc -w 1920 -h 1080 -n 60 -r 30 -b 20000000 -o $O/sleep-$1.h264 > $O/sleep-$1.json 2> $O/sleep-$1.err; rc=$?
    log "$1: encode after sleep rc=$rc $(cat $O/sleep-$1.json)"; [ $rc = 0 ] || FAILS=$((FAILS+1))
}
echo 0 > $P/a6l_keep_on; sleep 4; sleep_cycle A-keepon0
echo 1 > $P/a6l_keep_on; sleep 2; sleep_cycle B-keepon1
echo 0 > $P/a6l_keep_on
if [ "${SESSION:-0}" = 1 ]; then
    log "C: suspend with an open session (paced 1080p, 40 s)"
    ( $B -D $enc -w 1920 -h 1080 -n 1200 -r 30 -p -b 20000000 -o $O/sleep-C.h264 > $O/sleep-C.json 2> $O/sleep-C.err ) & SPID=$!
    sleep 2; echo mem > /sys/power/state 2>>$L; log "C: echo mem returned rc=$? (expected: refused/aborted while encoding)"
    wait $SPID; log "C: session $(cat $O/sleep-C.json)"
fi
dmesg | grep -a -E "A6L venus|qcom-venus|PM: suspend|PM: resume|failed to suspend|cc00000" | tail -120 > $O/sleep-dmesg.txt
echo -n /vendor/firmware > $FWP; log "firmware_class.path restored to $(cat $FWP)"
log "RESULT: $FAILS failed encode(s) after sleep"
