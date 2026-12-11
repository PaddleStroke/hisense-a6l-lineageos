#!/system/bin/sh
# A6L v74 RADIO2 bundle (agent radio2, 23 Sep 2026). ATTENDED ONLY, V71 diagnostic recovery, NEEDS PIERRE'S EXPLICIT GO.
# usage: A6L_RF_APPROVED=1 D=/tmp/radio2 sh run.sh      (PATH must include /tmp/bin toybox links)
#   A6L_DIAG_MODE=router (default: diag-router with the QRTR transport = SDM660 modem DIAG over IPC router,
#                 service 4097; plus the sysfs glink scan) | sink (kernel a6l_diag_sink.ko, glink only) | none (control)
#   A6L_DIAG_QRTR=modem (default) subsystems diag-router serves over QRTR ("all" = stock behaviour)
#   A6L_WIFI_SCAN=1 (default) scan once wlan0 exists; never associates.  A6L_WATCH=300 seconds to watch the modem.
#   A6L_KEEP=1 leaves the modem and daemons running at the end (default: stop the modem, kill daemons, umount tmpfs).
# Modem storage: RAM COPIES only (read-only dd of modemst1/modemst2/fsg/fsc). tqftpserv /readwrite = tmpfs. Nothing on eMMC is written.
set -u
D=${D:-$(dirname "$0")}
[ "${A6L_RF_APPROVED:-0}" = 1 ] || { echo "A6L_HW_FAIL RF run not approved (set A6L_RF_APPROVED=1 only with Pierre's explicit go)"; exit 6; }
[ "$(tr -d '\0' < /proc/device-tree/chosen/hisense,a6l-controls 2>/dev/null)" = v71 ] || { echo A6L_HW_FAIL wrong image; exit 2; }
( cd "$D" && sha256sum -c SHA256SUMS > /dev/null ) || { echo A6L_HW_FAIL payload hash; exit 3; }
MODE=${A6L_DIAG_MODE:-router}; WATCH=${A6L_WATCH:-300}
mkdir -p /tmp/radio2-logs; MARK="A6L_RADIO_$$"; echo "$MARK" > /dev/kmsg
klog() { dmesg | sed -n "/$MARK/,\$p"; }
step() { echo "A6L_STEP $*"; echo "A6L_STEP $*" > /dev/kmsg; }
load() { while read -r ko; do [ -n "$ko" ] || continue; n=$(echo "${ko%.ko}" | tr - _); grep -q "^$n " /proc/modules && continue; insmod "$D/modules/$ko" || { echo "A6L_HW_FAIL insmod $ko"; klog | tail -n 15; exit 4; }; done < "$D/modules/order.txt"; }
pids_of() { for p in /proc/[0-9]*; do case "$(tr '\0' ' ' < $p/cmdline 2>/dev/null)" in *"$1"*) echo "${p#/proc/}";; esac; done; }
alive() { [ -n "${1:-}" ] && [ -d /proc/$1 ] && echo yes || echo no; }
rpmsg_snapshot() { for d in /sys/bus/rpmsg/devices/*; do [ -e "$d" ] || continue; drv=$(basename "$(readlink $d/driver 2>/dev/null)" 2>/dev/null); echo "A6L_RPMSG $(basename $d) name=$(cat $d/name 2>/dev/null) driver=${drv:-none}"; done; }

# 1. storage guards: tqftpserv's Android /readwrite dir is /data/vendor/tmp/tqftpserv -> force it onto tmpfs
if grep -q " /data " /proc/mounts && grep " /data " /proc/mounts | grep -q "^/dev/block"; then echo "A6L_HW_FAIL /data is a real block device; refusing (tqftpserv would write userdata)"; exit 8; fi
mkdir -p /data/vendor/tmp/tqftpserv && mount -t tmpfs -o size=16m,mode=0700 a6l-tqftp /data/vendor/tmp/tqftpserv || { echo A6L_HW_FAIL tqftp tmpfs; exit 8; }
step storage-guard-ok

# 2. RAM copies of the modem EFS partitions (read-only block access). Fresh V71 boot: eMMC needs sdhci-msm first.
has_part() { grep -q "^PARTNAME=$1$" /sys/class/block/*/uevent 2>/dev/null; }
if ! has_part modemst1; then
    grep -q "^sdhci_msm " /proc/modules || { [ -f /sdhci-msm.ko ] && insmod /sdhci-msm.ko; echo "A6L_STEP insmod /sdhci-msm.ko rc=$?"; }
    i=0; while [ $i -lt 20 ] && ! has_part modemst1; do sleep 1; i=$((i+1)); done
    has_part modemst1 && step "emmc partitions after ${i}s" || { echo "A6L_HW_FAIL modemst1 still missing after sdhci-msm"; exit 7; }
