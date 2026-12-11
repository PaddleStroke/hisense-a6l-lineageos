#!/system/bin/sh
# audio-silent-20261008: phone test of the LPI pad-config restore (pinctrl-lpass-lpi + pinctrl-sdm660-lpass-lpi, fix/).
# Root shell on the phone. USB/adb drops during each suspend, so start it detached and pull the log afterwards:
#   adb -s A6LSERIAL push lpi-restore-test.sh /data/local/tmp/
#   adb -s A6LSERIAL shell 'su -c "nohup sh /data/local/tmp/lpi-restore-test.sh run > /data/local/tmp/lpi-test.log 2>&1 &"'
#   ... ~2 min, Pierre listens (4 speaker tones; 5th on the headset if one is plugged) ...
#   adb -s A6LSERIAL shell 'su -c cat /data/local/tmp/lpi-test.log'
# Modes: run (default) | regs (read-only snapshot) | swap D=<dir with the two .ko> (OPTIONAL live module swap, see below)
# Env: TONE=/data/local/tmp/tone.wav  TINYPLAY=tinyplay  TINYMIX=tinymix  WAKE=15 (s, RTC wake per suspend)
set -u
MODE=${1:-run}; TONE=${TONE:-/data/local/tmp/tone.wav}; TP=${TINYPLAY:-tinyplay}; TM=${TINYMIX:-tinymix}; WAKE=${WAKE:-15}
T=/sys/bus/i2c/devices/2-0034; P=/sys/module/pinctrl_lpass_lpi/parameters
log() { echo "$(cat /proc/uptime | cut -d' ' -f1) $*"; echo "A6L_LPI_TEST $*" > /dev/kmsg 2>/dev/null; }
[ -e /dev/mem ] || mknod /dev/mem c 1 1
# sdm660 LPI pin -> CFG register (base 0x15070000 + predefined offset): speaker TERT MI2S 4-7, PDM 18-25, DMIC 26-29
PINS="4:0x15073000 5:0x15073010 6:0x15074000 7:0x15074010 18:0x15078000 19:0x15078010 20:0x15078020 21:0x15078030
22:0x15078040 23:0x15078050 24:0x15078060 25:0x15078070 26:0x15079000 27:0x15079010 28:0x1507a000 29:0x1507a010"
lpi() { l=""; for pa in $PINS; do l="$l ${pa%%:*}=$(devmem ${pa#*:} 4 | sed 's/^0x0*/0x/')"; done; log "LPI_REGS $1:$l"
        s=""; for a in 0x15073000 0x15073010 0x15074000 0x15074010; do s="$s$(devmem $a 4)"; done
        case "$s" in *0x000000D0*0x000000D0*0x000000D0*0x000000D0*|*0x000000d0*0x000000d0*0x000000d0*0x000000d0*) log "LPI_SPK_PINS $1 OK (4x 0xd0)";;
             *) log "LPI_SPK_PINS $1 LOST ($s)";; esac; }
tfa10() { printf '\020' > $T/reg; b=$(dd if=$T/rw bs=2 count=1 2>/dev/null | od -An -tx1 | tr -s ' '); set -- $b
          v=$(( 0x${1:-0} << 8 | 0x${2:-0} )); printf '0x%04x CLKS=%d PLLS=%d AMPS=%d NOCLK=%d' $v $((v>>6&1)) $((v>>1&1)) $((v>>12&1)) $((v>>8&1)); }
params() { log "RESTORE_PARAMS events=$(cat $P/a6l_restore_events 2>/dev/null || echo NOT_PATCHED) regs=$(cat $P/a6l_restored_regs 2>/dev/null) mask=$(cat $P/a6l_last_restore_mask 2>/dev/null)"; }
tone() { log "TONE $1 in 3 s: LISTEN ($2)"; sleep 3
         $TP "$TONE" -D 0 -d 0 > /dev/null 2>&1 & pp=$!; sleep 1.5; st=$(tfa10); wait $pp; rc=$?
         case "$st" in *CLKS=1*PLLS=1*AMPS=1*) v=CLOCKED;; *) v=NO_CLOCK;; esac
         log "TONE $1 rc=$rc TFA_STATUS0 $st => $v"; }
