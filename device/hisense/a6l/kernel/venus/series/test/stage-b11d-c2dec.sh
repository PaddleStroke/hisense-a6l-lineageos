#!/system/bin/sh
# venus-impl stage B11d-C2DEC: Codec2 decoding acceptance (fps + per-frame correctness + HAL robustness), no user needed.
# Runs prod5e venus modules + NON-verbose Codec2 libraries 0007+0008+0009 (bind-mounted over /vendor/lib64, nothing is
# written to /vendor), then restores the installed modules/libraries.
#  - 0008: bitstream copied into driver MMAP buffers, parameter-set-only inputs merged into the next frame
#  - 0009: ByteBuffer mode (no Surface, pool ID 1) gets a recycled bufferpool2 gralloc pool; a non-pooled block is a
#          clean component error instead of a HAL SIGSEGV
#  - c2-dec-test v2: -N (no readback = decode fps), -R (per-frame MD5 vs ffmpeg in the tool), fps/fps_wall/wall_s
# Acceptance (summary.txt "ACCEPT"): Surface -N >= 30 fps for every 720p/1080p stream, Surface and ByteBuffer -R all
# frames good, the HAL never dies (also with vendor.a6l.c2dec.bytebuffer_pool=0, which must fail cleanly).
# Run on round 17+ (prod5c in /vendor), any dec setting. Output out11d/.
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench venus-dec-bench c2-dec-test *.sh 2>/dev/null
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null; input keyevent KEYCODE_WAKEUP 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out11d; mkdir -p $O; L=$O/b11d.log; D=$K/dec; S=$O/summary.txt; M=$K/modules-prod5e
C9=$K/c2-0009; HALSVC=android-hardware-media-c2-v4l2-hal; HALBIN=android.hardware.media.c2-service-v4l2
LIBV=/vendor/lib64/libv4l2_codec2_v4l2.so; LIBC=/vendor/lib64/libv4l2_codec2_components.so
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
sha256sum $M/*.ko $C9/*.so $K/c2-dec-test $K/venus-dec-bench $LIBV $LIBC >> $L 2>&1
{ echo "venus=$(getprop persist.vendor.a6l.venus) dec=$(getprop persist.vendor.a6l.venus.dec) selection=$(getprop media.c2.hal.selection)"
  grep -E "^venus|^v4l2_mem2mem|^videobuf2" /proc/modules; cat /sys/module/venus_core/srcversion
  for p in /sys/devices/system/cpu/cpufreq/policy*; do echo "$p $(cat $p/scaling_governor) cur $(cat $p/scaling_cur_freq) max $(cat $p/scaling_max_freq)"; done
  cat /sys/class/thermal/thermal_zone*/temp 2>/dev/null | tr '\n' ' '; echo; } >> $O/system.txt 2>&1
ref_n() { grep "^$1 " $D/reference.txt | sed 's/.*,\([0-9]*\)  md5.*/\1/'; }
field() { sed "s/.*\"$2\":\"*\([^,\"}]*\)\"*.*/\1/" $1; }
FAILS=0; ACCEPT=1
find_nodes() { dec=""; enc=""; for d in /sys/class/video4linux/video*; do case "$(cat $d/name 2>/dev/null)" in
                 qcom-venus-decoder) dec=/dev/${d##*/};; qcom-venus-encoder) enc=/dev/${d##*/};; esac; done
               [ -n "$dec" ] && chown media:camera $dec $enc && chmod 0660 $dec $enc; }
