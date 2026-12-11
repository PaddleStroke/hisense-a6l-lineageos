#!/system/bin/sh
# audio-silent-20261008, test v2 (after round14-test1): same sequence as lpi-restore-test.sh run, plus everything needed to
# tell an unclocked stream from a stream that never reached the amp, and a clobbered-pins boot from a clean one.
# Root shell. USB drops in suspend: run detached and pull the log afterwards:
#   adb -s A6LSERIAL push lpi-restore-test2.sh qcom_stats.ko /data/local/tmp/
#   adb -s A6LSERIAL shell 'su -c "nohup sh /data/local/tmp/lpi-restore-test2.sh > /data/local/tmp/lpi-test2.log 2>&1 &"'
#   adb -s A6LSERIAL shell 'su -c cat /data/local/tmp/lpi-test2.log'      (+ dmesg > dmesg.txt, as for test1)
# Read-only except: insmod qcom_stats.ko (RPM sleep counters, debugfs only), RTC wake alarm + `mem` suspends, tinyplay.
# Env: TONE=/data/local/tmp/tone.wav TINYPLAY=tinyplay TINYMIX=tinymix WAKE=15 STATS=/data/local/tmp/qcom_stats.ko GPIODBG=1
#      NSUSP="1 1 3" (suspends before tone 2, 3, 4...; default = test1 sequence: 1, then 3 more)
set -u
TONE=${TONE:-/data/local/tmp/tone.wav}; TP=${TINYPLAY:-tinyplay}; TM=${TINYMIX:-tinymix}; WAKE=${WAKE:-15}
STATS=${STATS:-/data/local/tmp/qcom_stats.ko}; GPIODBG=${GPIODBG:-1}; NSUSP=${NSUSP:-"1 3"}
T=/sys/bus/i2c/devices/2-0034; P=/sys/module/pinctrl_lpass_lpi/parameters; W=/data/local/tmp/lpi2; mkdir -p $W
DBG=/sys/kernel/debug; mount | grep -q " $DBG " || mount -t debugfs none $DBG 2>/dev/null
up() { cut -d' ' -f1 /proc/uptime; }
log() { echo "$(up) $*"; echo "A6L_LPI2 $*" > /dev/kmsg 2>/dev/null; }
[ -e /dev/mem ] || mknod /dev/mem c 1 1
printf '\000\001\002\003\004\005\006\007\010\011\012\013\014\015\016\017\020\021\022\023\024' > $W/regbytes
treg() { dd if=$W/regbytes of=$T/reg conv=notrunc bs=1 skip=$1 count=1 2>/dev/null; set -- $(dd if=$T/rw bs=2 count=1 2>/dev/null | od -An -tx1)
         printf '%04x' $(( 0x${1:-0} << 8 | 0x${2:-0} )); }
# TFA9894: 00 SYS_CTRL0 (b0 PWDN b3 AMPE) | 10 STATUS0 (b1 PLLS b2 OTDS(ok) b3 OVDS(ok) b4 UVDS(ok) b5 OCDS b6 CLKS b8 NOCLK
#          b9 ACS b11 SWS b12 AMPS b13 AREFS b14 ADCCR) | 11 STATUS1 | 13 STATUS3 | 14 (b3-6 MANSTATE)
tfa() { s0=$(treg 0); st=$(treg 16); v=$((0x$st))
        echo "00=$s0 10=$st 11=$(treg 17) 13=$(treg 19) 14=$(treg 20) [PWDN=$((0x$s0&1)) PLLS=$((v>>1&1)) CLKS=$((v>>6&1)) NOCLK=$((v>>8&1)) ACS=$((v>>9&1)) AMPS=$((v>>12&1))]"; }
PINS="4:0x15073000 5:0x15073010 6:0x15074000 7:0x15074010 18:0x15078000 19:0x15078010 20:0x15078020 21:0x15078030 26:0x15079000 28:0x1507a000"
lpi() { l=""; for pa in $PINS; do l="$l ${pa%%:*}=$(devmem ${pa#*:} 4 | sed 's/^0x0*/0x/')"; done; echo "$l"; }
pcm() { tr '\n' ' ' < /proc/asound/card0/pcm0p/sub0/status | tr -s ' ' | cut -c1-160; }
CARD=$(ls -d "$DBG/asoc/Hisense A6L" 2>/dev/null)
dpcm() { for l in MultiMedia1 "Speaker Playback"; do [ -f "$CARD/$l/state" ] && printf '%s: %s | ' "$l" "$(tr '\n' ' ' < "$CARD/$l/state" | tr -s ' ' | cut -c1-140)"; done; }
afe() { for w in TERT_MI2S_RX "Tertiary MI2S Playback" MM_DL1; do f=$(find "$CARD" -path "*dapm/$w" 2>/dev/null | head -n 1); [ -n "$f" ] && printf '%s=%s | ' "$w" "$(head -n 1 "$f")"; done; }
rproc() { for r in /sys/class/remoteproc/remoteproc*; do printf '%s=%s ' "$(cat $r/name)" "$(cat $r/state)"; done; }
gpio() { [ "$GPIODBG" = 1 ] || return; grep -E '^ *gpio(76|77) ' $DBG/gpio 2>/dev/null | tr -s ' ' | tr '\n' '|'; }
reg() { for r in /sys/class/regulator/regulator.*; do case "$(cat $r/name 2>/dev/null)" in *l13*|*L13*) printf '%s %s %suV users=%s ' "$(cat $r/name)" "$(cat $r/state 2>/dev/null)" "$(cat $r/microvolts 2>/dev/null)" "$(cat $r/num_users 2>/dev/null)";; esac; done; }
rpm() { [ -d $DBG/qcom_stats ] || return; for f in $DBG/qcom_stats/*; do printf '%s[%s] ' "${f##*/}" "$(grep -i -E 'count' $f | tr -s ' ' | tr '\n' ' ' | cut -c1-40)"; done; }
snap() { log "SNAP $1: TFA $(tfa) | PCM $(pcm) | DPCM $(dpcm) | DAPM $(afe)"; }
# venus / CX-MX genpd state (the variable under test: venus loaded vs persist.vendor.a6l.venus=0)
gpd() { awk '/^[a-z]/ && ($1 ~ /^(venus|venus_core0|cx|cx_ao|cx_vfl|mx|mx_ao|mx_vfl|mdss|camss_top|hlos1_vote_lpass_adsp_gdsc)$/) {printf "%s=%s/%s ", $1, $2, $3}' $DBG/pm_genpd/pm_genpd_summary 2>/dev/null
        v=$(ls -d /sys/bus/platform/devices/cc00000.video-codec 2>/dev/null); [ -n "$v" ] && printf 'venus_rpm=%s ' "$(cat $v/power/runtime_status 2>/dev/null)"; }
