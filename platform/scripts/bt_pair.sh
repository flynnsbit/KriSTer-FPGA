#!/bin/sh
# bt_pair.sh - USB Bluetooth dongle detection & interactive controller pairing helper.
set -u

echo "================================================================"
echo "  KV260 MiSTer Platform - Bluetooth Controller Pairing"
echo "================================================================"

if [ ! -d /sys/class/bluetooth ] || ! ls /sys/class/bluetooth/hci* >/dev/null 2>&1; then
    echo "Status: No Bluetooth HCI adapter detected."
    echo ""
    echo "Note: The AMD Kria KV260 has no built-in Bluetooth radio."
    echo "To use wireless controllers:"
    echo "  1. Plug a Linux-supported USB Bluetooth dongle (CSR / Realtek / Intel)"
    echo "     into one of the KV260 USB 3.0 ports."
    echo "  2. Ensure kernel btusb + BlueZ (bluetoothctl) are installed in rootfs."
    echo ""
    echo "Current USB devices:"
    lsusb 2>/dev/null | head -n 8 || echo "  (lsusb unavailable)"
    exit 0
fi

echo "Detected Bluetooth adapter(s): $(ls /sys/class/bluetooth/)"

if ! command -v bluetoothctl >/dev/null 2>&1; then
    echo ""
    echo "USB Bluetooth adapter is present, but 'bluetoothctl' (BlueZ) is not"
    echo "installed in this Buildroot image yet."
    echo "Next step: add BR2_PACKAGE_BLUEZ5_UTILS=y to the KV260 image."
    exit 0
fi

if [ "${KV260_MENU_NONINTERACTIVE:-0}" = "1" ]; then
    echo ""
    echo "--- Paired Bluetooth Devices ---"
    bluetoothctl devices Paired 2>/dev/null || bluetoothctl paired-devices 2>/dev/null || true
    echo ""
    echo "--- Scanning 6 seconds for nearby controllers ---"
    bluetoothctl --timeout 6 scan on 2>/dev/null || true
    echo ""
    echo "Tip: Run /media/fat/Scripts/bt_pair.sh over SSH for interactive pair/trust/remove."
    exit 0
fi

while true; do
    echo ""
    echo "  [1] Scan & list nearby devices (8s)"
    echo "  [2] List paired devices"
    echo "  [3] Pair + Trust + Connect MAC address"
    echo "  [4] Remove paired MAC address"
    echo "  [q] Quit"
    printf "Choice: "
    read -r ans || break
    case "$ans" in
        1) bluetoothctl --timeout 8 scan on ;;
        2) bluetoothctl devices Paired 2>/dev/null || bluetoothctl paired-devices ;;
        3)
            printf "Enter controller MAC (XX:XX:XX:XX:XX:XX): "
            read -r mac || continue
            [ -n "$mac" ] || continue
            bluetoothctl pair "$mac" && bluetoothctl trust "$mac" && bluetoothctl connect "$mac"
            ;;
        4)
            printf "Enter MAC to remove: "
            read -r mac || continue
            [ -n "$mac" ] && bluetoothctl remove "$mac"
            ;;
        q|Q) break ;;
    esac
done