load_set() {   # load_set <dir|vendor>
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
# c2t <tag> <N|R|X> <file> <c2-dec-test args...>   N: fps (no readback, >= 30 fps required)  R: per-frame MD5
#                                                  B: fps measured only (ByteBuffer: CCodec copies frames), must pass
#                                                  X: must fail cleanly (HAL alive), result not otherwise judged
c2t() {
    tag=$1; mode=$2; f=$3; shift 3
    case $mode in N|B) ma="-N -t 60";; R) ma="-R $D/$f.framemd5 -t 120";; X) ma="-N -t 20";; esac
    hp0=$(pidof $HALBIN); DM=$(dmesg | wc -l); logcat -c 2>/dev/null
    logcat -v threadtime -b main,system,crash -f $O/$tag.logcat.raw 2>/dev/null & LPID=$!
    [ $mode = R ] && echo 400 > /sys/module/venus_dec/parameters/a6l_dec_trace
    ./c2-dec-test -i $D/$f -e $(ref_n $f) $ma "$@" > $O/$tag.json 2> $O/$tag.err; rc=$?
    sleep 2; echo 0 > /sys/module/venus_dec/parameters/a6l_dec_trace; kill $LPID 2>/dev/null; wait $LPID 2>/dev/null
    grep -av "Invalid to call at Released state" $O/$tag.logcat.raw > $O/$tag.logcat; rm -f $O/$tag.logcat.raw
    hp1=$(pidof $HALBIN); dmesg | tail -n +$((DM+1)) > $O/$tag.dmesg
    died=0; [ "$hp0" != "$hp1" ] && died=1
    fps=$(field $O/$tag.json fps); [ -s $O/$tag.json ] || fps=0
    ok=1
    case $mode in
        N) [ $rc = 0 ] || ok=0; awk -v f="$fps" 'BEGIN { exit !(f + 0 >= 30) }' || ok=0;;
        R|B) [ $rc = 0 ] || ok=0;;
        X) ok=1;;
    esac
    [ $died = 1 ] && ok=0
    [ $ok = 1 ] || { FAILS=$((FAILS+1)); ACCEPT=0; }
    printf "%-20s %s ok=%s rc=%s frames=%s good=%s first_bad=%s fps=%s fps_wall=%s wall=%s why=%s HAL_died=%s %s\n" $tag $mode $ok $rc \
        "$(field $O/$tag.json frames)" "$(field $O/$tag.json frames_good)" "$(field $O/$tag.json first_bad)" "$fps" \
        "$(field $O/$tag.json fps_wall)" "$(field $O/$tag.json wall_s)" "$(field $O/$tag.json why)" $died \
        "$(grep -aE 'init: .*(c2-v4l2|media-c2|media.c2)|type=1326' $O/$tag.dmesg | tail -2 | tr '\n' ' ' | cut -c1-200)" | tee -a $S >> $L
    [ $died = 1 ] && sleep 3
}

stop $HALSVC; sleep 1
WASDEC=$(grep -c "^venus_dec " /proc/modules)
# --- 1. prod5e modules, hardware reference fps (no readback) ---
load_set $M || { log "FAIL: prod5e load"; load_set vendor; start $HALSVC; exit 4; }
for f in syn1080-high.h264 syn1080-main.hevc; do
    sleep 2; ./venus-dec-bench -D $dec -U -N -i $D/$f -e $(ref_n $f) > $O/bench-N-$f.json 2> $O/bench-N-$f.err; rc=$?
    [ $rc = 0 ] || FAILS=$((FAILS+1))
    printf "%-20s rc=%s pass=%s frames=%s fps=%s why=%s\n" bench-N-$f $rc "$(field $O/bench-N-$f.json pass)" "$(field $O/bench-N-$f.json frames)" \
        "$(field $O/bench-N-$f.json fps)" "$(field $O/bench-N-$f.json why)" | tee -a $S >> $L
