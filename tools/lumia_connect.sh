#!/usr/bin/env bash
#
# lumia_connect.sh - Inspect & connect to Mainline Linux running on Nokia Lumia 1020
# over USB Composite Gadget (1d6b:0104: CDC-ECM Ethernet + CDC-ACM Serial).
#
set -euo pipefail

echo "=== 1. Check USB Gadget (1d6b:0104) ==="
lsusb | grep -iE '1d6b:0104|0525:a4a2|lumia|nokia' || echo "(not yet enumerated)"

echo "=== 2. Check USB ACM Serial (/dev/ttyACM*) ==="
ls -la /dev/ttyACM* 2>/dev/null || echo "(no /dev/ttyACM* yet)"

echo "=== 3. Check USB ECM Network Interface (MAC 02:10:20:89:60:02) ==="
IFACE=$(ip -o link | awk '/02:10:20:89:60:02/ {gsub(":", "", $2); print $2; exit}')
if [ -n "${IFACE:-}" ]; then
    echo "Found Lumia 1020 USB Ethernet interface: $IFACE"
    ip addr show "$IFACE"
    echo ""
    echo "If $IFACE does not yet have an IPv4 address (172.16.42.x), run:"
    echo "  pkexec ip addr add 172.16.42.2/24 dev $IFACE && pkexec ip link set $IFACE up"
    echo "Then connect:"
    echo "  ping -c 3 172.16.42.1"
    echo "  nc 172.16.42.1 23   # or telnet 172.16.42.1"
else
    echo "(USB ECM interface not detected yet)"
fi
