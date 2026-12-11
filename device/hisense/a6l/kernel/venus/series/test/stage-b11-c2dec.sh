#!/system/bin/sh
# venus-impl stage B11-C2DEC: hardware decoding through the REAL Codec2 stack, no user needed (run as root from adb).
# Round 17: Glimpse/ExoPlayer playback via c2.v4l2.avc.decoder failed at start: "V4L2Decoder: ioctl() failed:
# VIDIOC_G_FMT" (setupInitialOutput() asks the CAPTURE format before any bitstream; venus-dec refuses until the
# headers are parsed). Patch 0007 (libv4l2_codec2_v4l2.so) runs the classic stateful flow for such drivers.
# Steps (round 17 or later, prod5c core; persist.vendor.a6l.venus.dec may be 0 - the script loads venus-dec itself):
#  1. driver level, Codec2 ioctl order: venus-dec-bench -C (S_FMT OUTPUT 0x0/16 MB, 16 DMABUF inputs, STREAMON before
#     input, early CAPTURE G_FMT probe, DMABUF capture) on the 720p camera clip and 1080p H.264, MD5 vs ffmpeg
#  2. "stock": the installed HAL (round 17, 0001-0006): c2-dec-test -n c2.v4l2.avc.decoder  -> expected to fail (G_FMT)
#  3. "p7": libv4l2_codec2_v4l2.so with 0007 bind-mounted over /vendor/lib64 (nothing written to /vendor), HAL and
#     mediaserver restarted: c2-dec-test on every stream, by name and by MIME type (rank), with csd-0/1 like
#     ExoPlayer (-s) and in-band; software decoder as the MD5 control
#  4. encoder through Codec2: screenrecord 5 s, logcat must show c2.v4l2.avc.encoder
#  5. restore: unmount, unload venus-dec if this script loaded it, restart the HAL and mediaserver
# Output: out11/ (summary.txt, b11.log, per-test .json/.err/.logcat).
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench venus-dec-bench c2-dec-test *.sh 2>/dev/null
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null; input keyevent KEYCODE_WAKEUP 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out11; mkdir -p $O; L=$O/b11.log; D=$K/dec; S=$O/summary.txt
LIB=/vendor/lib64/libv4l2_codec2_v4l2.so; NEW=$K/c2-0007/libv4l2_codec2_v4l2.so
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
sha256sum $K/venus-dec-bench $K/c2-dec-test $NEW $LIB >> $L
{ echo "venus=$(getprop persist.vendor.a6l.venus) dec=$(getprop persist.vendor.a6l.venus.dec) selection=$(getprop media.c2.hal.selection)"
  grep -E "^venus|^v4l2_mem2mem|^videobuf2" /proc/modules; cat /sys/module/venus_core/srcversion; } >> $O/system.txt 2>&1
ref_md5() { grep "^$1 " $D/reference.txt | sed 's/.*md5_nv12 //'; }
ref_n() { grep "^$1 " $D/reference.txt | sed 's/.*,\([0-9]*\)  md5.*/\1/'; }
field() { sed "s/.*\"$2\":\"*\([^,\"}]*\)\"*.*/\1/" $1; }
FAILS=0
restart_stack() {   # HAL first (re-enumerates /dev/video*), then mediaserver (its MediaCodecList cache)
    logcat -c 2>/dev/null
    stop android-hardware-media-c2-v4l2-hal; sleep 1; start android-hardware-media-c2-v4l2-hal; sleep 2
    logcat -d 2>/dev/null | grep -aiE "not advertised|V4L2ComponentStore|Found device|V4L2Device" | tail -40 >> $O/hal-start.logcat
    log "HAL start: $(logcat -d 2>/dev/null | grep -ac 'not advertised') component(s) not advertised (see hal-start.logcat)"
    stop media 2>/dev/null; sleep 1; start media 2>/dev/null; sleep 3
    log "HAL pid $(pidof android.hardware.media.c2-service-v4l2) mediaserver pid $(pidof mediaserver); HAL maps: $(grep -c libv4l2_codec2_v4l2 /proc/$(pidof android.hardware.media.c2-service-v4l2)/maps 2>/dev/null)"
}
c2t() {   # c2t <tag> <expect: pass|fail> <file> <c2-dec-test args...>
    tag=$1; want=$2; f=$3; shift 3
    logcat -c 2>/dev/null
    ./c2-dec-test -i $D/$f -e $(ref_n $f) -m $(ref_md5 $f) "$@" > $O/$tag.json 2> $O/$tag.err; rc=$?
    logcat -d -b main,system,crash 2>/dev/null | grep -aiE "V4L2|C2|CCodec|codec2|venus|MediaCodec|DecodeComponent" | tail -300 > $O/$tag.logcat
    ok=0; [ $rc = 0 ] && ok=1
    if [ $want = pass ] && [ $ok = 0 ]; then FAILS=$((FAILS+1)); fi
    printf "%-22s want=%s rc=%s pass=%s codec=%s frames=%s fps=%s stage=%s why=%s gfmt_err=%s format=%s\n" $tag $want $rc \
        "$(field $O/$tag.json pass)" "$(field $O/$tag.json codec)" "$(field $O/$tag.json frames)" "$(field $O/$tag.json fps)" \
        "$(field $O/$tag.json stage)" "$(field $O/$tag.json why)" "$(grep -c 'VIDIOC_G_FMT' $O/$tag.logcat)" \
        "$(field $O/$tag.json format)" | tee -a $S >> $L
}

