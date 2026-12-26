#!/usr/bin/env bash
# kv260_safe_deploy.sh - Safe, locked KV260 bitstream deploy & test wrapper.
# Enforces:
#   1. Atomic flock (/tmp/kv260-board.lock) across deploy + test
#   2. Pre-flight SSH, watchdog, and netguard health check
#   3. Mathematical verification of every PL DDR4/SDRAM range against live /proc/iomem System RAM
#   4. Post-load SSH/network verification and automatic fpgautil -R rollback on failure
set -euo pipefail

KV260_HOST="${KV260_HOST:-}"
LOCK_FILE="${KV260_LOCK:-/tmp/kv260-board.lock}"
BITSTREAM=""
REMOTE_NAME=""
ROLLBACK_ON_FAIL=1
CHECK_AXI=0
MEM_RANGES=()
POST_CMD=()

usage() {
    cat <<EOF
Usage: KV260_HOST=root@<kv260-ip> $0 --bitstream <local.bit.bin>
          [--host root@<kv260-ip>] [--remote-name <name.bit.bin>]
          [--mem-range <hex_start:hex_size>]... [--check-axi] [--no-rollback]
          [-- <command to run while holding board lock>]
EOF
    exit 2
}

while [ $# -gt 0 ]; do
    case "$1" in
        --host)        KV260_HOST="$2"; shift 2 ;;
        --bitstream)   BITSTREAM="$2"; shift 2 ;;
        --remote-name) REMOTE_NAME="$2"; shift 2 ;;
        --mem-range)   MEM_RANGES+=("$2"); shift 2 ;;
        --check-axi)   CHECK_AXI=1; shift ;;
        --no-rollback) ROLLBACK_ON_FAIL=0; shift ;;
        --)            shift; POST_CMD=("$@"); break ;;
        -h|--help)     usage ;;
        *)             echo "Unknown arg: $1" >&2; usage ;;
    esac
done

[ -n "$KV260_HOST" ] || { echo "ERROR: --host or KV260_HOST env var required" >&2; usage; }
[ -n "$BITSTREAM" ] || { echo "ERROR: --bitstream required" >&2; usage; }
[ -f "$BITSTREAM" ] || { echo "ERROR: bitstream not found: $BITSTREAM" >&2; exit 1; }
[ -n "$REMOTE_NAME" ] || REMOTE_NAME="$(basename "$BITSTREAM")"

exec 9>"$LOCK_FILE"
if ! flock -w 60 9; then
    echo "ERROR: could not acquire $LOCK_FILE within 60s" >&2
    exit 1
fi

SSH_OPTS=(-o BatchMode=yes -o ConnectTimeout=5 -o ServerAliveInterval=5 -o ServerAliveCountMax=2)

# 1. Pre-flight SSH & survivability check
echo "[safe-deploy] Checking KV260 ($KV260_HOST) reachability and guards..."
IOMEM="$(ssh "${SSH_OPTS[@]}" "$KV260_HOST" '
    [ -x /etc/init.d/S05kv260-watchdog ] && /etc/init.d/S05kv260-watchdog start >/dev/null 2>&1 || true
    [ -x /etc/init.d/S90kv260-netguard ] && /etc/init.d/S90kv260-netguard start >/dev/null 2>&1 || true
    cat /proc/iomem
')"

# 2. Verify every declared PL DDR4/SDRAM range has ZERO overlap with Linux System RAM
if [ "${#MEM_RANGES[@]}" -gt 0 ]; then
    python3 - "$IOMEM" "${MEM_RANGES[@]}" << 'PYEOF'
import sys, re

iomem = sys.argv[1]
ranges = sys.argv[2:]
sys_ram = []
for line in iomem.splitlines():
    m = re.match(r"^s*([0-9a-fA-F]+)-([0-9a-fA-F]+)s*:s*System RAMs*$", line)
    if m:
        sys_ram.append((int(m.group(1), 16), int(m.group(2), 16)))

if not sys_ram:
    print("ERROR: Could not parse any System RAM region from /proc/iomem!", file=sys.stderr)
    sys.exit(1)

for spec in ranges:
    start_s, size_s = spec.split(":", 1)
    start = int(start_s, 0)
    size  = int(size_s, 0)
    end   = start + size - 1
    for r_start, r_end in sys_ram:
        if start <= r_end and end >= r_start:
            print(f"ABORT: PL range 0x{start:08X}-0x{end:08X} OVERLAPS Linux System RAM 0x{r_start:08X}-0x{r_end:08X}!", file=sys.stderr)
            sys.exit(1)
    print(f"[safe-deploy] VERIFIED SAFE: PL range 0x{start:08X}-0x{end:08X} has 0 overlap with Linux System RAM")
PYEOF
fi

# 3. Copy & load bitstream
echo "[safe-deploy] Deploying $BITSTREAM -> /lib/firmware/$REMOTE_NAME..."
scp -O "${SSH_OPTS[@]}" "$BITSTREAM" "$KV260_HOST:/lib/firmware/$REMOTE_NAME"

rollback() {
    if [ "$ROLLBACK_ON_FAIL" -eq 1 ]; then
        echo "[safe-deploy] Failure detected — rolling back PL with fpgautil -R..." >&2
        ssh "${SSH_OPTS[@]}" "$KV260_HOST" 'fpgautil -R' >/dev/null 2>&1 || true
    fi
}

if ! ssh "${SSH_OPTS[@]}" "$KV260_HOST" "fpgautil -b /lib/firmware/$REMOTE_NAME"; then
    rollback
    exit 1
fi

# 4. Post-load network/SSH liveness check
if ! ssh "${SSH_OPTS[@]}" "$KV260_HOST" 'echo KV260_ALIVE'; then
    echo "ERROR: KV260 SSH unresponsive after fpgautil -b!" >&2
    exit 1
fi

if [ "$CHECK_AXI" -eq 1 ]; then
    AXI_ERR="$(ssh "${SSH_OPTS[@]}" "$KV260_HOST" 'devmem 0x80000044 32')"
    echo "[safe-deploy] Post-load AXI_ERR=$AXI_ERR"
    if [ "$AXI_ERR" != "0x00000000" ]; then
        echo "ERROR: Non-zero AXI_ERR ($AXI_ERR) after bitstream load!" >&2
        rollback
        exit 1
    fi
fi

# 5. Optional post-load test command (still holding flock)
if [ "${#POST_CMD[@]}" -gt 0 ]; then
    if ! "${POST_CMD[@]}"; then
        rollback
        exit 1
    fi
fi
