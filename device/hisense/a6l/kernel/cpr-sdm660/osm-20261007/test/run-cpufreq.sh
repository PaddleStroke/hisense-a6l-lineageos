#!/system/bin/sh
# A6L cpufreq-20261007 phone test helper, rev 2 (normal smartphone bring-up). POSIX sh / mksh / toybox. Run as root:
#   adb push cpufreq-20261007/modules /data/local/tmp/cpufreq/modules ; adb push cpufreq-20261007/test /data/local/tmp/cpufreq/test
#   adb shell su -c 'cd /data/local/tmp/cpufreq && MODE=... sh test/run-cpufreq.sh'
# Modes (MODE=):
#   diag     READ-ONLY: insmod a6l_cpuclk_diag.ko groups=$DIAG_GROUPS (1 OSM/CPRh/SAW, 2 APCS RCG + LMH RCG, 4 speed, 8 PLLs), rmmod
#   pre      read-only GO/NOGO (cpufreq absent, temperatures, battery, baseline loop times per cluster)
#   load     insmod a6l_cpr3.ko [a6l_oloop_ceiling=1 if CEILING=1] [a6l_closed_loop=1 if CLOSED=1], then a6l_cpufreq_osm.ko
#            (full stock table, no cap unless PWR=/PERF= kHz). VOLTAGE/CLOCK-AFFECTING; not unloadable: rollback = reboot.
#   check    read-only: policies, driver, governor, frequencies, stats, cooling devices, CPR corner table (dmesg)
#   bench    normal test, schedutil: idle -> single-core load on a silver then a gold CPU -> all 8 CPUs for $SUSTAIN s ->
#            idle again; samples per-policy frequency, loop time, temperatures, battery every $STEP s.
#            Checks the clock rises under load and falls at idle. Aborts (load killed) at CPU zone >= $TMAX or battery >= $BMAX.
#   sweep    pins every enabled frequency in turn (min=max), loop time per step (each OPP proven to run), then restores
#   restore  governor schedutil, min = lowest, max = highest enabled
# Everything is appended to $LOG (synced) so the last line survives a hang/reset.
MODE=${MODE:-check}; DIAG_GROUPS=${DIAG_GROUPS:-1}
TMAX=${TMAX:-85000}; BMAX=${BMAX:-500}; START_TMAX=${START_TMAX:-60000}; START_BMAX=${START_BMAX:-450}
SUSTAIN=${SUSTAIN:-180}; STEP=${STEP:-5}; HOLD=${HOLD:-2}
LOG=${LOG:-/data/local/tmp/cpufreq/a6l-cpufreq.log}
C=/sys/devices/system/cpu/cpufreq
log() { echo "$*"; echo "$(date +%H:%M:%S) $*" >> $LOG; sync; }
die() { log "ABORT: $*"; exit 1; }
[ "$(id -u)" = 0 ] || die "run as root"
# milliseconds: mksh $EPOCHREALTIME (sec.usec, usec always 6 digits) when present, else /proc/uptime (sec.cc, 10 ms).
# rev 1 bug: "date +%s%N" concatenation; a %N that is not zero-padded gives a wrong number -> negative loop times.
now_ms() {
  if [ -n "$EPOCHREALTIME" ]; then t=$EPOCHREALTIME; d=6; else read t x < /proc/uptime; d=2; fi
  s=${t%.*}; f=$(echo "${t#*.}" | cut -c1-$d | sed 's/^0*//'); [ -n "$f" ] || f=0
  if [ $d = 6 ]; then echo $(( s * 1000 + f / 1000 )); else echo $(( s * 1000 + f * 10 )); fi
}
# toybox taskset takes a HEX mask (rev 1 bug: decimal $((1<<4)) = 16 was read as 0x16 = cpus 1,2,4)
mask() { printf '%x' $((1 << $1)); }
# one silver and one gold logical CPU, from MIDR (A6L: cpu0,5-7 = 0x801 silver, cpu1-4 = 0x800 gold; NOT 0-3/4-7)
cpus_sg() { s=; g=; for c in 0 1 2 3 4 5 6 7; do m=$(cat /sys/devices/system/cpu/cpu$c/regs/identification/midr_el1 2>/dev/null); case $m in *8014) [ -z "$s" ] && s=$c;; *8002) [ -z "$g" ] && g=$c;; esac; done; echo "${s:-0} ${g:-1}"; }
spin() { i=0; while [ $i -lt ${1:-200000} ]; do i=$((i+1)); done; }
loop_ms() { a=$(now_ms); taskset $(mask $1) sh -c 'i=0; while [ $i -lt 200000 ]; do i=$((i+1)); done'; b=$(now_ms); echo $((b - a)); }
cputemp() { m=0; n=-; for z in /sys/class/thermal/thermal_zone*; do ty=$(cat $z/type 2>/dev/null); case $ty in cpu*|pwr-cluster*|cpuss*) t=$(cat $z/temp 2>/dev/null); [ -n "$t" ] && [ "$t" -gt "$m" ] && { m=$t; n=$ty; };; esac; done; echo "$m $n"; }
allzones() { for z in /sys/class/thermal/thermal_zone*; do printf '%s=%s ' "$(cat $z/type 2>/dev/null)" "$(cat $z/temp 2>/dev/null)"; done; }
battemp() { for p in /sys/class/power_supply/*; do [ "$(cat $p/type 2>/dev/null)" = Battery ] && [ -r $p/temp ] && { cat $p/temp; return; }; done; echo 0; }
batinfo() { for p in /sys/class/power_supply/*; do [ "$(cat $p/type 2>/dev/null)" = Battery ] && echo "bat cap=$(cat $p/capacity 2>/dev/null)% uA=$(cat $p/current_now 2>/dev/null) uV=$(cat $p/voltage_now 2>/dev/null) temp=$(cat $p/temp 2>/dev/null) status=$(cat $p/status 2>/dev/null)"; done; }
freqs() { for p in $C/policy*; do printf '%s=%s ' "$(basename $p)" "$(cat $p/scaling_cur_freq 2>/dev/null)"; done; }
cdevs() { for d in /sys/class/thermal/cooling_device*; do t=$(cat $d/type); case $t in cpufreq*) printf '%s:%s/%s ' "$t" "$(cat $d/cur_state)" "$(cat $d/max_state)";; esac; done; }
LOADPIDS=
stopload() { for p in $LOADPIDS; do kill $p 2>/dev/null; done; LOADPIDS=; }
startload() { for c in "$@"; do taskset $(mask $c) sh -c 'while :; do :; done' & LOADPIDS="$LOADPIDS $!"; done; }
guard() { set -- $(cputemp); bt=$(battemp); if [ "$1" -ge "$TMAX" ] || [ "$bt" -ge "$BMAX" ]; then stopload; die "temperature limit: cpu $1 ($2) / battery $bt"; fi; }
trap 'stopload' EXIT INT TERM
# rev 5: per-CPU liveness without any module: a pinned 'echo' per CPU; a CPU that does not run it within 2 s is reported
alive() { d=/data/local/tmp/cpufreq/alive.$$; rm -rf $d; mkdir -p $d
  for c in 0 1 2 3 4 5 6 7; do ( taskset $(mask $c) sh -c "echo ok > $d/$c" ) & done; sleep 2
  a=; m=; for c in 0 1 2 3 4 5 6 7; do if [ -s $d/$c ]; then a="$a$c"; else m="$m$c"; fi; done
  echo "alive cpus [$a] missing [${m:-none}]"; rm -rf $d; }
# synced kernel-log follower (every dmesg -w line; sync every 0.3 s)
follow() { KLOG=${KLOG:-${LOG%.log}-kmsg.txt}; echo "=== follow $(date +%T) MODE=$MODE STOP=$STOP ===" >> $KLOG; dmesg -w >> $KLOG 2>/dev/null & FPID=$!; ( while :; do sync; sleep 0.3; done ) & SPID=$!; sleep 1; }
sample() { set -- $(cputemp); log "$1 | $(freqs)| cpu=$2:$1 bat=$(battemp) $(cdevs)"; }

case $MODE in
diag)
  # rev 6: groups 0x10/0x20/0x40/0x80 read never-read registers and wait 20 s with IPI liveness after each block
  # (one load can take up to ~90 s); the synced follower keeps the last block if the phone dies.
  grep -q '^a6l_cpuclk_diag ' /proc/modules && rmmod a6l_cpuclk_diag
  follow; log "before: $(alive)"
  log "diag groups=$DIAG_GROUPS (read-only)"; taskset 1 insmod ./modules/a6l_cpuclk_diag.ko groups=$DIAG_GROUPS || die "insmod diag failed"
  log "after: $(alive)"
  dmesg | grep A6L_DIAG | tail -400 | tee -a $LOG; sync; rmmod a6l_cpuclk_diag; log "diag done"; kill $FPID $SPID 2>/dev/null ;;
pre)
  log "pre: kernel $(uname -r) dt-marker=$(cat /proc/device-tree/chosen/hisense,a6l-cpufreq 2>/dev/null | tr -d '\0')"
  log "policies: $(ls -d $C/policy* 2>/dev/null | wc -l)  modules: $(grep -E 'a6l_cpr3|a6l_cpufreq_osm' /proc/modules | cut -d' ' -f1 | tr '\n' ' ')"
  log "cpu parts: $(grep -E 'CPU part' /proc/cpuinfo | awk '{print $NF}' | tr '\n' ' ')  midr: $(cat /sys/devices/system/cpu/cpu[0-7]/regs/identification/midr_el1 2>/dev/null | tr '\n' ' ')"
  set -- $(cputemp); log "cpu max $1 ($2); battery $(battemp); zones: $(allzones)"; batinfo | tee -a $LOG
  for c in $(cpus_sg); do log "loop cpu$c: $(loop_ms $c) ms (200000 shell iterations)"; done
  set -- $(cputemp)
  [ "$1" -lt "$START_TMAX" ] && [ "$(battemp)" -lt "$START_BMAX" ] && log "PRE GO" || log "PRE NOGO (cpu >= $START_TMAX or battery >= $START_BMAX)" ;;
load)
  # rev 3 stepping (after the Load-1 freeze): STOP=N (osm a6l_stop_at), CSTOP=N (cpr3 a6l_cpr_stop_at, 100+10*thread+k),
  # rev 7: STOP is an EXACT marker (order: 0 13 11 12 1 2 7 8 9 3 4 5 6, then 20+/40+), SETTLE=ms liveness at the stop (6000), CONSOLE=1 pr_emerg.
  # DELAY=ms per step (default 700), DOMAINS=1|2|3 (1 silver, 2 gold), SAW=1 to run the L2 SAW AVS init (off by default since rev 6), SNAP=0 no snapshots.
  # A follower (dmesg -w + sync loop) streams every A6L_ line to $KLOG during the insmods, so a freeze keeps its last step.
  ls -d $C/policy* > /dev/null 2>&1 && die "cpufreq already present (reboot first)"
  grep -q '^a6l_cpufreq_osm ' /proc/modules && die "a6l_cpufreq_osm already loaded (reboot first)"
  set -- $(cputemp); [ "$1" -lt "$START_TMAX" ] || die "too warm to start (cpu $1 $2)"
  D=${DELAY:-700}; KLOG=${KLOG:-${LOG%.log}-kmsg.txt}
  p3=" a6l_step_delay_ms=$D"; [ "$CEILING" = 1 ] && p3="$p3 a6l_oloop_ceiling=1"; [ "$CLOSED" = 1 ] && p3="$p3 a6l_closed_loop=1"; [ -n "$CSTOP" ] && p3="$p3 a6l_cpr_stop_at=$CSTOP"
  po=" a6l_step_delay_ms=$D"; [ -n "$PWR" ] && po="$po max_pwr_khz=$PWR"; [ -n "$PERF" ] && po="$po max_perf_khz=$PERF"
  [ -n "$STOP" ] && po="$po a6l_stop_at=$STOP"; [ -n "$DOMAINS" ] && po="$po a6l_domains=$DOMAINS"
  [ "$SAW" = 1 ] && po="$po a6l_saw_init=1"; [ "$SNAP" = 0 ] && po="$po a6l_snapshots=0"
  [ -n "$SETTLE" ] && po="$po a6l_settle_ms=$SETTLE"; [ "$CONSOLE" = 1 ] && po="$po a6l_console=1"
  [ "$SETTLEIPI" = 0 ] && po="$po a6l_settle_ipi=0"; [ "$RDTRACE" = 0 ] && po="$po a6l_rd_trace=0"
  [ "$SELFTEST" = 0 ] && po="$po a6l_selftest=0"; [ "$SELFTESTSAW" = 1 ] && po="$po a6l_selftest_saw=1"
  [ "$SETALT" = 1 ] && po="$po a6l_set_alt=1"; [ "$KEEPAC" = 1 ] && po="$po a6l_drop_assigned_clocks=0"
  follow; log "before: $(alive)"
  if grep -q '^a6l_cpr3 ' /proc/modules; then log "a6l_cpr3 already loaded (MODE=cpr3only earlier this boot): reused"
  else log "taskset 1 insmod a6l_cpr3.ko$p3"; taskset 1 insmod ./modules/a6l_cpr3.ko $p3 || die "insmod a6l_cpr3 failed"; fi
  log "taskset 1 insmod a6l_cpufreq_osm.ko$po  (pinned to cpu0 = silver; stepping; follow $KLOG)"
  taskset 1 insmod ./modules/a6l_cpufreq_osm.ko $po; rc=$?
  log "after insmod: $(alive)"
  sleep 1; log "insmod a6l_cpufreq_osm rc=$rc (an a6l_stop_at stop returns an error by design)"
  dmesg | grep -E 'A6L_|cpufreq|cpr3' | tail -400 >> $LOG; sync
  log "last step: $(dmesg | grep -E 'A6L_STEP|A6L_CPR_STEP' | tail -1)"
  kill $FPID $SPID 2>/dev/null
  log "policies now: $(ls -d $C/policy* 2>/dev/null | tr '\n' ' ')"; MODE=check sh $0 ;;
cpr3only)
  # rev 5 test (a): a6l_cpr3.ko alone (no OSM module), then 60 s of liveness checks, everything synced
  grep -q '^a6l_cpr3 ' /proc/modules && die "a6l_cpr3 already loaded (reboot first)"
  follow; log "before: $(alive)"
  p3=" a6l_step_delay_ms=${DELAY:-700}"; [ "$CEILING" = 1 ] && p3="$p3 a6l_oloop_ceiling=1"
  log "taskset 1 insmod a6l_cpr3.ko$p3 (pinned to cpu0, silver)"; taskset 1 insmod ./modules/a6l_cpr3.ko $p3; log "insmod rc=$?"
  i=0; while [ $i -lt 12 ]; do sleep 3; log "t+$((i*5+5))s $(alive) cpu=$(cputemp)"; i=$((i+1)); done
  dmesg | grep -E 'A6L_|cpr3' | tail -80 >> $LOG; log "CPR3ONLY DONE"; kill $FPID $SPID 2>/dev/null ;;
check)
  for p in $C/policy*; do [ -d $p ] || continue
    log "$(basename $p): cpus=$(cat $p/related_cpus) drv=$(cat $p/scaling_driver) gov=$(cat $p/scaling_governor) cur=$(cat $p/scaling_cur_freq) min=$(cat $p/scaling_min_freq) max=$(cat $p/scaling_max_freq) cpuinfo=[$(cat $p/cpuinfo_min_freq)-$(cat $p/cpuinfo_max_freq)] avail=[$(cat $p/scaling_available_frequencies)]"
    log "  time_in_state: $(cat $p/stats/time_in_state 2>/dev/null | tr '\n' ' ')"; done
  log "cooling: $(cdevs)"; set -- $(cputemp); log "cpu max $1 ($2); battery $(battemp)"; batinfo | tee -a $LOG
  dmesg | grep -E 'A6L_CPR (speed|t[01] corner|fuse open-loop)|CLAMPED|A6L_OSM( d[01]: (enabled|index)|: speed| domain)' | tail -60 | tee -a $LOG; sync ;;
bench)
  ls -d $C/policy* > /dev/null 2>&1 || die "no cpufreq"; MODE=restore sh $0 > /dev/null
  log "BENCH start (schedutil, abort cpu >= $TMAX battery >= $BMAX); $(batinfo)"
  log "idle 10 s"; i=0; while [ $i -lt 2 ]; do sleep $STEP; sample; i=$((i+1)); done
  for c in $(cpus_sg); do
    log "single-core load on cpu$c (20 s)"; startload $c; i=0
    while [ $i -lt 4 ]; do sleep $STEP; guard; sample; i=$((i+1)); done; stopload
    log "single-core loop cpu$c: $(loop_ms $c) ms"
  done
  log "multi-core load: 8 CPUs for $SUSTAIN s"; startload 0 1 2 3 4 5 6 7; t0=$(now_ms)
  while [ $(( $(now_ms) - t0 )) -lt $((SUSTAIN * 1000)) ]; do sleep $STEP; guard; sample; done
  stopload; log "multi-core done; $(batinfo)"
  log "idle 20 s (clock must fall)"; i=0; while [ $i -lt 4 ]; do sleep $STEP; sample; i=$((i+1)); done
  for c in $(cpus_sg); do log "loop cpu$c after bench: $(loop_ms $c) ms"; done
  MODE=check sh $0 > /dev/null; log "BENCH DONE: zones $(allzones)" ;;
sweep)
  ls -d $C/policy* > /dev/null 2>&1 || die "no cpufreq"
  for p in $C/policy*; do c=$(cut -d' ' -f1 $p/related_cpus)
    for f in $(cat $p/scaling_available_frequencies); do guard
      echo $f > $p/scaling_max_freq; echo $f > $p/scaling_min_freq; echo $f > $p/scaling_max_freq; sleep $HOLD
      set -- $(cputemp); log "SWEEP $(basename $p) f=$f cur=$(cat $p/scaling_cur_freq) loop_cpu$c=$(loop_ms $c)ms cpu=$1"
    done; done
  MODE=restore sh $0; log "SWEEP DONE" ;;
restore)
  for p in $C/policy*; do echo schedutil > $p/scaling_governor 2>/dev/null
    lo=$(tr ' ' '\n' < $p/scaling_available_frequencies | grep . | sort -n | head -1); hi=$(tr ' ' '\n' < $p/scaling_available_frequencies | grep . | sort -n | tail -1)
    echo $lo > $p/scaling_min_freq; echo $hi > $p/scaling_max_freq; echo $lo > $p/scaling_min_freq
    log "$(basename $p) restored [$lo-$hi] $(cat $p/scaling_governor)"; done ;;
*) die "unknown MODE=$MODE" ;;
esac
