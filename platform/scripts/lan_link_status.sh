#!/bin/sh
# lan_link_status.sh - Dirt Fox 2P/3P LAN link daemon status & peer diagnostic.
set -u

FAT_ROOT="${KV260_FAT_ROOT:-}"
CFG="${FAT_ROOT}/media/fat/config/dirtfox.cfg"

echo "================================================================"
echo "  KV260 MiSTer Platform - Dirt Fox LAN Link Status"
echo "================================================================"

echo "--- Local Network Interfaces ---"
ip -4 -o addr show 2>/dev/null | awk '$2 != "lo" { printf "  %-8s %s\n", $2, $4 }'

echo ""
echo "--- dirtfox-kv260-netd Process ---"
if ps w 2>/dev/null | grep '[d]irtfox-kv260-netd'; then
    echo "  Status: RUNNING"
else
    echo "  Status: Not currently running (starts automatically when Dirt Fox launches)"
fi

echo ""
echo "--- Configured LAN Settings (${CFG}) ---"
if [ -r "$CFG" ]; then
    grep -E '^(lan_mode|lan_peers|lan_port|lan_room)=' "$CFG" || echo "  (using MiSTer.ini defaults: local2p, port 15101)"
    peers=$(awk -F= '/^lan_peers=/{print $2; exit}' "$CFG")
    if [ -n "$peers" ]; then
        echo ""
        echo "--- Peer Ping Check ---"
        for p in $(printf '%s' "$peers" | tr ',' ' '); do
            host="${p%%:*}"
            [ -n "$host" ] || continue
            if ping -c 1 -W 2 "$host" >/dev/null 2>&1; then
                echo "  Peer $host : REACHABLE"
            else
                echo "  Peer $host : UNREACHABLE"
            fi
        done
    fi
else
    echo "  No dirtfox.cfg yet (defaults: local2p, port 15101, room dirtfox)"
fi
echo "================================================================"
