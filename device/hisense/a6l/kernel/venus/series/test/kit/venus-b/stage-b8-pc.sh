#!/system/bin/sh
# venus-impl stage B8-PC (OPTIONAL, after stage-b8.sh passed, same boot): power-collapse experiment with the production
# venus-core. keep_on=0 drops the probe-time PM reference: the core power-collapses when no session is open and must
# resume (TZ set_remote_state + venus_run) at the next open - the path whose SESSION_INIT timed out in hfi3c (6 Oct).
# Re-arms the HFI trace so the suspend/resume logs show which half fails. Ends with keep_on=1 (core resumed, kept on).
K=/data/local/tmp/venus-b; O=$K/out8; mkdir -p $O; L=$O/pc.log; B=$K/venus-enc-bench; P=/sys/module/venus_core/parameters
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
enc=""; for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-encoder ] && enc=/dev/${d##*/}; done
[ -n "$enc" ] || { log "FAIL: no encoder node"; exit 4; }
echo 200 > $P/a6l_hfi_trace
log "keep_on was $(cat $P/a6l_keep_on); setting 0"
echo 0 > $P/a6l_keep_on; sleep 3
log "runtime status: $(cat /sys/devices/platform/soc@0/cc00000.video-codec/power/runtime_status)"
$B -D $enc -L $O/pc-steps.txt -w 1280 -h 720 -n 30 -r 30 -o $O/pc-smoke.h264 > $O/pc-smoke.json 2> $O/pc-smoke.err
log "smoke after power collapse rc=$? $(cat $O/pc-smoke.json) $(tail -1 $O/pc-smoke.err)"
sleep 3; log "runtime status after the session: $(cat /sys/devices/platform/soc@0/cc00000.video-codec/power/runtime_status)"
$B -D $enc -w 1280 -h 720 -n 30 -r 30 -o $O/pc-smoke2.h264 > $O/pc-smoke2.json 2> $O/pc-smoke2.err
log "second session (second collapse/resume) rc=$? $(cat $O/pc-smoke2.json)"
echo 1 > $P/a6l_keep_on; log "keep_on back to $(cat $P/a6l_keep_on)"
dmesg | grep -a -E "A6L (hfi3c|venus)|qcom-venus" | tail -120 > $O/pc-dmesg.txt
log "done: pull $O (pc.log, pc-*.json/err, pc-dmesg.txt)"
