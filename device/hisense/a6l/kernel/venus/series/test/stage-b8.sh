#!/system/bin/sh
# venus-impl stage B8: Stage C PRODUCTION venus modules (stagec/modules = hfi3f fixes, diagnostics off by default). Run ON THE PHONE as root, fresh
# boot (sysrq b first), by the attended operator; this agent never ran it.
# Hang capture, three independent ways:
#  1. $O/steps.txt   - bench step log, write+fsync BEFORE every V4L2 call (survives a hard reset);
#  2. $O/kmsg-live.txt - /dev/kmsg copied by a separate process with fdatasync per record (venus "A6L hfi3e >" markers,
#                      HFI TX/RX trace) - keeps going as long as any CPU still schedules it;
#  3. ramoops        - kernel.printk=8 (markers reach the ramoops console) and soft/hard-lockup + RCU-stall panic, so a
#                      detected lockup reboots by itself; then read /sys/fs/pstore/* from the next boot.
# Stages (each a separate process, 1 s pause after every step, stop at the first failure):
#  1 formats+controls, 2 +REQBUFS, 3 +QBUF/STREAMON capture, 4 +STREAMON output with no frame, 5 one frame + drain.
# usage: sh stage-b6.sh [stages...]   default "1 2 3 4 5 full"   (env SKIP_SCALE=1 / FIXED_FREQ=Hz / SKIP_BW=1 = knobs)
set -u
K=/data/local/tmp/venus-b; O=$K/out8; mkdir -p $O; L=$O/stage-b.log; B=$K/venus-enc-bench
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
P=/sys/module/venus_core/parameters
snap() { { echo "== $1"; grep -E "^cx|^venus|camss_top|mdss" /sys/kernel/debug/pm_genpd/pm_genpd_summary 2>/dev/null
      for c in video_core_clk_src video_core_clk video_subcore0_clk; do
          [ -e /sys/kernel/debug/clk/$c/clk_rate ] && echo "$c rate=$(cat /sys/kernel/debug/clk/$c/clk_rate) en=$(cat /sys/kernel/debug/clk/$c/clk_enable_count 2>/dev/null)"; done
    } >> $O/state.txt 2>&1; sync; }

[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
[ "$(tr -d '\0' < /proc/device-tree/soc@0/video-codec@cc00000/status)" = okay ] || { log "FAIL: DT venus not okay"; exit 3; }
grep -q "^venus_core " /proc/modules && { log "FAIL: venus_core already loaded: reboot (sysrq b) first"; exit 5; }
uname -a >> $L; sha256sum $K/modules-prod/*.ko $B >> $L

# --- hang capture setup ---------------------------------------------------------------------------------------------
mountpoint -q /sys/fs/pstore 2>/dev/null || mount -t pstore pstore /sys/fs/pstore 2>/dev/null
log "pstore now: $(ls /sys/fs/pstore 2>/dev/null | tr '\n' ' ') ramoops: $(dmesg | grep -i -m2 ramoops | tr '\n' ' ')"
OLDPRINTK=$(cat /proc/sys/kernel/printk)
: # printk left as is (console flood tripped softlockup panic)
for f in softlockup_panic hardlockup_panic panic_on_rcu_stall softlockup_all_cpu_backtrace hardlockup_all_cpu_backtrace; do
    [ -e /proc/sys/kernel/$f ] && echo 1 > /proc/sys/kernel/$f && log "kernel.$f=1"; done
echo 5 > /proc/sys/kernel/panic; echo 1 > /proc/sys/kernel/sysrq
$B -K $O/kmsg-live.txt & KPID=$!
log "kmsg logger pid $KPID; printk was '$OLDPRINTK'"

# --- modules ----------------------------------------------------------------------------------------------------------
FWP=/sys/module/firmware_class/parameters/path; OLD=$(cat $FWP); echo -n $K/fw > $FWP
for m in mc videodev videobuf2-common videobuf2-memops videobuf2-v4l2 videobuf2-dma-contig v4l2-mem2mem venus-core venus-enc; do
    grep -q "^$(echo $m | tr - _) " /proc/modules && continue
    f=$K/modules-prod/$m.ko; [ -e $f ] || f=$K/modules/$m.ko; [ -e $f ] || f=/vendor/lib/modules/$m.ko
    log "insmod $f"; insmod $f || log "insmod $m FAILED rc=$?"
done
i=0; enc=""
while [ $i -lt 100 ] && [ -z "$enc" ]; do
    for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-encoder ] && enc=/dev/${d##*/}; done
    [ -n "$enc" ] || sleep 0.1; i=$((i+1))