state() { log "STATE $1: LPI$(lpi) | rproc $(rproc) | L13 $(reg) | GPIO $(gpio) | restore=$(cat $P/a6l_restore_events 2>/dev/null)/$(cat $P/a6l_restored_regs 2>/dev/null) | RPM $(rpm) | GENPD $(gpd)"; }
LASTRES=0
tone() { log "TONE $1 in 3 s: LISTEN ($2), $(awk -v r=$LASTRES '{printf "%.1f", $1-r}' /proc/uptime) s after the last resume"
         snap "tone$1-idle"; sleep 3; t0=$(up)
         $TP "$TONE" -D 0 -d 0 > $W/tp$1.out 2>&1 & pp=$!
         for i in 1 2 3 4 5 6; do sleep 0.5; kill -0 $pp 2>/dev/null && a=run || a=EXITED; snap "tone$1-+$((i*5/10)).$((i*5%10))s tinyplay=$a"; done
         wait $pp; rc=$?; t1=$(up)
         log "TONE $1 tinyplay rc=$rc ran $(awk -v a=$t0 -v b=$t1 'BEGIN{printf "%.2f", b-a}') s (tone length 6 s) out: $(tr '\n' ' ' < $W/tp$1.out | cut -c1-200)"
         snap "tone$1-after"; }
susp() { n0=$(cat /sys/power/suspend_stats/success 2>/dev/null); echo 0 > /sys/class/rtc/rtc0/wakealarm; echo +$WAKE > /sys/class/rtc/rtc0/wakealarm
         log "SUSPEND $1 (RTC +${WAKE}s, success=$n0)"; echo mem > /sys/power/state; r=$?; LASTRES=$(up)
         log "RESUMED $1 rc=$r success $n0 -> $(cat /sys/power/suspend_stats/success 2>/dev/null)"; state "after-susp$1"; }
log "START kernel=$(uname -r) lpi=$(md5sum /vendor/lib/modules/pinctrl-lpass-lpi.ko | cut -c1-8) airplane=$(settings get global airplane_mode_on 2>/dev/null) jack='$($TM -D 0 'Headphone Jack' 2>/dev/null | head -n 1)'"
log "CONFIG venus=$(getprop persist.vendor.a6l.venus)/$(getprop vendor.a6l.venus) radio=$(getprop persist.vendor.a6l.radio) modules: $(grep -o -E '^(venus_core|venus_enc|venus_dec|ath10k_snoc|qcom_q6v5_mss|ipa2_lite) ' /proc/modules | tr '\n' ' ')"
[ -f "$TONE" ] || { log "FAIL no tone file $TONE"; exit 2; }
[ -d $DBG/qcom_stats ] || { [ -f "$STATS" ] && insmod "$STATS" 2>/dev/null; [ -d $DBG/qcom_stats ] && log "qcom_stats loaded: $(ls $DBG/qcom_stats | tr '\n' ' ')" || log "no qcom_stats (RPM sleep counters unavailable)"; }
log "AF: $(dumpsys media.audio_flinger 2>/dev/null | grep -i -E 'standby|^Output thread' | head -n 6 | tr '\n' '|' | cut -c1-300)"
state boot; tone 1 "speaker, before suspend"
n=1; k=2; for c in $NSUSP; do j=0; while [ $j -lt $c ]; do susp $n; n=$((n+1)); j=$((j+1)); done
  log "AF: $(dumpsys media.audio_flinger 2>/dev/null | grep -i -E 'standby|^Output thread' | head -n 6 | tr '\n' '|' | cut -c1-300)"
  tone $k "speaker, after $((n-1)) suspend(s)"; k=$((k+1)); done
tone $k "speaker, stream restart"
dmesg | grep -E 'A6L_LPI_RESTORE|tfa|q6afe|q6asm|q6routing|ASoC|dpcm' | tail -n 20 | while read -r l; do log "KMSG $l"; done
log "DONE"