fi
mkdir -p /tmp/rmtfs
for pair in modemst1:modem_fs1 modemst2:modem_fs2 fsg:modem_fsg fsc:modem_fsc; do
    part=${pair%%:*}; file=${pair##*:}; dev=""
    for u in /sys/class/block/*/uevent; do grep -q "^PARTNAME=$part$" $u && dev=$(dirname $u); done
    [ -n "$dev" ] || { echo "A6L_HW_FAIL partition $part not found (load sdhci-msm first)"; exit 7; }
    if [ ! -s /tmp/rmtfs/$file ]; then mm=$(cat $dev/dev); mknod /dev/a6l-ro-$part b ${mm%%:*} ${mm##*:}; dd if=/dev/a6l-ro-$part of=/tmp/rmtfs/$file bs=1M 2>/dev/null; rm /dev/a6l-ro-$part; fi
    echo "A6L_RMTFS_COPY $part $(sha256sum /tmp/rmtfs/$file | cut -c1-16)"
done

# 3. firmware: /lib/firmware (mba, mpss, wlanmdsp, lowercase modem_pr/mcfg tree, ath10k, qca BT)
mkdir -p /lib/firmware; cp -r "$D"/firmware/* /lib/firmware/
FWP=/sys/module/firmware_class/parameters/path
# tqftpserv (Android build) resolves /readonly/firmware/image/<f> and /readonly/vendor/firmware/<f> to
# <firmware_class.path>/<dirname(remoteproc firmware)>/<f>, else /vendor/firmware/..; 21 Sep it never looked in /lib/firmware.
[ -z "$(cat $FWP 2>/dev/null)" ] && echo -n /lib/firmware > $FWP
echo "A6L_FW_CLASS_PATH=$(cat $FWP)"
ls -la /lib/firmware/qcom/hisense/a6l/wlanmdsp.mbn /lib/firmware/qcom/hisense/a6l/modem_pr/mcfg/configs/mcfg_sw/mbn_sw.dig /lib/firmware/qcom/hisense/a6l/modem_pr/mcfg/configs/mcfg_hw/mbn_hw.dig || { echo A6L_HW_FAIL tqftp layout; exit 9; }

# 4. qrtr + rmtfs mem node
for m in qrtr qrtr-smd; do n=$(echo $m | tr - _); grep -q "^$n " /proc/modules || insmod "$D/modules/$m.ko" || { echo "A6L_HW_FAIL insmod $m"; exit 4; }; done
if [ ! -c /dev/qcom_rmtfs_mem1 ]; then mm=$(cat /sys/class/rmtfs/qcom_rmtfs_mem1/dev 2>/dev/null) || { echo A6L_HW_FAIL no rmtfs mem; exit 10; }; mknod /dev/qcom_rmtfs_mem1 c ${mm%%:*} ${mm##*:}; fi
step qrtr-rmtfs-mem-ok

# 5. userspace services (before the modem starts)
export LD_LIBRARY_PATH=$D/bin; chmod 755 $D/bin/*
for n in rmtfs tqftpserv diag-router; do for p in $(pids_of "bin/$n "); do echo "A6L_STALE $n pid $p killed"; kill $p; done; done
$D/bin/rmtfs -o /tmp/rmtfs -v > /tmp/rmtfs.log 2>&1 & RMTFS_PID=$!
$D/bin/tqftpserv > /tmp/tqftpserv.log 2>&1 & TQFTP_PID=$!
DIAG_PID=""
case "$MODE" in
  router) A6L_DIAG_EDGES=modem A6L_DIAG_QRTR=${A6L_DIAG_QRTR:-modem} $D/bin/diag-router > /tmp/diag-router.log 2>&1 & DIAG_PID=$!
          sleep 2; echo "A6L_DIAG_ROUTER_PID=$DIAG_PID alive=$(alive $DIAG_PID)"; cat /tmp/diag-router.log
          [ "$(alive $DIAG_PID)" = yes ] || { echo "A6L_HW_FAIL diag-router exited before the modem start (see log above); modem not started"; kill $RMTFS_PID $TQFTP_PID; umount /data/vendor/tmp/tqftpserv; exit 13; }
          $D/bin/qrtr-lookup 2>&1 | grep -E "^ *4097 |Service" | head -n 12;;
  sink)   insmod "$D/modules/extra/a6l_diag_sink.ko" edges=modem || { echo A6L_HW_FAIL insmod diag sink; exit 4; };;
  none)   echo "A6L_DIAG_MODE none (control run, expect the 16 s crash)";;
  *)      echo "A6L_HW_FAIL unknown A6L_DIAG_MODE"; exit 11;;
esac
sleep 1

# 6. modem remoteproc: load the stack, then start explicitly
load
M=""; i=0; while [ $i -lt 20 ] && [ -z "$M" ]; do for r in /sys/class/remoteproc/remoteproc*; do case "$(cat $r/name 2>/dev/null)" in *4080000*|mss|modem) M=$r;; esac; done; [ -n "$M" ] || { sleep 1; i=$((i+1)); }; done
[ -n "$M" ] || { echo A6L_HW_FAIL no mss remoteproc; klog | tail -n 20; exit 12; }
[ "$(cat $M/state)" = running ] || echo start > $M/state
i=0; while [ $i -lt 40 ] && [ "$(cat $M/state)" != running ]; do sleep 1; i=$((i+1)); done
step "modem state=$(cat $M/state) after ${i}s"
sleep 3; rpmsg_snapshot
stop_all() {
    [ "${A6L_KEEP:-0}" = 1 ] && { echo "A6L_KEEP=1: modem and daemons left running (M=$M rmtfs=$RMTFS_PID tqftpserv=$TQFTP_PID diag=$DIAG_PID)"; return; }
    [ "$(cat $M/state)" = running ] && echo stop > $M/state
    sleep 2; kill $RMTFS_PID $TQFTP_PID $DIAG_PID 2>/dev/null; sleep 1
    umount /data/vendor/tmp/tqftpserv 2>/dev/null
    echo "A6L_STOPPED modem state=$(cat $M/state) rmtfs=$(alive $RMTFS_PID) tqftpserv=$(alive $TQFTP_PID) diag=$(alive $DIAG_PID)"
}
trap 'echo A6L_INTERRUPTED; stop_all; exit 130' INT TERM HUP

# 7. watch: 21 Sep crash at ~16 s, 23 Sep (diag-router without QRTR) at ~100 s: "dog_hb.c:266 Task starvation: diag"
t=0; while [ $t -lt $WATCH ]; do sleep 5; t=$((t+5)); c=$(klog | grep -c "fatal error received")
    echo "A6L_MODEM_WATCH t=${t}s state=$(cat $M/state) crashes=$c diag=$(alive $DIAG_PID) wlan0=$([ -e /sys/class/net/wlan0 ] && echo yes || echo no)"
    [ $t = 20 ] && { echo "--- diag-router at 20 s (want: A6L_DIAG qrtr modem CNTL client ... connected, [modem] mask:)"; grep -E "A6L_DIAG|mask:" /tmp/diag-router.log 2>/dev/null | head -n 12; $D/bin/qrtr-lookup 2>&1 | grep -E "^ *4097 " | head -n 8; }
    [ $c -gt 0 ] && [ $t -ge 30 ] && [ -z "${CR_SHOWN:-}" ] && { CR_SHOWN=1; klog | grep -E "fatal error received" | head -n 2; }
done
rpmsg_snapshot
C=$(klog | grep -c "fatal error received")
[ "$C" = 0 ] && echo "A6L_MODEM_STABLE_PASS ${WATCH}s" || { echo "A6L_MODEM_CRASH count=$C"; klog | grep "fatal error received" | head -n 3; }
$D/bin/qrtr-lookup 2>&1 | head -n 50

# 8. Wi-Fi: wlan0 appears once the modem loaded wlanmdsp.mbn and the WLAN QMI service (69) registered. Scan only.
i=0; while [ $i -lt 60 ] && [ ! -e /sys/class/net/wlan0 ]; do sleep 1; i=$((i+1)); done
if [ -e /sys/class/net/wlan0 ]; then
    echo "A6L_WLAN0_PASS after ${i}s"
    if [ "${A6L_WIFI_SCAN:-1}" = 1 ]; then
        echo "A6L_WLAN0_MAC $(cat /sys/class/net/wlan0/address)"
        # Stock MAC = /persist/wlan_mac.bin ("Intf0MacAddress=XXXXXXXXXXXX", written by stock diag_ext/ftmdaemon, read by
        # qcacld as wlan/qca_cld/wlan_mac.bin). Read-only: dd of the persist partition to RAM, grep the text, no mount.
        pdev=""; for u in /sys/class/block/*/uevent; do grep -q "^PARTNAME=persist$" $u && pdev=$(dirname $u); done
        PMAC=""
        if [ -n "$pdev" ]; then mm=$(cat $pdev/dev); mknod /dev/a6l-ro-persist b ${mm%%:*} ${mm##*:}; dd if=/dev/a6l-ro-persist of=/tmp/a6l-persist.img bs=1M 2>/dev/null; rm /dev/a6l-ro-persist
            PMAC=$(grep -a -o "Intf0MacAddress=[0-9A-Fa-f]\{12\}" /tmp/a6l-persist.img | head -n 1 | cut -d= -f2 | sed 's/\(..\)/\1:/g; s/:$//' | tr 'A-F' 'a-f'); rm -f /tmp/a6l-persist.img; fi
        echo "A6L_PERSIST_WLAN_MAC ${PMAC:-not-found}"
        [ "${A6L_WLAN_MAC:-}" = persist ] && A6L_WLAN_MAC=$PMAC
        # A6L_WLAN_MAC=persist (use the value above) or xx:xx:xx:xx:xx:xx; set while wlan0 is down
        [ -n "${A6L_WLAN_MAC:-}" ] && { ip link set wlan0 address "$A6L_WLAN_MAC" 2>&1 || ifconfig wlan0 hw ether "$A6L_WLAN_MAC" 2>&1; echo "A6L_WLAN0_MAC_SET $(cat /sys/class/net/wlan0/address)"; }
        ifconfig wlan0 up 2>&1 || ip link set wlan0 up 2>&1
        if [ -x $D/bin/iw ]; then $D/bin/iw dev wlan0 scan 2>&1 | grep -E "^BSS|SSID:|signal:" | head -n 45; echo "A6L_WIFI_SCAN_RC=$?"; else echo "A6L_WIFI_SCAN_SKIPPED no iw binary in bundle"; fi
        ifconfig wlan0 down 2>/dev/null
    fi
else echo "A6L_WLAN0_MISSING"; fi

# 9. evidence
klog | grep -i -E "q6v5|mss|mba|rmtfs|ath10k|wlan|qmi|board|glink|rpmsg|diag|fatal|remoteproc|mac" | tail -n 80
echo "--- diag-router (alive=$(alive $DIAG_PID))"; grep -E "A6L_DIAG|mask:|DIAG-QRTR|failed" /tmp/diag-router.log 2>/dev/null | head -n 20; tail -n 15 /tmp/diag-router.log 2>/dev/null
echo "--- tqftpserv"; sort /tmp/tqftpserv.log | uniq -c | sort -rn | head -n 30
echo "--- rmtfs"; tail -n 8 /tmp/rmtfs.log
ls /sys/class/net
cp /tmp/diag-router.log /tmp/rmtfs.log /tmp/tqftpserv.log /tmp/radio2-logs/ 2>/dev/null
klog > /tmp/radio2-logs/dmesg.txt 2>/dev/null
stop_all
echo "A6L_RADIO_DONE mode=$MODE crashes=$C watch=${WATCH}s (logs in /tmp/radio2-logs)"
