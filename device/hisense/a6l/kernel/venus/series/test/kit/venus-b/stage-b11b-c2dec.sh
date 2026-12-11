#!/system/bin/sh
# venus-impl stage B11b-C2DEC: Codec2 hardware decoding with prod5d venus-dec + Codec2 patch 0007, no user needed.
# b11 (out11): with 0007 the component started, but H.264/HEVC never produced a frame: V4L2Decoder sets the OUTPUT format
# with ui::Size() = -1x-1, venus clamped it to 4096x4096 ("HW is overloaded, needed 1966080"), the firmware found its 4K
# resources sufficient and sent no sequence-change event -> no SOURCE_CHANGE. prod5d venus-dec treats 0 / above-max as
# "unknown" (minimum) and keeps the source-change crop on a later CAPTURE S_FMT (VP8/VP9 showed 1280x736).
# VP8/VP9 got further and the HAL process DIED right after allocating its output buffers (ByteBuffer mode, block pool 1):
# this kit saves tombstones and the crash log per test, and also tests Surface output (AImageReader = BufferQueue pool,
# the playback path).
# Run as root from adb (round 17+, prod5c core; dec=0 or 1). Only venus-dec is swapped (core/enc are unchanged).
# Output out11b/: summary.txt, b11b.log, per test .json/.err/.logcat/.crash, tombstones.
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench venus-dec-bench c2-dec-test *.sh 2>/dev/null
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null; input keyevent KEYCODE_WAKEUP 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out11b; mkdir -p $O/tombstones; L=$O/b11b.log; D=$K/dec; S=$O/summary.txt
LIB=/vendor/lib64/libv4l2_codec2_v4l2.so; NEW=$K/c2-0007/libv4l2_codec2_v4l2.so; DEC5D=$K/modules-prod5d/venus-dec.ko
HALSVC=android-hardware-media-c2-v4l2-hal; HALBIN=android.hardware.media.c2-service-v4l2
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
sha256sum $K/venus-dec-bench $K/c2-dec-test $NEW $LIB $DEC5D /vendor/lib/modules/venus-dec.ko >> $L 2>&1
{ echo "venus=$(getprop persist.vendor.a6l.venus) dec=$(getprop persist.vendor.a6l.venus.dec) selection=$(getprop media.c2.hal.selection)"
  grep -E "^venus|^v4l2_mem2mem|^videobuf2" /proc/modules; cat /sys/module/venus_core/srcversion; } >> $O/system.txt 2>&1
