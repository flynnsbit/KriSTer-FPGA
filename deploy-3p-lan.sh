#!/usr/bin/env bash
# One-command deploy of the 3-player Dirt Fox LAN bridge to a KV260 over SSH.
# Usage: KV_HOST=<kv260-ip> [BIT=...] [LOADER=...] [NETD=...] ./deploy-3p-lan.sh [kv260-ip]
# KV_HOST may also be given as the first argument. MISTER_HOST=<mister-ip> is only
# used for the printed launch hints.
set -euo pipefail

KV_HOST="${1:-${KV_HOST:-}}"
MISTER_HOST="${MISTER_HOST:-<mister-ip>}"
if [ -z "${KV_HOST}" ]; then
  echo "Usage: $0 <kv260-ip>   (or set KV_HOST)" >&2
  exit 1
fi
KV_HOST_HINT="${KV_HOST}"
BIT="${BIT:-artifacts/dirtfox-kv260.bit.bin}"
LOADER="${LOADER:-linux/dirtfox_kv260_loader}"
NETD="${NETD:-linux/dirtfox-kv260-netd}"

echo "=== Checking KV260 reachability (${KV_HOST}) ==="
ssh -o ConnectTimeout=5 "root@${KV_HOST}" "uname -a"

echo "=== Local MD5s ==="
md5sum "${BIT}" "${LOADER}" "${NETD}"

echo "=== Deploying bitstream, loader, and netd (Dropbear scp -O) ==="
ssh "root@${KV_HOST}" "mkdir -p /lib/firmware/dirtfox-kv260 /opt/dirtfox-kv260"
scp -O "${BIT}" "root@${KV_HOST}:/lib/firmware/dirtfox-kv260/dirtfox-kv260.bit.bin"
scp -O "${LOADER}" "root@${KV_HOST}:/opt/dirtfox-kv260/dirtfox_kv260_loader"
scp -O "${NETD}" "root@${KV_HOST}:/opt/dirtfox-kv260/dirtfox-kv260-netd"
ssh "root@${KV_HOST}" "chmod +x /opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox-kv260-netd && md5sum /lib/firmware/dirtfox-kv260/dirtfox-kv260.bit.bin /opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox-kv260-netd"

cat <<EOF

=== DEPLOY COMPLETE! 3-Player LAN Launch Commands ===
1) On the MiSTer (${MISTER_HOST}):
   - OSD: Network Link = Internet Mesh, Cabinet ID = 3, Dip/Test Menu = CAR TYPE 3
   - SSH to MiSTer:
     /media/fat/dirtfox-netd --cab-id 3 --tty /dev/ttyS1 --listen-port 15103 --peers ${KV_HOST_HINT}:15101 --stats-interval 5
   (Or for HW Ring mode: OSD Network Link = HW Ring + add --no-self-echo on MiSTer and --ring on KV260)

2) On the KV260 (${KV_HOST_HINT}):
   - Load FPGA bitstream + run loader with --peer:
     /opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin --peer ${MISTER_HOST}:15103
   - Or run netd standalone alongside running Dirt Fox:
     /opt/dirtfox-kv260/dirtfox-kv260-netd --vring --listen-port 15101 --peers ${MISTER_HOST}:15103
EOF
