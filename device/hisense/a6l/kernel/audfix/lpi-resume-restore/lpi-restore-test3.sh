#!/system/bin/sh
# audio-silent-20261008, test v3 (after round15-test2). Root shell. Same logging helpers as test2, plus:
#  * no PCM conflicts: before every tinyplay it waits (<= 20 s) until pcmC0D0p is closed (AudioFlinger standby) and retries
#    a failed open 3x; the open result is logged (test2 tone 1 was Android's own sound, tinyplay got "cannot open").
#  * no surprise Android autosleep between steps: the script holds the kernel wakelock "a6l_test3" and releases it only
#    for its own suspend requests (test2 had 2 autosleep suspends at 9442/9446 with the HAL stream RUNNING).
#  * suspends go through the Android protocol (read /sys/power/wakeup_count, write it back, then `mem`), so a kernel
#    wakeup source such as the new a6l_audio_be (snd-soc-sm8250 fix) refuses them, exactly as it would refuse autosleep.
#  * scenario X = suspend WHILE a stream runs (the round-15 failure):
#      X1 Android protocol  -> with the sm8250 fix: REFUSED while tinyplay runs (PASS); without it: suspends.
#      X2 forced `mem` (FORCE_X=1, default) -> suspends anyway; shows what a running port does across suspend:
#         LPI pins clobbered (restore count +1)? TFA clock lost for the rest of THAT stream? Next stream OK?
#  * optional Android-path tone (ANDROID_TONE=1): am start VIEW of the tone in the default audio player (needs the
#    screen unlocked; Pierre listens).
# Run detached (USB drops in suspend):
#   adb -s A6LSERIAL push lpi-restore-test3.sh qcom_stats.ko /data/local/tmp/
#   adb -s A6LSERIAL shell 'su -c "nohup sh /data/local/tmp/lpi-restore-test3.sh > /data/local/tmp/lpi-test3.log 2>&1 &"'
# Env: TONE=/data/local/tmp/tone.wav (6 s) LONGTONE=<optional wav for scenario X; default: generated 3x TONE = 18 s>
#      LONGLEN=<its length in s, only for the log when LONGTONE is given>
#      WAKE=15 STATS=/data/local/tmp/qcom_stats.ko FORCE_X=1 ANDROID_TONE=0 TINYPLAY=tinyplay TINYMIX=tinymix
set -u
TONE=${TONE:-/data/local/tmp/tone.wav}; LONGTONE=${LONGTONE:-}; TP=${TINYPLAY:-tinyplay}; TM=${TINYMIX:-tinymix}
WAKE=${WAKE:-15}; STATS=${STATS:-/data/local/tmp/qcom_stats.ko}; FORCE_X=${FORCE_X:-1}; ANDROID_TONE=${ANDROID_TONE:-0}
T=/sys/bus/i2c/devices/2-0034; P=/sys/module/pinctrl_lpass_lpi/parameters; S=/sys/module/snd_soc_sm8250/parameters
W=/data/local/tmp/lpi3; mkdir -p $W; DBG=/sys/kernel/debug; mount | grep -q " $DBG " || mount -t debugfs none $DBG 2>/dev/null
up() { cut -d' ' -f1 /proc/uptime; }
log() { echo "$(up) $*"; echo "A6L_LPI3 $*" > /dev/kmsg 2>/dev/null; }
[ -e /dev/mem ] || mknod /dev/mem c 1 1
printf '\000\001\002\003\004\005\006\007\010\011\012\013\014\015\016\017\020\021\022\023\024' > $W/regbytes
treg() { dd if=$W/regbytes of=$T/reg conv=notrunc bs=1 skip=$1 count=1 2>/dev/null; set -- $(dd if=$T/rw bs=2 count=1 2>/dev/null | od -An -tx1)
         printf '%04x' $(( 0x${1:-0} << 8 | 0x${2:-0} )); }