ref_md5() { grep "^$1 " $D/reference.txt | sed 's/.*md5_nv12 //'; }
ref_n() { grep "^$1 " $D/reference.txt | sed 's/.*,\([0-9]*\)  md5.*/\1/'; }
field() { sed "s/.*\"$2\":\"*\([^,\"}]*\)\"*.*/\1/" $1; }
FAILS=0
find_dec() { dec=""; for d in /sys/class/video4linux/video*; do [ "$(cat $d/name 2>/dev/null)" = qcom-venus-decoder ] && dec=/dev/${d##*/}; done
             [ -n "$dec" ] && chown media:camera $dec && chmod 0660 $dec; }
dec_swap() {   # dec_swap <ko>: (re)load venus-dec from <ko>
    grep -q "^venus_dec " /proc/modules && { rmmod venus_dec || { log "FAIL: rmmod venus_dec"; return 1; }; }
    insmod $1; r=$?; sleep 1; find_dec; log "insmod $1 rc=$r -> decoder '$dec' srcversion $(cat /sys/module/venus_dec/srcversion 2>/dev/null)"
    [ -n "$dec" ]
}
restart_stack() {
    logcat -c 2>/dev/null
    stop $HALSVC; sleep 1; start $HALSVC; sleep 2
    stop media 2>/dev/null; sleep 1; start media 2>/dev/null; sleep 3
    logcat -d 2>/dev/null | grep -aiE "not advertised|V4L2ComponentStore" | tail -20 >> $O/hal-start.logcat
    log "HAL pid $(pidof $HALBIN); $(logcat -d 2>/dev/null | grep -ac 'not advertised') component(s) not advertised"
}
bench() {   # bench <tag> <file> <args>
    tag=$1; f=$2; shift 2; sleep 2
    ./venus-dec-bench -D $dec -i $D/$f -e $(ref_n $f) -m $(ref_md5 $f) -L $O/steps.txt "$@" > $O/$tag.json 2> $O/$tag.err; rc=$?
    printf "%-26s rc=%s pass=%s frames=%s fps=%s crop=%s(%s) why=%s\n" $tag $rc "$(field $O/$tag.json pass)" "$(field $O/$tag.json frames)" \
        "$(field $O/$tag.json fps)" "$(field $O/$tag.json crop)" "$(field $O/$tag.json crop_src)" "$(field $O/$tag.json why)" | tee -a $S >> $L
    return $rc
}
c2t() {   # c2t <tag> <want pass|fail|info> <file> <c2-dec-test args>
    tag=$1; want=$2; f=$3; shift 3
    hp0=$(pidof $HALBIN); ls /data/tombstones > $O/.tb0 2>/dev/null; logcat -c 2>/dev/null
    ./c2-dec-test -i $D/$f -e $(ref_n $f) -m $(ref_md5 $f) "$@" > $O/$tag.json 2> $O/$tag.err; rc=$?
    sleep 1; hp1=$(pidof $HALBIN)
    logcat -d -b main,system 2>/dev/null | grep -aiE "V4L2|C2|CCodec|codec2|venus|MediaCodec|DecodeComponent|VideoFrame|gralloc|minigbm" | tail -300 > $O/$tag.logcat
    logcat -d -b crash 2>/dev/null > $O/$tag.crash
    newtb=""; for t in $(ls /data/tombstones 2>/dev/null); do grep -qx "$t" $O/.tb0 || { cp /data/tombstones/$t $O/tombstones/$tag-$t; newtb="$newtb $t"; }; done
    died=0; [ "$hp0" != "$hp1" ] && died=1
    ok=0; [ $rc = 0 ] && ok=1
    [ $want = pass ] && [ $ok = 0 ] && FAILS=$((FAILS+1))
    [ $died = 1 ] && FAILS=$((FAILS+1))
    printf "%-26s want=%s rc=%s pass=%s codec=%s frames=%s fps=%s why=%s HAL_died=%s tombstone=%s format=%s\n" $tag $want $rc \
        "$(field $O/$tag.json pass)" "$(field $O/$tag.json codec)" "$(field $O/$tag.json frames)" "$(field $O/$tag.json fps)" \
        "$(field $O/$tag.json why)" $died "${newtb:-none}" "$(field $O/$tag.json format)" | tee -a $S >> $L
}

stop $HALSVC; sleep 1
WASLOADED=$(grep -c "^venus_dec " /proc/modules)
# --- 0. proof of cause with the installed venus-dec: -1x-1 OUTPUT size (expected to stall), 0x0 (passes) ---
dec_swap /vendor/lib/modules/venus-dec.ko || { log "FAIL: installed venus-dec"; start $HALSVC; exit 4; }
bench old-U-cam720 cam720-high.h264 -U
bench old-C-cam720 cam720-high.h264 -C
# --- 1. prod5d venus-dec at driver level ---
dec_swap $DEC5D || { log "FAIL: prod5d venus-dec"; start $HALSVC; exit 4; }
for f in cam720-high.h264 syn1080-high.h264 syn1080-main.hevc syn720.vp8.ivf syn720.vp9.ivf; do
    bench p5d-U-$f $f -U || FAILS=$((FAILS+1))
done
bench p5d-C-syn1080-high.h264 syn1080-high.h264 -C || FAILS=$((FAILS+1))

# --- 2. Codec2 with 0007 (bind mount) ---
[ -e $NEW ] || { log "FAIL: $NEW missing"; exit 5; }
mount -o bind $NEW $LIB && MOUNTED=1 && log "bind-mounted 0007 lib over $LIB"
restart_stack
for mode in S B; do   # S = Surface (AImageReader, BufferQueue: the playback path) first, B = ByteBuffer
    a=""; [ $mode = S ] && a="-S"
    c2t $mode-avc720-csd     pass cam720-high.h264  -n c2.v4l2.avc.decoder -s $a
    c2t $mode-avc720-inband  pass cam720-high.h264  -n c2.v4l2.avc.decoder $a
    c2t $mode-avc720-bytype  pass cam720-high.h264  -s $a
    c2t $mode-avc1080-csd    pass syn1080-high.h264 -n c2.v4l2.avc.decoder -s $a
    c2t $mode-avc1080-bfr    pass syn1080-high-bframes.h264 -n c2.v4l2.avc.decoder -s $a
    c2t $mode-hevc1080-csd   pass syn1080-main.hevc -n c2.v4l2.hevc.decoder -s $a
    c2t $mode-vp8            pass syn720.vp8.ivf    -n c2.v4l2.vp8.decoder $a
    c2t $mode-vp9            pass syn720.vp9.ivf    -n c2.v4l2.vp9.decoder $a
    c2t $mode-sw-avc720      info cam720-high.h264  -n c2.android.avc.decoder -s $a
done
# --- 3. encoder through Codec2 ---
logcat -c 2>/dev/null; screenrecord --time-limit 5 $O/screenrecord.mp4 > $O/screenrecord.err 2>&1; src=$?
logcat -d -b main,system 2>/dev/null | grep -aiE "V4L2|C2|CCodec|codec2|venus|screenrecord" | tail -200 > $O/screenrecord.logcat
enc_ok=0; grep -q "c2.v4l2.avc.encoder" $O/screenrecord.logcat && [ -s $O/screenrecord.mp4 ] && enc_ok=1; [ $enc_ok = 1 ] || FAILS=$((FAILS+1))
printf "%-26s rc=%s v4l2_encoder=%s size=%s\n" screenrecord $src $enc_ok "$(wc -c < $O/screenrecord.mp4 2>/dev/null)" | tee -a $S >> $L

# --- 4. restore: 0007 unmounted, the installed venus-dec back if it was loaded at start ---
[ -n "${MOUNTED:-}" ] && umount $LIB && log "unmounted $LIB"
sleep 3; rmmod venus_dec && log "rmmod venus_dec (prod5d)"
[ "$WASLOADED" = 1 ] && { insmod /vendor/lib/modules/venus-dec.ko; find_dec; log "installed venus-dec reloaded: '$dec'"; }
restart_stack
dmesg | grep -a -E "A6L venus|qcom-venus|session wait TIMEOUT|overloaded" | tail -150 > $O/b11b-dmesg.txt
cat $S
log "RESULT: $FAILS failure(s) (old-* runs are the proof of cause and not counted; HAL deaths count)"