# --- venus-dec present? ---
dec=""; for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-decoder ] && dec=/dev/${d##*/}; done
if [ -z "$dec" ]; then
    m=/vendor/lib/modules/venus-dec.ko; [ -e $m ] || m=$K/modules-prod5c/venus-dec.ko
    insmod $m && LOADED=1 && log "insmod $m"
    sleep 1; for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-decoder ] && dec=/dev/${d##*/}; done
fi
[ -n "$dec" ] || { log "FAIL: no qcom-venus-decoder node"; exit 4; }
chown media:camera $dec; chmod 0660 $dec; log "decoder $dec (loaded by this script: ${LOADED:-0})"

# --- 1. driver level, Codec2 order ---
for f in cam720-high.h264 syn1080-high.h264; do
    sleep 2; ./venus-dec-bench -D $dec -C -i $D/$f -e $(ref_n $f) -m $(ref_md5 $f) -L $O/steps.txt > $O/bench-C-$f.json 2> $O/bench-C-$f.err; rc=$?
    [ $rc = 0 ] || FAILS=$((FAILS+1))
    printf "%-22s rc=%s pass=%s frames=%s fps=%s gfmt_cap_early_errno=%s crop=%s why=%s\n" bench-C-$f $rc "$(field $O/bench-C-$f.json pass)" \
        "$(field $O/bench-C-$f.json frames)" "$(field $O/bench-C-$f.json fps)" "$(field $O/bench-C-$f.json gfmt_cap_early_errno)" \
        "$(field $O/bench-C-$f.json crop)" "$(field $O/bench-C-$f.json why)" | tee -a $S >> $L
done

# --- 2. installed HAL (expected to fail at start) ---
restart_stack
c2t stock-avc fail cam720-high.h264 -n c2.v4l2.avc.decoder -s

# --- 3. HAL with 0007 ---
[ -e $NEW ] || { log "FAIL: $NEW missing"; exit 5; }
mount -o bind $NEW $LIB && MOUNTED=1 && log "bind-mounted 0007 lib over $LIB"
restart_stack
c2t p7-avc720-csd   pass cam720-high.h264  -n c2.v4l2.avc.decoder -s
c2t p7-avc720-inband pass cam720-high.h264 -n c2.v4l2.avc.decoder
c2t p7-avc720-bytype pass cam720-high.h264 -s
c2t p7-avc1080-csd  pass syn1080-high.h264 -n c2.v4l2.avc.decoder -s
c2t p7-avc1080-bfr  pass syn1080-high-bframes.h264 -n c2.v4l2.avc.decoder -s
c2t p7-hevc1080-csd pass syn1080-main.hevc -n c2.v4l2.hevc.decoder -s
c2t p7-vp8          pass syn720.vp8.ivf    -n c2.v4l2.vp8.decoder
c2t p7-vp9          pass syn720.vp9.ivf    -n c2.v4l2.vp9.decoder
c2t sw-avc720       pass cam720-high.h264  -n c2.android.avc.decoder -s
c2t p7-avc720-again pass cam720-high.h264  -n c2.v4l2.avc.decoder -s

# --- 4. encoder through Codec2 ---
logcat -c 2>/dev/null; screenrecord --time-limit 5 $O/screenrecord.mp4 > $O/screenrecord.err 2>&1; src=$?
logcat -d -b main,system 2>/dev/null | grep -aiE "V4L2|C2|CCodec|codec2|venus|screenrecord" | tail -200 > $O/screenrecord.logcat
enc_ok=0; grep -q "c2.v4l2.avc.encoder" $O/screenrecord.logcat && [ -s $O/screenrecord.mp4 ] && enc_ok=1; [ $enc_ok = 1 ] || FAILS=$((FAILS+1))
printf "%-22s rc=%s v4l2_encoder=%s size=%s\n" screenrecord $src $enc_ok "$(wc -c < $O/screenrecord.mp4 2>/dev/null)" | tee -a $S >> $L

# --- 5. restore ---
[ -n "${MOUNTED:-}" ] && umount $LIB && log "unmounted $LIB"
[ -n "${LOADED:-}" ] && { sleep 3; rmmod venus_dec && log "rmmod venus_dec (restored dec=0 state)"; }
restart_stack
dmesg | grep -a -E "A6L venus|qcom-venus|session wait TIMEOUT" | tail -100 > $O/b11-dmesg.txt
cat $S
log "RESULT: $FAILS failure(s) (stock-avc is expected to fail and is not counted)"
