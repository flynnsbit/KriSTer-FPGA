#!/bin/sh
# system_info.sh - ZynqMP KV260 hardware, FPGA, power, network, USB & gamepad summary.
set -u

echo "================================================================"
echo "  KV260 MiSTer Platform - System Information"
echo "================================================================"
echo "Hostname : $(hostname 2>/dev/null || echo unknown)"
echo "Kernel   : $(uname -sr 2>/dev/null || echo unknown) ($(uname -m 2>/dev/null || echo unknown))"
echo "Board    : $(cat /etc/z86-board 2>/dev/null || echo kv260)"
echo "Uptime   : $(uptime 2>/dev/null | sed 's/^ *//')"

echo ""
echo "--- FPGA & Video ---"
fpga_state=$(cat /sys/class/fpga_manager/fpga0/state 2>/dev/null || echo "n/a")
fb_sz=$(cat /sys/class/graphics/fb0/virtual_size 2>/dev/null || echo "n/a")
fb_bpp=$(cat /sys/class/graphics/fb0/bits_per_pixel 2>/dev/null || echo "n/a")
echo "FPGA Manager : $fpga_state"
echo "Framebuffer  : ${fb_sz} @ ${fb_bpp}bpp"

echo ""
echo "--- Thermal & Power ---"
found_hw=0
for tz in /sys/class/thermal/thermal_zone*; do
    [ -r "$tz/temp" ] || continue
    t=$(cat "$tz/temp" 2>/dev/null || echo 0)
    ty=$(cat "$tz/type" 2>/dev/null || basename "$tz")
    awk -v ty="$ty" -v t="$t" 'BEGIN { printf "  Thermal %-18s : %.1f C\n", ty, t/1000.0 }'
    found_hw=1
done
for hm in /sys/class/hwmon/hwmon*; do
    [ -r "$hm/name" ] || continue
    nm=$(cat "$hm/name" 2>/dev/null)
    if [ -r "$hm/power1_input" ]; then
        pw=$(cat "$hm/power1_input" 2>/dev/null || echo 0)
        awk -v nm="$nm" -v pw="$pw" 'BEGIN { printf "  Power   %-18s : %.2f W\n", nm, pw/1000000.0 }'
        found_hw=1
    fi
    if [ -r "$hm/pwm1" ]; then
        pwm=$(cat "$hm/pwm1" 2>/dev/null || echo 0)
        printf "  Fan     %-18s : PWM %s/255\n" "$nm" "$pwm"
        found_hw=1
    fi
done
[ "$found_hw" -eq 0 ] && echo "  (no thermal/hwmon sensors exposed)"

echo ""
echo "--- Memory & Storage ---"
free -h 2>/dev/null | head -n 3 || free | head -n 3
df -h / /media/fat 2>/dev/null | awk 'NR==1 || !seen[$6]++'

echo ""
echo "--- Network ---"
ip -4 -o addr show 2>/dev/null | awk '$2 != "lo" { printf "  %-8s IP: %-18s\n", $2, $4 }'
ip link show 2>/dev/null | awk '/^[0-9]+:/{iface=$2} $1=="link/ether"{printf "  %-8s MAC: %s\n", iface, $2}'

echo ""
echo "--- USB & Bluetooth ---"
if command -v lsusb >/dev/null 2>&1; then
    lsusb 2>/dev/null | head -n 10
else
    echo "  lsusb not available"
fi
if [ -d /sys/class/bluetooth ] && ls /sys/class/bluetooth/hci* >/dev/null 2>&1; then
    echo "  Bluetooth adapters: $(ls /sys/class/bluetooth/)"
else
    echo "  Bluetooth adapters: none detected (plug in a USB BT dongle)"
fi

echo ""
echo "--- Connected Input Devices ---"
if [ -r /proc/bus/input/devices ]; then
    awk '/^N: Name=/{gsub(/^N: Name="|"$/, ""); printf "  * %s\n", $0}' /proc/bus/input/devices | head -n 12
else
    echo "  (no /proc/bus/input/devices)"
fi
echo "================================================================"
