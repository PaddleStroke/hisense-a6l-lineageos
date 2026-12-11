#!/system/bin/sh
# venus-impl stage B5 (venus-core/enc hfi3d: hfi3c + HFI3 skips H264_TRANSFORM_8X8, firmware buffer mode kept, "A6L hfi3d" errors; run ON THE PHONE as root by the attended operator; this agent never ran it).
# Prerequisite: stage A passed = booted boot-venus-cx.img (DTB 209dfd65: &venus okay + CX vote), phone otherwise normal.
# Kit in /data/local/tmp/venus-b/: this script, venus-enc-bench, modules/*.ko, fw/qcom/venus-4.4/venus.{mdt,b00..b04}.
# What it does (bounded, logged to /data/local/tmp/venus-b/out/): guards -> baseline snapshot -> TEMPORARILY points
# firmware_class.path at the kit (restored right after insmod) -> insmod the video stack -> waits for qcom-venus-encoder ->
# runs the encoder benchmarks -> snapshots CX/clock state -> leaves the modules loaded (unload = reboot; rmmod not tested).
# usage: sh stage-b.sh [quick]      quick = 720p MMAP only
set -u
K=/data/local/tmp/venus-b; O=$K/out5; mkdir -p $O; L=$O/stage-b.log
log() { echo "$(date +%T) $*" | tee -a $L; }
snap() { # $1 = label
    { echo "== $1"; cat /sys/kernel/debug/pm_genpd/pm_genpd_summary 2>/dev/null | grep -i -E "^cx|venus|mdss|camss|domain"
      for c in video_core_clk_src video_core_clk video_subcore0_clk; do
          [ -e /sys/kernel/debug/clk/$c/clk_rate ] && echo "$c rate=$(cat /sys/kernel/debug/clk/$c/clk_rate) en=$(cat /sys/kernel/debug/clk/$c/clk_enable_count 2>/dev/null)"; done
      cat /sys/kernel/debug/pm_genpd/cx/current_state /sys/kernel/debug/pm_genpd/cx/perf_state 2>/dev/null
    } >> $O/state.txt 2>&1; }

# --- guards -------------------------------------------------------------------------------------------------------
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
[ "$(tr -d '\0' < /proc/device-tree/soc@0/video-codec@cc00000/status)" = okay ] || { log "FAIL: DT venus not okay (stage A boot image not running)"; exit 3; }
[ -e /proc/device-tree/soc@0/video-codec@cc00000/required-opps ] || log "WARN: DTB without the per-Venus CX vote (status-only variant)"
[ -e /proc/device-tree/soc@0/clock-controller@c8c0000/power-domains ] || log "WARN: mmcc not in the CX domain"
grep -q "^venus_core " /proc/modules && { log "FAIL: venus_core already loaded (unpatched?): reboot (sysrq b) first, the patched venus-core must be the one loaded"; exit 5; }
uname -a >> $L; sha256sum $K/modules/*.ko $K/fw/qcom/venus-4.4/* $K/venus-enc-bench >> $L
snap baseline
dmesg > $O/dmesg-before.txt

# --- firmware path (temporary) + modules ----------------------------------------------------------------------------
FWP=/sys/module/firmware_class/parameters/path
OLD=$(cat $FWP); log "firmware_class.path was '$OLD'"
echo -n $K/fw > $FWP
for m in mc videodev videobuf2-common videobuf2-memops videobuf2-v4l2 videobuf2-dma-contig v4l2-mem2mem venus-core venus-enc; do
    n=$(echo $m | tr - _)
    if grep -q "^$n " /proc/modules; then log "$m already loaded"; continue; fi
    f=$K/modules-hfi3d/$m.ko; [ -e $f ] || f=$K/modules/$m.ko; [ -e $f ] || f=/vendor/lib/modules/$m.ko
    log "insmod $f"; insmod $f || log "insmod $m FAILED rc=$?"
done
# venus-core boots the firmware in probe; wait for the encoder node (child driver venus-enc)
i=0; enc=""
while [ $i -lt 100 ] && [ -z "$enc" ]; do
    for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-encoder ] && enc=/dev/${d##*/}; done
    [ -n "$enc" ] || sleep 0.1; i=$((i+1))
done
echo -n "$OLD" > $FWP; log "firmware_class.path restored to '$(cat $FWP)'"
dmesg > $O/dmesg-after-insmod.txt
grep -a -i -E "venus|qcom-venus|cc00000|mdt|pas|scm|hfi|smmu" $O/dmesg-after-insmod.txt | grep -v "avc:" | tail -40 >> $L
grep -a "A6L hfi3b" $O/dmesg-after-insmod.txt > $O/hfi3b-caps.txt; log "hfi3b diagnostic lines: $(wc -l < $O/hfi3b-caps.txt) (out5/hfi3b-caps.txt)"
for d in /sys/class/video4linux/video*; do echo "${d##*/} $(cat $d/name)" ; done >> $L
[ -n "$enc" ] || { log "FAIL: no qcom-venus-encoder node after $i x0.1s (firmware auth/HFI? see dmesg-after-insmod.txt)"; snap failed; exit 4; }
log "encoder node $enc after ${i}x0.1s"
snap after-probe

# --- benchmarks -----------------------------------------------------------------------------------------------------
B=$K/venus-enc-bench
run() { # label args...
    l=$1; shift
    echo 300 > /sys/module/venus_core/parameters/a6l_hfi_trace 2>/dev/null
    log "bench $l: $* (params keep_on=$(cat /sys/module/venus_core/parameters/a6l_keep_on 2>/dev/null) t8x8=$(cat /sys/module/venus_enc/parameters/a6l_t8x8 2>/dev/null) clk_init=$(cat /sys/module/venus_core/parameters/a6l_clk_init 2>/dev/null))"
    ( sleep 2; snap "during-$l" ) &
    $B -D $enc -o $O/$l.h264 "$@" > $O/$l.json 2> $O/$l.err; rc=$?
    wait
    log "bench $l rc=$rc $(cat $O/$l.json)"; dmesg | grep -a -E "A6L hfi3[cd]" | tail -80 > $O/$l.hfi3c.txt
}
run smoke-hd-mmap -w 1280 -h 720 -n 30 -r 30 -b 12000000
run hd-mmap-max     -w 1280 -h 720  -n 300 -r 30 -b 12000000
[ "${1:-}" = quick ] && { log "quick done"; exit 0; }
run fhd-mmap-max    -w 1920 -h 1080 -n 300 -r 30 -b 20000000
run hd-dmabuf-max   -w 1280 -h 720  -n 300 -r 30 -b 12000000 -d
run fhd-dmabuf-max  -w 1920 -h 1080 -n 300 -r 30 -b 20000000 -d
run fhd-dmabuf-pace -w 1920 -h 1080 -n 600 -r 30 -b 20000000 -d -p
run hd-dmabuf-pace  -w 1280 -h 720  -n 600 -r 30 -b 12000000 -d -p
snap after-bench
dmesg > $O/dmesg-after-bench.txt; grep -a "A6L hfi3b venc" $O/dmesg-after-bench.txt | tail -20 > $O/hfi3b-tryfmt.txt; grep -a -E "A6L hfi3[cd]" $O/dmesg-after-bench.txt > $O/hfi3c-trace.txt
log "done: pull $O (decode check on the host: ffprobe -count_frames on each .h264 must give frames_in)"
