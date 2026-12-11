#!/system/bin/sh
# A6L v74 RADIO bundle (agent radio, 23 Sep 2026). ATTENDED ONLY, V71 diagnostic recovery, NEEDS PIERRE'S EXPLICIT GO.
# usage: A6L_RF_APPROVED=1 D=/tmp/radio sh run.sh      (PATH must include /tmp/bin toybox links)
#   A6L_DIAG_MODE=router (default: linux-msm diag-router, sysfs port) | sink (kernel a6l_diag_sink.ko) | none (repeat 21 Sep)
#   A6L_WIFI_SCAN=1 (default) run a passive-capable scan once wlan0 exists; never associates.  A6L_WATCH=90 seconds to watch the modem.
# Modem storage: RAM COPIES only (read-only dd of modemst1/modemst2/fsg/fsc). tqftpserv /readwrite = tmpfs. Nothing on eMMC is written.
set -u
D=${D:-$(dirname "$0")}
[ "${A6L_RF_APPROVED:-0}" = 1 ] || { echo "A6L_HW_FAIL RF run not approved (set A6L_RF_APPROVED=1 only with Pierre's explicit go)"; exit 6; }
[ "$(tr -d '\0' < /proc/device-tree/chosen/hisense,a6l-controls 2>/dev/null)" = v71 ] || { echo A6L_HW_FAIL wrong image; exit 2; }
( cd "$D" && sha256sum -c SHA256SUMS > /dev/null ) || { echo A6L_HW_FAIL payload hash; exit 3; }
MODE=${A6L_DIAG_MODE:-router}; WATCH=${A6L_WATCH:-90}
MARK="A6L_RADIO_$$"; echo "$MARK" > /dev/kmsg
klog() { dmesg | sed -n "/$MARK/,\$p"; }
step() { echo "A6L_STEP $*"; echo "A6L_STEP $*" > /dev/kmsg; }
load() { while read -r ko; do [ -n "$ko" ] || continue; n=$(echo "${ko%.ko}" | tr - _); grep -q "^$n " /proc/modules && continue; insmod "$D/modules/$ko" || { echo "A6L_HW_FAIL insmod $ko"; klog | tail -n 15; exit 4; }; done < "$D/modules/order.txt"; }
rpmsg_snapshot() { for d in /sys/bus/rpmsg/devices/*; do [ -e "$d" ] || continue; drv=$(basename "$(readlink $d/driver 2>/dev/null)" 2>/dev/null); echo "A6L_RPMSG $(basename $d) name=$(cat $d/name 2>/dev/null) driver=${drv:-none}"; done; }

# 1. storage guards: tqftpserv's Android /readwrite dir is /data/vendor/tmp/tqftpserv -> force it onto tmpfs
if grep -q " /data " /proc/mounts && grep " /data " /proc/mounts | grep -q "^/dev/block"; then echo "A6L_HW_FAIL /data is a real block device; refusing (tqftpserv would write userdata)"; exit 8; fi
mkdir -p /data/vendor/tmp/tqftpserv && mount -t tmpfs -o size=16m,mode=0700 a6l-tqftp /data/vendor/tmp/tqftpserv || { echo A6L_HW_FAIL tqftp tmpfs; exit 8; }
step storage-guard-ok

# 2. RAM copies of the modem EFS partitions (read-only block access)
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
$D/bin/rmtfs -o /tmp/rmtfs -v > /tmp/rmtfs.log 2>&1 &
$D/bin/tqftpserv > /tmp/tqftpserv.log 2>&1 &
case "$MODE" in
  router) A6L_DIAG_EDGES=modem $D/bin/diag-router > /tmp/diag-router.log 2>&1 & echo "A6L_DIAG_ROUTER_PID=$!";;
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

# 7. watch: the 21 Sep crash came 16 s after "is now up"
t=0; while [ $t -lt $WATCH ]; do sleep 5; t=$((t+5)); c=$(klog | grep -c "fatal error received"); echo "A6L_MODEM_WATCH t=${t}s state=$(cat $M/state) crashes=$c wlan0=$([ -e /sys/class/net/wlan0 ] && echo yes || echo no)"; done
rpmsg_snapshot
C=$(klog | grep -c "fatal error received")
[ "$C" = 0 ] && echo "A6L_MODEM_STABLE_PASS ${WATCH}s" || { echo "A6L_MODEM_CRASH count=$C"; klog | grep "fatal error received" | head -n 3; }
$D/bin/qrtr-lookup 2>&1 | head -n 50

# 8. Wi-Fi: wlan0 appears once the modem loaded wlanmdsp.mbn and the WLAN QMI service (69) registered. Scan only.
i=0; while [ $i -lt 60 ] && [ ! -e /sys/class/net/wlan0 ]; do sleep 1; i=$((i+1)); done
if [ -e /sys/class/net/wlan0 ]; then
    echo "A6L_WLAN0_PASS after ${i}s"
    if [ "${A6L_WIFI_SCAN:-1}" = 1 ]; then
        ifconfig wlan0 up 2>&1 || ip link set wlan0 up 2>&1
        if [ -x $D/bin/iw ]; then $D/bin/iw dev wlan0 scan 2>&1 | grep -E "^BSS|SSID:|signal:" | head -n 45; echo "A6L_WIFI_SCAN_RC=$?"; else echo "A6L_WIFI_SCAN_SKIPPED no iw binary in bundle"; fi
        ifconfig wlan0 down 2>/dev/null
    fi
else echo "A6L_WLAN0_MISSING"; fi

# 9. evidence
klog | grep -i -E "q6v5|mss|mba|rmtfs|ath10k|wlan|qmi|board|glink|rpmsg|diag|fatal|remoteproc" | tail -n 80
echo "--- diag-router"; tail -n 30 /tmp/diag-router.log 2>/dev/null
echo "--- tqftpserv"; sort /tmp/tqftpserv.log | uniq -c | sort -rn | head -n 30
echo "--- rmtfs"; tail -n 8 /tmp/rmtfs.log
ls /sys/class/net
echo "A6L_RADIO_DONE mode=$MODE"
# To stop: echo stop > $M/state ; kill rmtfs/tqftpserv/diag-router ; umount /data/vendor/tmp/tqftpserv