done
# --- 2. non-verbose 0007+0008+0009 libraries ---
mount -o bind $C9/libv4l2_codec2_v4l2.so $LIBV && mount -o bind $C9/libv4l2_codec2_components.so $LIBC && MOUNTED=1 && log "0009 libs bind-mounted"
[ -n "${MOUNTED:-}" ] || { log "FAIL: bind mount"; ACCEPT=0; }
setprop vendor.a6l.c2dec.input_mmap 1; setprop vendor.a6l.c2dec.merge_csd 1; setprop vendor.a6l.c2dec.bytebuffer_pool 1
restart_stack
# 2a. Surface decode fps (frames released unread, as a display consumer)
c2t SN-avc720-csd    N cam720-high.h264  -n c2.v4l2.avc.decoder -s -S
c2t SN-avc720-inband N cam720-high.h264  -n c2.v4l2.avc.decoder -S
c2t SN-avc1080-csd   N syn1080-high.h264 -n c2.v4l2.avc.decoder -s -S
c2t SN-avc1080-bfr   N syn1080-high-bframes.h264 -n c2.v4l2.avc.decoder -s -S
c2t SN-hevc1080      N syn1080-main.hevc -n c2.v4l2.hevc.decoder -s -S
c2t SN-vp8           N syn720.vp8.ivf    -n c2.v4l2.vp8.decoder -S
c2t SN-vp9           N syn720.vp9.ivf    -n c2.v4l2.vp9.decoder -S
# 2b. Surface per-frame correctness
c2t SR-avc720-csd    R cam720-high.h264  -n c2.v4l2.avc.decoder -s -S
c2t SR-avc720-inband R cam720-high.h264  -n c2.v4l2.avc.decoder -S
c2t SR-avc1080-csd   R syn1080-high.h264 -n c2.v4l2.avc.decoder -s -S
c2t SR-avc1080-bfr   R syn1080-high-bframes.h264 -n c2.v4l2.avc.decoder -s -S
c2t SR-hevc1080      R syn1080-main.hevc -n c2.v4l2.hevc.decoder -s -S
c2t SR-vp8           R syn720.vp8.ivf    -n c2.v4l2.vp8.decoder -S
c2t SR-vp9           R syn720.vp9.ivf    -n c2.v4l2.vp9.decoder -S
# 2c. ByteBuffer mode (no Surface: pool ID 1 -> 0009 bufferpool2 gralloc pool, CCodec copies each frame)
c2t BR-avc720-csd    R cam720-high.h264  -n c2.v4l2.avc.decoder -s
c2t BR-avc1080-csd   R syn1080-high.h264 -n c2.v4l2.avc.decoder -s
c2t BR-hevc1080      R syn1080-main.hevc -n c2.v4l2.hevc.decoder -s
c2t BR-vp8           R syn720.vp8.ivf    -n c2.v4l2.vp8.decoder
c2t BR-vp9           R syn720.vp9.ivf    -n c2.v4l2.vp9.decoder
c2t BN-avc1080-csd   B syn1080-high.h264 -n c2.v4l2.avc.decoder -s
# 2d. robustness: the basic pool must give a clean error, never a HAL death
setprop vendor.a6l.c2dec.bytebuffer_pool 0
c2t BX-basicpool-vp8 X syn720.vp8.ivf    -n c2.v4l2.vp8.decoder
setprop vendor.a6l.c2dec.bytebuffer_pool 1
c2t BR-vp8-after     R syn720.vp8.ivf    -n c2.v4l2.vp8.decoder
# --- 3. encoder through Codec2 ---
logcat -c 2>/dev/null; screenrecord --time-limit 5 $O/screenrecord.mp4 > $O/screenrecord.err 2>&1; src=$?
logcat -d -b main,system 2>/dev/null | grep -aiE "V4L2|C2|CCodec|codec2|venus|screenrecord" | tail -200 > $O/screenrecord.logcat
enc_ok=0; grep -q "c2.v4l2.avc.encoder" $O/screenrecord.logcat && [ -s $O/screenrecord.mp4 ] && enc_ok=1; [ $enc_ok = 1 ] || FAILS=$((FAILS+1))
printf "%-20s rc=%s v4l2_encoder=%s size=%s\n" screenrecord $src $enc_ok "$(wc -c < $O/screenrecord.mp4 2>/dev/null)" | tee -a $S >> $L
# --- 4. restore ---
[ -n "${MOUNTED:-}" ] && { umount $LIBV; umount $LIBC; log "0009 libs unmounted"; }
stop $HALSVC; sleep 1
load_set vendor || log "WARNING: installed modules did not reload - reboot"
[ "$WASDEC" = 1 ] || { rmmod venus_dec && log "rmmod venus_dec (dec=0 state)"; }
restart_stack
echo "ACCEPT=$ACCEPT (Surface >= 30 fps, all frames good, HAL never died)" | tee -a $S >> $L
cat $S
log "RESULT: $FAILS failure(s), ACCEPT=$ACCEPT"
