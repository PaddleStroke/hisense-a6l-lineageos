#!/vendor/bin/sh
# A6L reboot guard (fix A, firmware/extracted/reboot-hang-20261006/README.md). Started by init at the beginning of the
# shutdown sequence (service a6l_reboot_guard is "shutdown critical"). Runs from /vendor (never unmounted), holds no
# file on /data or /metadata, writes only to /dev/kmsg, /proc/sysrq-trigger and /proc/sys/kernel.
# Properties (optional): persist.vendor.a6l.rebootguard.khang (s in reboot(2), default 15, 0 = off; without fix B the
#                        APSS WDT armed by watchdogd bites 30 s after init SIGTERMs watchdogd, just before reboot(2))
#                        persist.vendor.a6l.rebootguard.uhang (s before reboot(2), default 0 = rely on init's monitor)
# G10 (11 Dec 2026, review-20261211 general finding 10): the hang action no longer resets at once.
#   1. sysrq s (emergency sync, done by a kernel worker: it cannot block this script), then SYNC_WAIT s for it.
#   2. a power-off request (sys.powerctl = "shutdown" or "shutdown,<reason>": power menu, empty battery, thermal) gets
#      sysrq o first (kernel_power_off from a worker), so a slow power-off at an empty battery or a thermal shutdown
#      does not come back as a restart. Only if the phone still runs OFF_WAIT s later is it reset.
#   3. sysrq b (emergency_restart), as before: every hang of the shutdown path still ends in a reset at the latest.
# A6L_RG_ROOT (host tests only, rom/tests/test-rom-static.sh) prefixes every file path; empty on the phone.
trap '' HUP INT TERM PIPE
R=${A6L_RG_ROOT:-}
SYNC_WAIT=3; OFF_WAIT=10
log() { echo "<3>a6l_reboot_guard: $*" > $R/dev/kmsg 2>/dev/null; }
now() { read a b < $R/proc/uptime; echo "${a%.*}"; }
nr() { s=$(cat $R/proc/1/syscall 2>/dev/null); echo "${s%% *}"; }
khang=$(getprop persist.vendor.a6l.rebootguard.khang); khang=${khang:-15}
uhang=$(getprop persist.vendor.a6l.rebootguard.uhang); uhang=${uhang:-0}
# user-build-20261012: under SELinux enforcing (every user build) no domain may ptrace init (`neverallow * init:process
# ptrace`, system/sepolicy/private/init.te), so /proc/1/syscall is unreadable and the reboot(2) detection below never
# fires. Then (and only then, and only if the property is unset) use a wall-clock budget from the start of the shutdown:
# a normal shutdown + reboot(2) takes < 20 s here; init's own monitor (300 s -> sysrq c -> panic=5) stays the last resort.
[ -z "$(nr)" ] && [ -z "$(getprop persist.vendor.a6l.rebootguard.uhang)" ] && uhang=40
t0=$(now); tsys=; cmd=$(getprop sys.powerctl)
# G10: init's own words for the request (system/core/init/reboot.cpp HandlePowerctlMessage): "shutdown[,<reason>]" is a
# power-off (also "shutdown,thermal"), "reboot[,<target>]" a restart. Anything else (empty, unknown) counts as a restart.
case "$cmd" in shutdown|shutdown,*) off=1;; *) off=0;; esac
log "armed: '$cmd' mode=$(cat $R/sys/kernel/reboot/mode) panic=$(cat $R/proc/sys/kernel/panic) khang=$khang uhang=$uhang off=$off"

trip() {
	log "HANG ($1) '$cmd' after $(( $(now) - t0 )) s; init syscall=$(nr)"
	log "init stack: $(tr '\n' '|' < $R/proc/1/stack 2>/dev/null)"
	echo w > $R/proc/sysrq-trigger
	sleep 2
	log "init stack: $(tr '\n' '|' < $R/proc/1/stack 2>/dev/null) -> sysrq s, ${SYNC_WAIT} s"
	echo s > $R/proc/sysrq-trigger
	sleep $SYNC_WAIT
	if [ $off = 1 ]; then
		log "power-off request -> sysrq o; sysrq b in ${OFF_WAIT} s if the phone still runs"
		echo o > $R/proc/sysrq-trigger
		sleep $OFF_WAIT
		log "still running ${OFF_WAIT} s after sysrq o"
	fi
	log "-> sysrq b"
	sleep 1
	echo b > $R/proc/sysrq-trigger
	exit 0
}

while :; do
	sleep 1
	t=$(now)
	if [ -z "$tsys" ]; then
		if [ "$(nr)" = 142 ]; then
			tsys=$t
			log "init in reboot(2) after $((t - t0)) s"
		elif [ "$uhang" -gt 0 ] && [ $((t - t0)) -ge "$uhang" ]; then
			trip userspace
		fi
	elif [ "$khang" -gt 0 ] && [ $((t - tsys)) -ge "$khang" ]; then
		trip kernel
	fi
done
