#!/system/bin/sh
# venus-impl stage B10b-DEC: Venus hardware DECODER throughput + correctness with venus-dec-bench v2 and prod5b modules.
# prod5b venus-core = prod4 + per-frame clock/bandwidth traces off (a6l_pm_trace=0), clock capped at the CX NOM vote
# (404 MHz, one KERN_INFO line per change), and a clean rmmod/insmod: probe always boots cold (ARG0/CTRL_INIT cleared,
# never the warm resume), remove = cold shutdown without a firmware boot. venus-enc/venus-dec = prod4 (bit-identical).
# Run ON THE PHONE as root (never run by the agent). Works on both kinds of boot:
#  - persist.vendor.a6l.venus=0 (nothing loaded): phase 0 is skipped, prod5b is insmod'ed fresh  <- recommended
#  - venus=1 (ROM modules loaded): phase 0 A/B on the loaded core, then live swap. The OLD core's remove() runs there
#    (b10: re-insmod after a used prod3/prod4 core gave probe -110 with the old probe; prod5b's probe clears ARG0 and
#    boots cold, so it should now succeed - if not, the script stops: reboot with venus=0 and rerun)
# Phases:
#  0. (venus=1 boot only) loaded core, 1080p -N: per-frame printk cost (t_qbuf_s = time inside QBUF)
#  1. prod5b in (HAL stopped while modules change, restarted at the end)
#  2. throughput: every stream with -N (no CPU readback): MMAP capture, then DMABUF capture (Codec2's path)
#  3. correctness: every stream with -d (cached DMABUF readback) + MD5 vs ffmpeg + expected frames + SPS crop;
#     one MMAP verify run for the readback-cost comparison
#  4. decode (-N) and encode at the same time
#  5. prod5b remove/re-probe: rmmod+insmod with the core cold-suspended, then with the firmware running (keep_on=1),
#     a decode after each
# No /dev/kmsg logger (it fdatasync'ed every record, 9 times per decoded frame with prod4).
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench venus-dec-bench *.sh 2>/dev/null
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out10b; mkdir -p $O; L=$O/dec.log; D=$K/dec; S=$O/summary.txt; M=$K/modules-prod5b
R=/sys/devices/platform/soc@0/cc00000.video-codec/power/runtime_status
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
uname -a >> $L; sha256sum $M/*.ko $K/venus-dec-bench $K/venus-enc-bench >> $L
( cd $D && sha256sum -c SHA256SUMS ) >> $L 2>&1 || { log "FAIL: test streams corrupted"; exit 3; }
{ echo "cmdline: $(cat /proc/cmdline)"; echo "printk: $(cat /proc/sys/kernel/printk)"; echo "consoles:"; cat /proc/consoles
  echo "persist.vendor.a6l.venus=$(getprop persist.vendor.a6l.venus) dec=$(getprop persist.vendor.a6l.venus.dec)"
  for p in /sys/devices/system/cpu/cpufreq/policy*; do echo "$p: gov $(cat $p/scaling_governor 2>/dev/null) cur $(cat $p/scaling_cur_freq 2>/dev/null) min $(cat $p/scaling_min_freq 2>/dev/null) max $(cat $p/scaling_max_freq 2>/dev/null) hw_max $(cat $p/cpuinfo_max_freq 2>/dev/null)"; done
  echo "devfreq:"; for p in /sys/class/devfreq/*; do echo "$p: $(cat $p/governor 2>/dev/null) cur $(cat $p/cur_freq 2>/dev/null)"; done
  echo "modules:"; grep -E "^venus|^v4l2_mem2mem|^videobuf2" /proc/modules
} >> $O/system.txt 2>&1
ls /sys/devices/system/cpu/cpufreq >/dev/null 2>&1 || echo "no cpufreq policies (CPUs at the bootloader clock?)" >> $O/system.txt

find_nodes() {
    dec=""; enc=""; i=0
    while [ $i -lt 50 ] && { [ -z "$dec" ] || [ -z "$enc" ]; }; do
        for d in /sys/class/video4linux/video*; do
            case "$(cat $d/name 2>/dev/null)" in qcom-venus-decoder) dec=/dev/${d##*/};; qcom-venus-encoder) enc=/dev/${d##*/};; esac
        done; [ -n "$dec" ] && [ -n "$enc" ] || sleep 0.1; i=$((i+1))
    done
    [ -n "$dec" ] && chown media:camera $dec $enc 2>/dev/null && chmod 0660 $dec $enc 2>/dev/null
}
stop_hal() { [ -n "${STOPPED:-}" ] && return; stop android-hardware-media-c2-v4l2-hal 2>/dev/null; sleep 1; STOPPED=1; }
rm_venus() {   # rmmod venus_dec/enc/core if loaded; 0 = all gone
    for m in venus_dec venus_enc venus_core; do
        grep -q "^$m " /proc/modules || continue
        rmmod $m && log "rmmod $m" || { log "FAIL: rmmod $m"; return 1; }
    done
}
ins_prod5b() {  # insmod dependencies (if missing) + prod5b core/enc/dec; 0 = decoder node present
    for m in mc videodev videobuf2-common videobuf2-memops videobuf2-v4l2 videobuf2-dma-contig v4l2-mem2mem venus-core venus-enc venus-dec; do
        grep -q "^$(echo $m | tr - _) " /proc/modules && continue
        f=$M/$m.ko; [ -e $f ] || f=$K/modules/$m.ko; [ -e $f ] || f=/vendor/lib/modules/$m.ko
        insmod $f; r=$?; log "insmod $f rc=$r"
    done
    find_nodes
    [ -n "$dec" ] || { dmesg | grep -a -E "qcom-venus|A6L venus" | tail -40 >> $L; return 1; }
}
ref_md5() { grep "^$1 " $D/reference.txt | sed 's/.*md5_nv12 //'; }
ref_n() { grep "^$1 " $D/reference.txt | sed 's/.*,\([0-9]*\)  md5.*/\1/'; }
field() { sed "s/.*\"$2\":\"*\([^,\"}]*\)\"*.*/\1/" $1; }
FAILS=0
# run <tag> <file> <bench args...>: one decode, one summary line
run() {
    tag=$1; f=$2; shift 2
    sleep 2; ./venus-dec-bench -D $dec -i $D/$f -L $O/steps.txt "$@" > $O/$tag-$f.json 2> $O/$tag-$f.err; rc=$?
    j=$O/$tag-$f.json
    printf "%-10s %-26s rc=%s pass=%s frames=%s/%s fps=%s fps_steady=%s qbuf_s=%s dqbuf_s=%s copy_s=%s md5_s=%s sync_s=%s cpu_s=%s crop=%s(%s) empty=%s err=%s eos=%s why=%s\n" \
        $tag $f $rc "$(field $j pass)" "$(field $j frames)" "$(field $j expected)" "$(field $j fps)" "$(field $j fps_steady)" \
        "$(field $j t_qbuf_s)" "$(field $j t_dqbuf_s)" "$(field $j t_copy_s)" "$(field $j t_md5_s)" "$(field $j t_sync_s)" \
        "$(field $j cpu_s)" "$(field $j crop)" "$(field $j crop_src)" "$(field $j empty_bufs)" "$(field $j error_bufs)" \
        "$(field $j eos)" "$(field $j why)" | tee -a $S >> $L
    return $rc
}
STREAMS="cam720-high.h264 syn1080-high.h264 syn1080-high-bframes.h264 syn1080-main.hevc syn720.vp9.ivf syn720.vp8.ivf"
want=$(modinfo -F srcversion $M/venus-core.ko 2>/dev/null)