tfa() { s0=$(treg 0); st=$(treg 16); m=$(treg 20); v=$((0x$st))
        echo "00=$s0 10=$st 11=$(treg 17) 13=$(treg 19) 14=$m [PWDN=$((0x$s0&1)) PLLS=$((v>>1&1)) CLKS=$((v>>6&1)) NOCLK=$((v>>8&1)) AMPS=$((v>>12&1)) MANSTATE=$(( (0x$m>>3)&15 ))]"; }
clocked() { st=$(treg 16); v=$((0x$st)); [ $((v>>6&1)) = 1 ] && [ $((v>>1&1)) = 1 ] && [ $((v>>12&1)) = 1 ]; }
spk() { s=""; for a in 0x15073000 0x15073010 0x15074000 0x15074010; do s="$s $(devmem $a 4 | sed 's/^0x0*/0x/')"; done; echo "$s"; }
pcm() { tr '\n' ' ' < /proc/asound/card0/pcm0p/sub0/status | tr -s ' ' | cut -c1-120; }
ws() { for w in /sys/class/wakeup/wakeup*; do [ "$(cat $w/name 2>/dev/null)" = a6l_audio_be ] && { echo "a6l_audio_be active=$(cat $w/active_count) events=$(cat $w/event_count) total_ms=$(cat $w/total_time_ms)"; return; }; done; echo "a6l_audio_be ABSENT (unpatched snd-soc-sm8250)"; }
rpm() { [ -d $DBG/qcom_stats ] && for f in $DBG/qcom_stats/*; do printf '%s[%s] ' "${f##*/}" "$(grep -i count $f | tr -s ' ' | tr '\n' ' ')"; done; }
rst() { echo "$(cat $P/a6l_restore_events 2>/dev/null || echo NA)/$(cat $P/a6l_restored_regs 2>/dev/null)"; }
state() { log "STATE $1: SPK$(spk) restore=$(rst) | TFA $(tfa) | PCM $(pcm) | WS $(ws) | RPM $(rpm)"; }
hold() { echo a6l_test3 > /sys/power/wake_lock; }; release() { echo a6l_test3 > /sys/power/wake_unlock 2>/dev/null; }
pcm_idle() { i=0; while [ $i -lt 40 ] && ! grep -q closed /proc/asound/card0/pcm0p/sub0/status; do sleep 0.5; i=$((i+1)); done
             grep -q closed /proc/asound/card0/pcm0p/sub0/status && log "PCM idle after ${i}x0.5s" || log "WARNING PCM still busy after 20 s: $(pcm)"; }
# tinyplay with open retry; $1 label, $2 file. Leaves $PP = pid of the running tinyplay (0 if it never opened)
play() { PP=0; for try in 1 2 3; do pcm_idle; $TP "$2" -D 0 -d 0 > $W/tp-$1.out 2>&1 & p=$!; sleep 0.4
           if grep -q -i "cannot open\|Unable to open" $W/tp-$1.out; then log "PLAY $1 try $try: open failed: $(tr '\n' ' ' < $W/tp-$1.out | cut -c1-120)"; wait $p; sleep 1; continue; fi
           PP=$p; log "PLAY $1 started (try $try, pid $p)"; return 0; done; log "PLAY $1 FAILED to open 3x"; return 1; }
tone() { log "TONE $1: LISTEN ($2)"; state "tone$1-idle"; play $1 "$TONE" || return; k=0; good=0
         while kill -0 $PP 2>/dev/null && [ $k -lt 12 ]; do sleep 0.5; k=$((k+1)); clocked && good=$((good+1)); log "SNAP tone$1 +$((k*5/10)).$((k*5%10))s TFA $(tfa) | PCM $(pcm)"; done
         wait $PP; log "TONE $1 done: clocked in $good of $k samples, tinyplay out: $(tr '\n' ' ' < $W/tp-$1.out | cut -c1-100)"; }
