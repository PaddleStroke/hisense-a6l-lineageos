#!/system/bin/sh
# venus-impl: short sleep test with the Venus modules loaded (after stage-b2.sh passed). Screen off (keyevent 26),
# ~60 s idle, wake (KEYCODE_WAKEUP), then a 30-frame 1080p smoke encode. Logs suspend counters before/after.
K=/data/local/tmp/venus-b; O=$K/out2; mkdir -p $O; L=$O/sleep.log
log() { echo "$(date +%T) $*" | tee -a $L; }
enc=""; for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-encoder ] && enc=/dev/${d##*/}; done
[ -n "$enc" ] || { log "FAIL: no encoder node"; exit 4; }
log "before: $(cat /sys/power/suspend_stats/success 2>/dev/null) suspends, wakeup_count $(cat /sys/power/wakeup_count)"
input keyevent 26; log "screen off"; sleep 60
input keyevent 224; sleep 3; log "wake"
log "after: $(cat /sys/power/suspend_stats/success 2>/dev/null) suspends (fail $(cat /sys/power/suspend_stats/fail 2>/dev/null))"
dmesg | grep -i -E "venus|PM: suspend|PM: resume|Freezing|qcom-venus" | tail -20 >> $L
$K/venus-enc-bench -D $enc -w 1920 -h 1080 -n 30 -r 30 -b 20000000 -o $O/after-sleep.h264 > $O/after-sleep.json 2> $O/after-sleep.err
log "after-sleep bench rc=$? $(cat $O/after-sleep.json)"
