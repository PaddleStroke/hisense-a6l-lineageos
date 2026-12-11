#!/system/bin/sh
# venus-impl stage B9b-PC: COLD power cycle, prod3 (stale ARG0 cleared before the re-boot; strict init wait; retry) (venus prod3: a6l_cold_pc=1, a6l_keep_on=0 default). Run ON THE PHONE as root on a
# FRESH boot (sysrq b first: an older venus_core must not be loaded). This agent never ran it.
# Firmware: the cold resume reloads venus.mdt/.bNN on every session open; if the vendor image has no
# /vendor/firmware/qcom/venus-4.4 yet, firmware_class.path points at the kit for the WHOLE test (restored at the end).
# Sequence: load modules (probe boots warm, then the core cold-suspends right away since keep_on=0) -> 3 x {session:
# 30-frame 720p encode, then idle 4 s: core must be "suspended" (cold) between sessions} -> 1080p 300 frames -> two
# overlapping opens (second session while the first is open: core must stay on) -> keep_on=1 -> keep_on=0 -> one more.
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench *.sh 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out9b; mkdir -p $O; L=$O/pc.log; B=$K/venus-enc-bench
P=/sys/module/venus_core/parameters; R=/sys/devices/platform/soc@0/cc00000.video-codec/power/runtime_status
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
snap() { { echo "== $1 runtime=$(cat $R 2>/dev/null)"; grep -E "^cx|^venus" /sys/kernel/debug/pm_genpd/pm_genpd_summary 2>/dev/null
      for c in video_core_clk_src video_core_clk; do [ -e /sys/kernel/debug/clk/$c/clk_rate ] && echo "$c rate=$(cat /sys/kernel/debug/clk/$c/clk_rate) en=$(cat /sys/kernel/debug/clk/$c/clk_enable_count 2>/dev/null)"; done
    } >> $O/state.txt 2>&1; sync; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
# --- common preamble (b9b) -------------------------------------------------------------------------------------------
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null   # screen timeout is 120 s
unload_venus() { # round 13+: modules may be auto-loaded from /vendor (persist.vendor.a6l.venus=1) - replace them by prod3
    grep -q "^venus_core " /proc/modules || return 0
    if [ "$(cat /sys/module/venus_core/srcversion 2>/dev/null)" = "$(modinfo -F srcversion $K/modules-prod3/venus-core.ko 2>/dev/null)" ]        && [ -n "$(modinfo -F srcversion $K/modules-prod3/venus-core.ko 2>/dev/null)" ]; then log "prod3 venus_core already loaded"; return 0; fi
    log "unloading the loaded venus modules (stop the V4L2 Codec2 HAL first)"
    stop android-hardware-media-c2-v4l2-hal 2>/dev/null; sleep 1
    for m in venus_enc venus_dec venus_core; do grep -q "^$m " /proc/modules && { rmmod $m && log "rmmod $m ok" || { log "FAIL: rmmod $m (reboot with persist.vendor.a6l.venus=0, then rerun)"; exit 6; }; }; done
    UNLOADED=1
}
unload_venus
uname -a >> $L; sha256sum $K/modules-prod3/*.ko $B >> $L
$B -K $O/kmsg-live.txt & KPID=$!
echo 400 > /sys/module/venus_core/parameters/a6l_hfi_trace 2>/dev/null
FWP=/sys/module/firmware_class/parameters/path; OLD=$(cat $FWP)
if [ -e /vendor/firmware/qcom/venus-4.4/venus.mdt ]; then log "firmware: vendor copy present, path unchanged ($OLD)"
else echo -n $K/fw > $FWP; log "firmware: no vendor copy -> firmware_class.path=$K/fw for the whole test"; fi
for m in mc videodev videobuf2-common videobuf2-memops videobuf2-v4l2 videobuf2-dma-contig v4l2-mem2mem venus-core venus-enc; do
    grep -q "^$(echo $m | tr - _) " /proc/modules && continue
    f=$K/modules-prod3/$m.ko; [ -e $f ] || f=$K/modules/$m.ko; [ -e $f ] || f=/vendor/lib/modules/$m.ko
    log "insmod $f"; insmod $f || log "insmod $m FAILED rc=$?"
done
i=0; enc=""
while [ $i -lt 100 ] && [ -z "$enc" ]; do
    for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-encoder ] && enc=/dev/${d##*/}; done
    [ -n "$enc" ] || sleep 0.1; i=$((i+1))
done
[ -n "$enc" ] || { log "FAIL: no encoder node"; echo -n "$OLD" > $FWP; kill $KPID; exit 4; }
echo 400 > $P/a6l_hfi_trace; log "encoder $enc; keep_on=$(cat $P/a6l_keep_on) cold_pc=$(cat $P/a6l_cold_pc)"
sleep 3; snap after-probe; log "runtime after probe: $(cat $R) (expect suspended)"
FAILS=0
enc_run() { # name args
    n=$1; shift
    $B -D $enc -L $O/steps.txt -r 30 "$@" -o $O/$n.h264 > $O/$n.json 2> $O/$n.err; rc=$?
    log "$n rc=$rc $(cat $O/$n.json) $(grep -v '^\[' $O/$n.err | tail -1)"; [ $rc = 0 ] || FAILS=$((FAILS+1))
}
for k in 1 2 3; do
    enc_run cold$k -w 1280 -h 720 -n 30 -b 12000000
    sleep 4; snap after-cold$k; log "runtime after session $k: $(cat $R) (expect suspended)"
done
enc_run cold-fhd -w 1920 -h 1080 -n 300 -b 20000000
sleep 4; log "runtime after fhd: $(cat $R)"
# overlapping sessions: the second open must not find a powered-off core
( $B -D $enc -r 30 -w 1280 -h 720 -n 300 -b 12000000 -o $O/overlap-a.h264 > $O/overlap-a.json 2> $O/overlap-a.err ) & APID=$!
sleep 1
enc_run overlap-b -w 1280 -h 720 -n 60 -b 12000000
wait $APID; log "overlap-a $(cat $O/overlap-a.json)"
sleep 4; log "runtime after overlap: $(cat $R)"
echo 1 > $P/a6l_keep_on; sleep 1; log "keep_on=1: runtime $(cat $R) (expect active)"
enc_run keepon -w 1280 -h 720 -n 30 -b 12000000
echo 0 > $P/a6l_keep_on; sleep 4; log "keep_on=0: runtime $(cat $R) (expect suspended)"
enc_run cold-final -w 1280 -h 720 -n 30 -b 12000000
dmesg | grep -a -E "A6L venus|A6L hfi3c|qcom-venus" | tail -150 > $O/pc-dmesg.txt
log "cold resume times: $(grep -a -o 'cold resume #[0-9]: boot [-0-9]* resume [-0-9]* init [-0-9]* in [0-9]* ms' $O/pc-dmesg.txt | tr '\n' ';')"
log "RESULT: $FAILS failed run(s); firmware_class.path stays '$(cat $FWP)' (restored by stage-b9-sleep.sh / reboot)"
kill $KPID 2>/dev/null
[ -n "${UNLOADED:-}" ] && start android-hardware-media-c2-v4l2-hal 2>/dev/null
[ -e /vendor/firmware/qcom/venus-4.4/venus.mdt ] || log "NOTE: firmware path left at the kit so sleep/resume can reload; run stage-b9-sleep.sh next"