# --- phase 0: loaded core (venus=1 boot only) ---
if grep -q "^venus_core " /proc/modules; then
    find_nodes
    if [ -z "$dec" ] && ! grep -q "^venus_dec " /proc/modules; then
        # dec=0: no venus-dec yet. prod5b's venus-dec.ko is bit-identical to prod4's and matches the prod3/prod4 core.
        insmod $M/venus-dec.ko && log "phase 0: insmod venus-dec on the loaded core"
        find_nodes
    fi
    if [ -n "$dec" ] && [ "$(cat /sys/module/venus_core/srcversion 2>/dev/null)" != "$want" ]; then
        log "phase 0: loaded venus_core srcversion $(cat /sys/module/venus_core/srcversion) (prod5b = $want)"
        run p0-loaded syn1080-high.h264 -N
        run p0-loaded cam720-high.h264 -N
    fi
else
    log "phase 0 skipped: no venus module loaded (venus=0 boot) - prod5b goes in fresh"
fi

# --- phase 1: prod5b ---
if [ "$(cat /sys/module/venus_core/srcversion 2>/dev/null)" != "$want" ] || [ -z "$want" ]; then
    stop_hal
    LIVE=$(grep -c "^venus_core " /proc/modules)
    rm_venus || { log "FAIL: could not unload the old modules (reboot with persist.vendor.a6l.venus=0 and rerun)"; exit 6; }
    [ -e /vendor/firmware/qcom/venus-4.4/venus.mdt ] || echo -n $K/fw > /sys/module/firmware_class/parameters/path
    if ! ins_prod5b; then
        if [ "$LIVE" = 1 ]; then log "FAIL: prod5b probe failed after the live swap from the old core (see dec.log dmesg) - reboot with persist.vendor.a6l.venus=0 and rerun"
        else log "FAIL: prod5b probe failed on a fresh load (see dec.log dmesg)"; fi
        exit 4
    fi
    [ "$LIVE" = 1 ] && log "live swap from the old core OK (prod5b cold probe)"
