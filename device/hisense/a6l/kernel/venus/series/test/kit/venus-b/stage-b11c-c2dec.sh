#!/system/bin/sh
# venus-impl stage B11c-C2DEC: Codec2 decoding diagnosis + fixes, no user needed (root from adb).
# New in this kit:
#  - prod5e venus-core/venus-dec: HEVC unknown-size start fix (320x240), bitstream data_offset fix (filled_len),
#    venus_dec.a6l_dec_trace (per-buffer/event trace in dmesg)
#  - Codec2 patch 0008 (on 0007): bitstream copied into 8 driver MMAP buffers, parameter-set-only inputs (csd) merged
#    into the next frame; runtime switch vendor.a6l.c2dec.input_mmap (1/0)
#  - VERBOSE builds of libv4l2_codec2_v4l2.so + libv4l2_codec2_components.so (0007+0008, LOG_NDEBUG 0 in V4L2Decoder,
#    V4L2Device, V4L2DecodeComponent, DecodeComponent, VideoFramePool) bind-mounted over /vendor/lib64 (nothing written)
#  - c2-dec-test -F: per-frame MD5 compared with ffmpeg framemd5 (dec/*.framemd5) -> first bad frame
#  - per test: full logcat (threadtime), dmesg delta with the venus trace, init/seccomp lines on a HAL death
# Run on round 17+ (prod5c in /vendor), any dec setting. Restores the installed modules and libraries at the end.
# Output out11c/ (summary.txt, b11c.log, per-test .json/.err/.logcat/.dmesg/.frames).
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench venus-dec-bench c2-dec-test *.sh 2>/dev/null
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null; input keyevent KEYCODE_WAKEUP 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out11c; mkdir -p $O; L=$O/b11c.log; D=$K/dec; S=$O/summary.txt; M=$K/modules-prod5e
V=$K/c2-0008-verbose; HALSVC=android-hardware-media-c2-v4l2-hal; HALBIN=android.hardware.media.c2-service-v4l2
LIBV=/vendor/lib64/libv4l2_codec2_v4l2.so; LIBC=/vendor/lib64/libv4l2_codec2_components.so
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
sha256sum $M/*.ko $V/*.so $K/c2-dec-test $K/venus-dec-bench $LIBV $LIBC >> $L 2>&1
{ echo "venus=$(getprop persist.vendor.a6l.venus) dec=$(getprop persist.vendor.a6l.venus.dec) selection=$(getprop media.c2.hal.selection)"
  grep -E "^venus|^v4l2_mem2mem|^videobuf2" /proc/modules; cat /sys/module/venus_core/srcversion; } >> $O/system.txt 2>&1
ref_md5() { grep "^$1 " $D/reference.txt | sed 's/.*md5_nv12 //'; }
ref_n() { grep "^$1 " $D/reference.txt | sed 's/.*,\([0-9]*\)  md5.*/\1/'; }
field() { sed "s/.*\"$2\":\"*\([^,\"}]*\)\"*.*/\1/" $1; }
FAILS=0
find_nodes() { dec=""; enc=""; for d in /sys/class/video4linux/video*; do case "$(cat $d/name 2>/dev/null)" in
                 qcom-venus-decoder) dec=/dev/${d##*/};; qcom-venus-encoder) enc=/dev/${d##*/};; esac; done
               [ -n "$dec" ] && chown media:camera $dec $enc && chmod 0660 $dec $enc; }
load_set() {   # load_set <dir|vendor> : venus core/enc/dec from a directory (or /vendor/lib/modules)
    src=$1; [ $src = vendor ] && src=/vendor/lib/modules
    for m in venus_dec venus_enc venus_core; do grep -q "^$m " /proc/modules && { rmmod $m || { log "FAIL: rmmod $m"; return 1; }; }; done
    for m in venus-core venus-enc venus-dec; do insmod $src/$m.ko; log "insmod $src/$m.ko rc=$?"; done
    sleep 1; find_nodes; log "decoder '$dec' encoder '$enc' core $(cat /sys/module/venus_core/srcversion) dec $(cat /sys/module/venus_dec/srcversion)"
    [ -n "$dec" ]
}
restart_stack() {
    stop $HALSVC; sleep 1; start $HALSVC; sleep 2
    stop media 2>/dev/null; sleep 1; start media 2>/dev/null; sleep 3
    log "HAL pid $(pidof $HALBIN)"
}
cmp_frames() {  # cmp_frames <frames.txt> <ref.framemd5> -> "ok N/M first_bad K"
    n=0; good=0; first=-1
    while read -r a && read -r b <&3; do
        [ "$a" = "$b" ] && good=$((good+1)) || { [ $first = -1 ] && first=$n; }
        n=$((n+1))
    done < $1 3< $2
    echo "$good/$(wc -l < $2) first_bad $first"
}
c2t() {   # c2t <tag> <input_mmap 1|0> <file> <c2-dec-test args>
    tag=$1; mm=$2; f=$3; shift 3
    setprop vendor.a6l.c2dec.input_mmap $mm
    hp0=$(pidof $HALBIN); DM=$(dmesg | wc -l); logcat -c 2>/dev/null
    logcat -v threadtime -b main,system,crash -f $O/$tag.logcat.raw 2>/dev/null & LPID=$!
    echo 4000 > /sys/module/venus_dec/parameters/a6l_dec_trace
    ./c2-dec-test -i $D/$f -e $(ref_n $f) -m $(ref_md5 $f) -F $O/$tag.frames "$@" > $O/$tag.json 2> $O/$tag.err; rc=$?
    sleep 2; echo 0 > /sys/module/venus_dec/parameters/a6l_dec_trace; kill $LPID 2>/dev/null; wait $LPID 2>/dev/null
    grep -av "Invalid to call at Released state" $O/$tag.logcat.raw > $O/$tag.logcat; rm -f $O/$tag.logcat.raw
    hp1=$(pidof $HALBIN); dmesg | tail -n +$((DM+1)) > $O/$tag.dmesg
    died=0; [ "$hp0" != "$hp1" ] && died=1
    ok=0; [ $rc = 0 ] && ok=1; [ $ok = 0 ] && FAILS=$((FAILS+1)); [ $died = 1 ] && FAILS=$((FAILS+1))
    fr="none"; [ -s $O/$tag.frames ] && fr=$(cmp_frames $O/$tag.frames $D/$f.framemd5)
    printf "%-22s mmap=%s rc=%s pass=%s frames=%s fps=%s why=%s per-frame=%s HAL_died=%s init/seccomp=%s\n" $tag $mm $rc \
        "$(field $O/$tag.json pass)" "$(field $O/$tag.json frames)" "$(field $O/$tag.json fps)" "$(field $O/$tag.json why)" "$fr" $died \
        "$(grep -aE 'init: .*(c2-v4l2|media-c2|media.c2)|type=1326' $O/$tag.dmesg | tail -2 | tr '\n' ' ' | cut -c1-200)" | tee -a $S >> $L
    [ $died = 1 ] && sleep 3
}