susp() { n0=$(cat /sys/power/suspend_stats/success 2>/dev/null); echo 0 > /sys/class/rtc/rtc0/wakealarm
         echo +$WAKE > /sys/class/rtc/rtc0/wakealarm; log "SUSPEND $1 (RTC +${WAKE}s, success=$n0)"
         echo mem > /sys/power/state; r=$?; sleep 2; n1=$(cat /sys/power/suspend_stats/success 2>/dev/null)
         log "RESUMED $1 rc=$r success $n0 -> $n1"; [ "$n1" != "$n0" ] || log "WARNING suspend $1 did not complete (no LPASS collapse => not a test of the fix)"; }
case "$MODE" in
regs) lpi now; params; log "TFA $(tfa10)";;
run)
  log "START kernel=$(uname -r) mem_sleep=$(cat /sys/power/mem_sleep) lpi=$(md5sum /vendor/lib/modules/pinctrl-lpass-lpi.ko | cut -c1-8)"
  [ -e $P/a6l_restore_events ] && log "PATCHED pinctrl-lpass-lpi loaded" || log "WARNING unpatched pinctrl-lpass-lpi (expect LOST after suspend)"
  [ -f "$TONE" ] || { log "FAIL no tone file $TONE"; exit 2; }
  hp=$($TM -D 0 'Headphone Jack' 2>/dev/null | head -n 1); log "JACK '$hp'"
  case "$hp" in *On*) log "WARNING headphones plugged: speaker tones 1-4 will go to the headset; unplug for the speaker part";; esac
  lpi boot; params; tone 1 "speaker, before suspend"
  susp 1; lpi after-1; params; tone 2 "speaker, after 1 suspend"
  susp 2; susp 3; susp 4; lpi after-4; params; tone 3 "speaker, after 4 suspends"
  tone 4 "speaker, again (stream restart)"
  hp=$($TM -D 0 'Headphone Jack' 2>/dev/null | head -n 1)
  case "$hp" in *On*) lpi headset; tone 5 "HEADSET (PDM pins), after 4 suspends";; *) log "SKIP headset tone (no jack: '$hp')";; esac
  dmesg | grep -E 'A6L_LPI_RESTORE' | tail -n 12 | while read -r l; do log "KMSG $l"; done
  log "DONE: PASS if LPI_SPK_PINS OK after every suspend, tones 1-4 CLOCKED and heard (5 on the headset if plugged)";;
swap)
  # OPTIONAL live swap (no vendor flash): releases both LPI consumers (amp 2-0034, card 'sound'), reloads the two modules,
  # re-binds. If rmmod refuses (busy) nothing is lost: re-bind and reboot; then use the vendor build instead.
  D=${D:-/data/local/tmp/lpi-fix}; for m in pinctrl-lpass-lpi pinctrl-sdm660-lpass-lpi; do [ -f $D/$m.ko ] || { log "FAIL missing $D/$m.ko"; exit 2; }; done
  stop vendor.a6l-q6voiced; stop vendor.a6l-audio-route; stop vendor.audio-hal-aidl; stop audioserver
  echo 2-0034 > /sys/bus/i2c/drivers/tfa98xx/unbind; echo sound > /sys/bus/platform/drivers/snd-sm8250/unbind; sleep 1
  grep -E '^pinctrl_(sdm660_)?lpass_lpi ' /proc/modules | while read -r l; do log "MOD $l"; done
  ok=1; rmmod pinctrl_sdm660_lpass_lpi && rmmod pinctrl_lpass_lpi || ok=0
  if [ $ok = 1 ]; then insmod $D/pinctrl-lpass-lpi.ko && insmod $D/pinctrl-sdm660-lpass-lpi.ko || log "FAIL insmod (reboot)"; else log "rmmod refused: reboot and use the vendor build"; fi
  echo 2-0034 > /sys/bus/i2c/drivers/tfa98xx/bind; echo sound > /sys/bus/platform/drivers/snd-sm8250/bind; sleep 2
  start audioserver; start vendor.audio-hal-aidl; start vendor.a6l-audio-route; start vendor.a6l-q6voiced
  grep -q 'Hisense A6L' /proc/asound/cards && log "card back" || log "WARNING card not back (reboot)"
  [ -e $P/a6l_restore_events ] && log "SWAP OK: patched module active" || log "SWAP FAILED: unpatched";;
*) echo "usage: $0 run|regs|swap"; exit 2;;
esac