done
echo -n "$OLD" > $FWP
[ -n "$enc" ] || { log "FAIL: no encoder node"; kill $KPID; exit 4; }
[ -n "${SKIP_SCALE:-}" ] && echo 1 > $P/a6l_skip_scale
[ -n "${FIXED_FREQ:-}" ] && echo $FIXED_FREQ > $P/a6l_fixed_freq
[ -n "${SKIP_BW:-}" ] && echo 1 > $P/a6l_skip_bw
log "encoder $enc; knobs: skip_scale=$(cat $P/a6l_skip_scale) fixed_freq=$(cat $P/a6l_fixed_freq) skip_bw=$(cat $P/a6l_skip_bw) keep_on=$(cat $P/a6l_keep_on) clk_init=$(cat $P/a6l_clk_init)"
snap after-probe

# --- bisect -----------------------------------------------------------------------------------------------------------
rearm() { echo 600 > $P/a6l_marks; echo 300 > $P/a6l_hfi_trace; }
STAGES=${*:-"1 2 3 4 5 full"}
for S in $STAGES; do
    rearm
    if [ "$S" = full ]; then
        for spec in "smoke-hd:-w 1280 -h 720 -n 30" "hd-mmap:-w 1280 -h 720 -n 300" "fhd-mmap:-w 1920 -h 1080 -n 300 -b 20000000" \
                    "fhd-dmabuf:-w 1920 -h 1080 -n 300 -b 20000000 -d" "fhd-dmabuf-pace:-w 1920 -h 1080 -n 600 -b 20000000 -d -p"; do
            n=${spec%%:*}; a=${spec#*:}; rearm
            log "full run $n: $a"
            ( sleep 3; snap "during-$n" ) &
            $B -D $enc -L $O/steps.txt -r 30 -b 12000000 $a -o $O/$n.h264 > $O/$n.json 2> $O/$n.err; rc=$?
            sleep 5; log "full run $n rc=$rc $(cat $O/$n.json)"
            : # B7: keep going; an EOS failure is reported as eos=error, encoded frames still count
        done
        continue
    fi
    log "stage $S start"
    ( sleep 4; snap "during-stage$S" ) & SNAPPID=$!
    $B -D $enc -S $S -P 1000 -L $O/steps.txt -w 1280 -h 720 -n 30 -r 30 -b 12000000 -o $O/stage$S.h264 > $O/stage$S.json 2> $O/stage$S.err
    rc=$?; wait $SNAPPID 2>/dev/null
    log "stage $S rc=$rc $(cat $O/stage$S.json) err: $(tail -2 $O/stage$S.err | tr '\n' ' ')"
    [ $rc = 0 ] || [ "$S" = 5 ] || break
    sleep 2
done
snap end
dmesg > $O/dmesg-end.txt
kill $KPID 2>/dev/null
echo "$OLDPRINTK" > /proc/sys/kernel/printk
for f in softlockup_panic hardlockup_panic panic_on_rcu_stall; do [ -e /proc/sys/kernel/$f ] && echo 0 > /proc/sys/kernel/$f; done
log "done (pull $O; after a hang + reboot also pull /sys/fs/pstore/*)"