# suspend via the Android protocol; returns 1 if refused (wakeup source active or event in progress)
# The kernel side of the protocol: reading wakeup_count BLOCKS while any wakeup source is active (that is how
# system_suspend waits); writing back a stale count fails with EINVAL. Both outcomes are logged.
susp_android() { echo 0 > /sys/class/rtc/rtc0/wakealarm; echo +$WAKE > /sys/class/rtc/rtc0/wakealarm; release
         t0=$(up); c=$(timeout 3 cat /sys/power/wakeup_count 2>/dev/null); t1=$(up)
         log "SUSPEND $1 wakeup_count read: '${c:-<blocked>}' after $(awk -v a=$t0 -v b=$t1 'BEGIN{printf "%.2f", b-a}') s | WS $(ws)"
         if [ -z "$c" ]; then
           # show the write side too: the count saved before the stream (C0) is stale now -> EINVAL expected
           if [ -n "${C0:-}" ]; then e=$( { echo $C0 > /sys/power/wakeup_count; } 2>&1 ); log "SUSPEND $1 stale wakeup_count write ($C0): rc=$? '$e'"; fi
           hold; log "SUSPEND $1 REFUSED: wakeup source active (read blocked 3 s)"; return 1; fi
         e=$( { echo $c > /sys/power/wakeup_count; } 2>&1 ); rcw=$?; log "SUSPEND $1 wakeup_count write ($c): rc=$rcw '$e'"
         if [ $rcw != 0 ]; then hold; log "SUSPEND $1 REFUSED: wakeup event since read"; return 1; fi
         n0=$(cat /sys/power/suspend_stats/success); log "SUSPEND $1 (android protocol, RTC +${WAKE}s)"; echo mem > /sys/power/state; r=$?; hold
         log "RESUMED $1 rc=$r success $n0 -> $(cat /sys/power/suspend_stats/success)"; return 0; }
susp_force() { echo 0 > /sys/class/rtc/rtc0/wakealarm; echo +$WAKE > /sys/class/rtc/rtc0/wakealarm; release
         n0=$(cat /sys/power/suspend_stats/success); log "SUSPEND $1 (FORCED mem, RTC +${WAKE}s)"; echo mem > /sys/power/state; r=$?; hold
         log "RESUMED $1 rc=$r success $n0 -> $(cat /sys/power/suspend_stats/success)"; }
trap 'release' EXIT
hold
log "START kernel=$(uname -r) lpi=$(md5sum /vendor/lib/modules/pinctrl-lpass-lpi.ko | cut -c1-8) sm8250=$(md5sum /vendor/lib/modules/snd-soc-sm8250.ko | cut -c1-8) be_wakelock=$(cat $S/a6l_be_wakelock 2>/dev/null || echo ABSENT) venus=$(getprop persist.vendor.a6l.venus) radio=$(getprop persist.vendor.a6l.radio)"
[ -f "$TONE" ] || { log "FAIL no tone file $TONE"; exit 2; }
# LONGTONE: unless given, build an 18 s wav (3x the PCM data of TONE) so scenario X has a stream that is still running
# well after the suspend request. TONE must be a canonical 44-byte-header PCM wav ("data" at offset 36).
le32() { n=$1; i=0; while [ $i -lt 4 ]; do printf "\\$(printf %o $((n & 255)))"; n=$((n >> 8)); i=$((i+1)); done; }
if [ -z "$LONGTONE" ]; then
  if [ "$(dd if="$TONE" bs=1 skip=36 count=4 2>/dev/null)" = data ]; then
    LONGTONE=$W/long.wav; d=$(( $(wc -c < "$TONE") - 44 ))
    { dd if="$TONE" bs=4 count=1 2>/dev/null; le32 $((36 + 3 * d)); dd if="$TONE" bs=1 skip=8 count=28 2>/dev/null; printf data; le32 $((3 * d))
      for r in 1 2 3; do dd if="$TONE" bs=44 skip=1 2>/dev/null; done; } > $LONGTONE
    LONGLEN=$(( 3 * d / $(( $(dd if="$TONE" bs=1 skip=28 count=4 2>/dev/null | od -An -tu4 | tr -d ' ') )) ))
    log "LONGTONE generated: $LONGTONE $(wc -c < $LONGTONE) bytes, ${LONGLEN} s"
  else LONGTONE=$TONE; LONGLEN=6; log "WARNING TONE header not canonical: scenario X uses the 6 s TONE (pass LONGTONE=<>=15 s wav>)"; fi
