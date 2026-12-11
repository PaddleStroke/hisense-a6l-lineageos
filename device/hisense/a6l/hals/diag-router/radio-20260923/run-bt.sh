#!/system/bin/sh
# A6L v74 Bluetooth check (agent radio, 23 Sep 2026). ATTENDED ONLY, V71 recovery, NEEDS PIERRE'S EXPLICIT GO.
# usage: A6L_RF_APPROVED=1 D=/tmp/radio sh run-bt.sh
# Initialises the WCN3990 BT core (powers L9/L6/L19/L13 through hci_qca) and reads its version; no scan, no pairing.
# V71 DT has no serial alias for c1af000 -> its first probe collided with ttyMSM0 (line 0) and failed -22.
# msm_serial's dynamic line counter has advanced, so a manual re-bind gets line 1 (runtime workaround; the DT fix is
# a6l-bluetooth-v74.dtso: serial1 alias, for the next recovery build).
set -u
D=${D:-$(dirname "$0")}
[ "${A6L_RF_APPROVED:-0}" = 1 ] || { echo "A6L_HW_FAIL RF run not approved"; exit 6; }
[ "$(tr -d '\0' < /proc/device-tree/chosen/hisense,a6l-controls 2>/dev/null)" = v71 ] || { echo A6L_HW_FAIL wrong image; exit 2; }
( cd "$D" && sha256sum -c SHA256SUMS > /dev/null ) || { echo A6L_HW_FAIL payload hash; exit 3; }
MARK="A6L_BT_$$"; echo "$MARK" > /dev/kmsg
klog() { dmesg | sed -n "/$MARK/,\$p"; }
mkdir -p /lib/firmware; cp -r "$D"/firmware/qca /lib/firmware/
while read -r ko; do [ -n "$ko" ] || continue; n=$(echo "${ko%.ko}" | tr - _); grep -q "^$n " /proc/modules && continue; insmod "$D/modules-bt/$ko" || { echo "A6L_HW_FAIL insmod $ko"; exit 4; }; done < "$D/modules-bt/order.txt"
U=/sys/bus/platform/devices/c1af000.serial
echo "A6L_BT_ALIAS serial1=$(tr -d '\0' < /proc/device-tree/aliases/serial1 2>/dev/null || echo none)"
if [ ! -e $U/driver ]; then
    echo "A6L_BT_UART unbound -> re-bind"; echo c1af000.serial > /sys/bus/platform/drivers/msm_serial/bind 2>&1; sleep 1
fi
[ -e $U/driver ] && echo "A6L_BT_UART_BOUND_PASS" || echo "A6L_BT_UART_BOUND_FAIL"
ls $U 2>/dev/null | grep -E "serial|tty" ; ls /sys/bus/serial/devices/ 2>/dev/null
sleep 10
ls /sys/class/bluetooth/ 2>&1
klog | grep -i -E "bluetooth|hci|qca|wcn3990|c1af000|msm_serial|serdev" | tail -n 30
[ -e /sys/class/bluetooth/hci0 ] && echo A6L_BT_HCI0_PASS || echo A6L_BT_HCI0_MISSING
