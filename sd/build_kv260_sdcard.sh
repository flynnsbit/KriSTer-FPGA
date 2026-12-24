#!/usr/bin/env bash
# build_kv260_sdcard.sh - Assemble a bootable Kria KV260 Ubuntu SD card image for Dirt Fox
set -euo pipefail

if [ "$#" -lt 4 ]; then
  echo "Usage: sudo $0 <ubuntu-kria.img.xz> <dirtfox-kv260.bit.bin> <dirtfox-kv260.dtbo> <dirtfox.bin> [out.img]"
  exit 1
fi

BASE_IMG_XZ="$1"
BIT_BIN="$2"
DTBO="$3"
ROM_BIN="$4"
OUT_IMG="${5:-dirtfox-kv260-sdcard.img}"

echo "[1/5] Decompressing base Kria Ubuntu image -> $OUT_IMG"
xz -dc "$BASE_IMG_XZ" > "$OUT_IMG"

echo "[2/5] Attaching loopback device..."
LOOPDEV=$(losetup --find --partscan --show "$OUT_IMG")
MNT=$(mktemp -d)
cleanup() {
  umount "$MNT" 2>/dev/null || true
  losetup -d "$LOOPDEV" 2>/dev/null || true
  rmdir "$MNT" 2>/dev/null || true
}
trap cleanup EXIT

mount "${LOOPDEV}p2" "$MNT"

echo "[3/5] Installing Kria xmutil firmware app (/lib/firmware/xilinx/dirtfox-kv260/)"
mkdir -p "$MNT/lib/firmware/xilinx/dirtfox-kv260" "$MNT/opt/dirtfox-kv260"
cp "$BIT_BIN" "$MNT/lib/firmware/xilinx/dirtfox-kv260/dirtfox-kv260.bit.bin"
cp "$DTBO"    "$MNT/lib/firmware/xilinx/dirtfox-kv260/dirtfox-kv260.dtbo"
cp linux/shell.json "$MNT/lib/firmware/xilinx/dirtfox-kv260/shell.json"

echo "[4/5] Installing ROM image, loader source, and auto-boot systemd service"
cp "$ROM_BIN" "$MNT/opt/dirtfox-kv260/dirtfox.bin"
cp linux/dirtfox_kv260_loader.c "$MNT/opt/dirtfox-kv260/"

cat > "$MNT/etc/systemd/system/dirtfox-kv260.service" <<'EOF'
[Unit]
Description=Dirt Fox FPGA Arcade on Kria KV260
After=multi-user.target

[Service]
Type=simple
ExecStartPre=/bin/bash -c 'if [ ! -x /opt/dirtfox-kv260/dirtfox_kv260_loader ]; then gcc -O2 /opt/dirtfox-kv260/dirtfox_kv260_loader.c -o /opt/dirtfox-kv260/dirtfox_kv260_loader; fi'
ExecStartPre=/bin/bash -c 'xmutil unloadapp || true; xmutil loadapp dirtfox-kv260'
ExecStart=/opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin
Restart=on-failure

[Install]
WantedBy=multi-user.target
EOF
ln -sf /etc/systemd/system/dirtfox-kv260.service "$MNT/etc/systemd/system/multi-user.target.wants/dirtfox-kv260.service"

echo "[5/5] Syncing and computing MD5..."
sync
md5sum "$OUT_IMG"
echo "READY TO FLASH: sudo dd if=$OUT_IMG of=/dev/sdX bs=4M status=progress conv=fsync"