fi
find_nodes
[ -n "$dec" ] || { log "FAIL: no qcom-venus-decoder node"; exit 4; }
log "prod5b: decoder $dec encoder $enc; srcversion $(cat /sys/module/venus_core/srcversion) pm_trace=$(cat /sys/module/venus_core/parameters/a6l_pm_trace) max_freq=$(cat /sys/module/venus_core/parameters/a6l_max_freq) runtime=$(cat $R)"

# --- phase 2: throughput (no readback) ---
for f in $STREAMS; do run N-mmap $f -N -e $(ref_n $f); done
for f in $STREAMS; do run N-dmabuf $f -N -d -e $(ref_n $f); done

# --- phase 3: correctness (cached DMABUF readback + MD5 + crop), and one MMAP readback run ---
for f in $STREAMS; do run verify $f -d -e $(ref_n $f) -m $(ref_md5 $f) || FAILS=$((FAILS+1)); done
run verify-mm syn1080-high.h264 -e $(ref_n syn1080-high.h264) -m $(ref_md5 syn1080-high.h264) || FAILS=$((FAILS+1))

# --- phase 4: decode + encode together ---
( ./venus-enc-bench -D $enc -w 1280 -h 720 -n 150 -r 30 -b 12000000 -o $O/concurrent-enc.h264 > $O/concurrent-enc.json 2> $O/concurrent-enc.err ) & EPID=$!
run concurrent syn1080-high.h264 -N -e $(ref_n syn1080-high.h264); rc=$?
wait $EPID; log "concurrent: enc $(cat $O/concurrent-enc.json)"
grep -q '"pass":true' $O/concurrent-enc.json || FAILS=$((FAILS+1)); [ $rc = 0 ] || FAILS=$((FAILS+1))
sleep 4; log "runtime after all: $(cat $R) (expect suspended)"
fs=$(field $O/N-dmabuf-syn1080-high.h264.json fps_steady); fs2=$(field $O/N-dmabuf-syn1080-main.hevc.json fps_steady)

# --- phase 5: prod5b remove / re-probe ---
stop_hal
for cyc in cold running; do
    if [ $cyc = running ]; then echo 1 > /sys/module/venus_core/parameters/a6l_keep_on; sleep 1; else sleep 4; fi
    log "reprobe ($cyc): runtime before rmmod = $(cat $R)"
    if rm_venus && ins_prod5b; then
        log "reprobe ($cyc): probe OK, runtime $(cat $R)"
        run reprobe-$cyc cam720-high.h264 -N -e $(ref_n cam720-high.h264) || FAILS=$((FAILS+1))
    else
        log "FAIL: reprobe ($cyc) - reboot with persist.vendor.a6l.venus=0 before the next test"; FAILS=$((FAILS+1)); break
    fi
done

# --- verdict ---
log "1080p decode throughput (DMABUF, no readback): H.264 $fs fps, HEVC $fs2 fps (target >= 30)"
case "$fs" in [3-9][0-9].*|[1-9][0-9][0-9]*) log "THROUGHPUT OK (H.264 1080p)";; *) log "THROUGHPUT LOW (H.264 1080p)"; FAILS=$((FAILS+1));; esac
dmesg | grep -a -E "A6L venus|A6L prod|qcom-venus|underflow|HW is overloaded" | tail -300 > $O/dec-dmesg.txt
grep -a "core clock" $O/dec-dmesg.txt | tail -20 >> $L
[ -n "${STOPPED:-}" ] && start android-hardware-media-c2-v4l2-hal 2>/dev/null
cat $S
log "RESULT: $FAILS failure(s)"