stop $HALSVC; sleep 1
WASDEC=$(grep -c "^venus_dec " /proc/modules)
# --- 1. prod5e modules ---
load_set $M || { log "FAIL: prod5e load"; load_set vendor; start $HALSVC; exit 4; }
for f in cam720-high.h264 syn1080-main.hevc syn720.vp9.ivf; do
    sleep 2; ./venus-dec-bench -D $dec -U -i $D/$f -e $(ref_n $f) -m $(ref_md5 $f) > $O/bench-U-$f.json 2> $O/bench-U-$f.err; rc=$?
    [ $rc = 0 ] || FAILS=$((FAILS+1))
    printf "%-22s rc=%s pass=%s frames=%s why=%s\n" bench-U-$f $rc "$(field $O/bench-U-$f.json pass)" "$(field $O/bench-U-$f.json frames)" \
        "$(field $O/bench-U-$f.json why)" | tee -a $S >> $L
done
# --- 2. verbose 0007+0008 Codec2 libraries ---
mount -o bind $V/libv4l2_codec2_v4l2.so $LIBV && mount -o bind $V/libv4l2_codec2_components.so $LIBC && MOUNTED=1 && log "verbose libs bind-mounted"
restart_stack
c2t S-avc720-csd     1 cam720-high.h264  -n c2.v4l2.avc.decoder -s -S
c2t S-avc720-inband  1 cam720-high.h264  -n c2.v4l2.avc.decoder -S
c2t S-avc1080-csd    1 syn1080-high.h264 -n c2.v4l2.avc.decoder -s -S
c2t S-avc1080-bfr    1 syn1080-high-bframes.h264 -n c2.v4l2.avc.decoder -s -S
c2t S-hevc1080-csd   1 syn1080-main.hevc -n c2.v4l2.hevc.decoder -s -S
c2t S-vp8            1 syn720.vp8.ivf    -n c2.v4l2.vp8.decoder -S
c2t S-vp9            1 syn720.vp9.ivf    -n c2.v4l2.vp9.decoder -S
c2t S-avc720-csd-dma 0 cam720-high.h264  -n c2.v4l2.avc.decoder -s -S
c2t S-avc720-inb-dma 0 cam720-high.h264  -n c2.v4l2.avc.decoder -S
c2t B-avc720-csd     1 cam720-high.h264  -n c2.v4l2.avc.decoder -s
c2t B-vp8            1 syn720.vp8.ivf    -n c2.v4l2.vp8.decoder
c2t B-vp8-dma        0 syn720.vp8.ivf    -n c2.v4l2.vp8.decoder
setprop vendor.a6l.c2dec.input_mmap 1
# --- 3. encoder through Codec2 ---
logcat -c 2>/dev/null; screenrecord --time-limit 5 $O/screenrecord.mp4 > $O/screenrecord.err 2>&1; src=$?
logcat -d -b main,system 2>/dev/null | grep -aiE "V4L2|C2|CCodec|codec2|venus|screenrecord" | tail -200 > $O/screenrecord.logcat
enc_ok=0; grep -q "c2.v4l2.avc.encoder" $O/screenrecord.logcat && [ -s $O/screenrecord.mp4 ] && enc_ok=1; [ $enc_ok = 1 ] || FAILS=$((FAILS+1))
printf "%-22s rc=%s v4l2_encoder=%s size=%s\n" screenrecord $src $enc_ok "$(wc -c < $O/screenrecord.mp4 2>/dev/null)" | tee -a $S >> $L
# --- 4. restore ---
[ -n "${MOUNTED:-}" ] && { umount $LIBV; umount $LIBC; log "verbose libs unmounted"; }
stop $HALSVC; sleep 1
load_set vendor || log "WARNING: installed modules did not reload - reboot"
[ "$WASDEC" = 1 ] || { rmmod venus_dec && log "rmmod venus_dec (dec=0 state)"; }
restart_stack
cat $S
log "RESULT: $FAILS failure(s)"