else LONGLEN=${LONGLEN:-?}; fi
[ -d $DBG/qcom_stats ] || { [ -f "$STATS" ] && insmod "$STATS" 2>/dev/null; }
state boot
tone 1 "speaker, before any suspend"
pcm_idle; susp_android 1; state after-1; tone 2 "speaker, after an idle suspend"
# scenario X1: suspend request while a stream runs (Android protocol)
log "SCENARIO X1: suspend request 1 s into a ${LONGLEN}-s stream (expect REFUSED with the sm8250 fix)"
C0=$(timeout 3 cat /sys/power/wakeup_count 2>/dev/null)   # idle count, to demonstrate the stale-write failure
# (round 16: the state() snapshot took ~4 s before the request; now the request comes first, snapshots after)
if play X1 "$LONGTONE"; then sleep 1; log "X1 request at +1 s, stream pid $PP alive=$(kill -0 $PP 2>/dev/null && echo y || echo n)"
   if susp_android X1; then log "X1 NOT refused (unpatched or stream already gone)"; state X1-after-resume
   else state X1-refused; fi
   k=0; while kill -0 $PP 2>/dev/null && [ $k -lt 8 ]; do sleep 0.5; k=$((k+1)); log "SNAP X1 +$k TFA $(tfa) | PCM $(pcm)"; done
   wait $PP 2>/dev/null; fi
state X1-end
# scenario X2: forced suspend while a stream runs (bypasses wakeup sources: shows the raw hardware behaviour)
if [ "$FORCE_X" = 1 ]; then
  log "SCENARIO X2: FORCED suspend 1 s into a stream (bypasses the fix on purpose)"
  if play X2 "$LONGTONE"; then sleep 1; log "X2 forced suspend at +1 s, TFA $(tfa)"; susp_force X2; state X2-after-resume
     k=0; while kill -0 $PP 2>/dev/null && [ $k -lt 10 ]; do sleep 0.5; k=$((k+1)); log "SNAP X2-after +$k TFA $(tfa) | PCM $(pcm)"; done; wait $PP 2>/dev/null; fi
  state X2-end; tone 3 "speaker, first NEW stream after the forced suspend"
fi
pcm_idle; susp_android 2; pcm_idle; susp_android 3; pcm_idle; susp_android 4; state after-4
tone 4 "speaker, after 3 more idle suspends"
if [ "$ANDROID_TONE" = 1 ]; then
  cp "$TONE" /sdcard/Download/a6l-tone.wav 2>/dev/null; log "ANDROID_TONE: am start VIEW (screen must be unlocked; LISTEN)"
  am start -W -a android.intent.action.VIEW -d file:///sdcard/Download/a6l-tone.wav -t audio/wav > $W/am.out 2>&1; log "am: $(tr '\n' ' ' < $W/am.out | cut -c1-160)"
  k=0; while [ $k -lt 12 ]; do sleep 0.5; k=$((k+1)); log "SNAP android +$k TFA $(tfa) | PCM $(pcm)"; done
fi
dmesg | grep -E 'A6L_LPI_RESTORE|PM: suspend (entry|exit)' | tail -n 30 | while read -r l; do log "KMSG $l"; done
log "DONE. PASS = tones 1,2,4 (and 3) clocked + heard; X1 REFUSED (fixed sm8250); restore events only after X2 (if any)"
