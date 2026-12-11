#!/system/bin/sh
# venus-impl stage B10-DEC: Venus hardware DECODER with the prod4 modules (= prod3 + HFI3 decoder fixes: real-buffer EOS,
# balanced runtime PM). Run ON THE PHONE as root (round 13e or later; this agent never ran it).
# - replaces loaded venus modules by prod4 (stops the V4L2 Codec2 HAL around the swap, restarts it at the end)
# - decodes 6 streams (dec/ = Venus-encoded camera clip 720p30 High 12 Mb/s, synthetic 1080p30 High with and without B
#   frames, HEVC Main 1080p, VP9 and VP8 720p) and compares the MD5 of the visible NV12 frames with ffmpeg's
#   (dec/reference.txt, computed on the host: ffmpeg -i X -f rawvideo -pix_fmt nv12 - | md5sum)
# - cold cycle: the core must be runtime-"suspended" (firmware off) between decodes, and decode+encode must coexist.
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench venus-dec-bench *.sh 2>/dev/null
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out10; mkdir -p $O; L=$O/dec.log; D=$K/dec
R=/sys/devices/platform/soc@0/cc00000.video-codec/power/runtime_status
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
uname -a >> $L; sha256sum $K/modules-prod4/*.ko $K/venus-dec-bench $K/venus-enc-bench >> $L
( cd $D && sha256sum -c SHA256SUMS ) >> $L 2>&1 || { log "FAIL: test streams corrupted"; exit 3; }
$K/venus-enc-bench -K $O/kmsg-live.txt & KPID=$!

# --- modules: prod4 core/enc/dec ---
want=$(modinfo -F srcversion $K/modules-prod4/venus-dec.ko 2>/dev/null)
if [ "$(cat /sys/module/venus_dec/srcversion 2>/dev/null)" != "$want" ] || [ -z "$want" ]; then
    stop android-hardware-media-c2-v4l2-hal 2>/dev/null; sleep 1; STOPPED=1
    for m in venus_dec venus_enc venus_core; do grep -q "^$m " /proc/modules && { rmmod $m && log "rmmod $m" || { log "FAIL: rmmod $m (reboot with persist.vendor.a6l.venus=0)"; exit 6; }; }; done
    for m in mc videodev videobuf2-common videobuf2-memops videobuf2-v4l2 videobuf2-dma-contig v4l2-mem2mem venus-core venus-enc venus-dec; do
        grep -q "^$(echo $m | tr - _) " /proc/modules && continue
        f=$K/modules-prod4/$m.ko; [ -e $f ] || f=$K/modules/$m.ko; [ -e $f ] || f=/vendor/lib/modules/$m.ko
        log "insmod $f"; insmod $f || log "insmod $m FAILED rc=$?"
    done
fi
[ -e /vendor/firmware/qcom/venus-4.4/venus.mdt ] || echo -n $K/fw > /sys/module/firmware_class/parameters/path
dec=""; enc=""; i=0
while [ $i -lt 50 ] && { [ -z "$dec" ] || [ -z "$enc" ]; }; do
    for d in /sys/class/video4linux/video*; do
        case "$(cat $d/name 2>/dev/null)" in qcom-venus-decoder) dec=/dev/${d##*/};; qcom-venus-encoder) enc=/dev/${d##*/};; esac
    done; [ -n "$dec" ] && [ -n "$enc" ] || sleep 0.1; i=$((i+1))
done
[ -n "$dec" ] || { log "FAIL: no qcom-venus-decoder node"; kill $KPID; exit 4; }
chown media:camera $dec $enc 2>/dev/null; chmod 0660 $dec $enc 2>/dev/null
log "decoder $dec encoder $enc; keep_on=$(cat /sys/module/venus_core/parameters/a6l_keep_on) runtime=$(cat $R)"
echo 300 > /sys/module/venus_core/parameters/a6l_hfi_trace

FAILS=0
for f in cam720-high.h264 syn1080-high.h264 syn1080-high-bframes.h264 syn1080-main.hevc syn720.vp9.ivf syn720.vp8.ivf; do
    ref=$(grep "^$f " $D/reference.txt | sed 's/.*md5_nv12 //'); nref=$(grep "^$f " $D/reference.txt | sed 's/.*,\([0-9]*\)  md5.*/\1/')
    sleep 3; log "$f: runtime before = $(cat $R) (expect suspended)"
    ./venus-dec-bench -D $dec -i $D/$f -L $O/steps.txt > $O/$f.json 2> $O/$f.err; rc=$?
    md5=$(sed 's/.*"md5_nv12":"\([0-9a-f]*\)".*/\1/' $O/$f.json); fr=$(sed 's/.*"frames":\([0-9]*\).*/\1/' $O/$f.json)
    if [ "$md5" = "$ref" ]; then v="MD5 MATCH"; else v="MD5 MISMATCH (ref $ref, frames ref $nref)"; FAILS=$((FAILS+1)); fi
    [ $rc = 0 ] || FAILS=$((FAILS+1))
    log "$f rc=$rc $v $(cat $O/$f.json)"
done
# decode and encode at the same time (two sessions on the core)
( ./venus-enc-bench -D $enc -w 1280 -h 720 -n 150 -r 30 -b 12000000 -o $O/concurrent-enc.h264 > $O/concurrent-enc.json 2> $O/concurrent-enc.err ) & EPID=$!
./venus-dec-bench -D $dec -i $D/syn1080-high.h264 > $O/concurrent-dec.json 2> $O/concurrent-dec.err; rc=$?
wait $EPID; log "concurrent: dec rc=$rc $(cat $O/concurrent-dec.json)"; log "concurrent: enc $(cat $O/concurrent-enc.json)"
grep -q '"pass":true' $O/concurrent-enc.json || FAILS=$((FAILS+1)); [ $rc = 0 ] || FAILS=$((FAILS+1))
sleep 4; log "runtime after all: $(cat $R) (expect suspended)"
dmesg | grep -a -E "A6L venus|A6L prod4|A6L hfi3|qcom-venus|underflow" | tail -200 > $O/dec-dmesg.txt
[ -n "${STOPPED:-}" ] && start android-hardware-media-c2-v4l2-hal 2>/dev/null
kill $KPID 2>/dev/null
log "RESULT: $FAILS failure(s)"
