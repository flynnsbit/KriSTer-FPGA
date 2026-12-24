#!/bin/sh
# lan_link_status.sh - Multi-Cabinet LAN Link Auto-Discovery & Dirt Fox LAN diagnostic.
set -u

FAT_ROOT="${KV260_FAT_ROOT:-}"
CFG="${FAT_ROOT}/media/fat/config/dirtfox.cfg"
PEERS_JSON="${FAT_ROOT}/run/kv260_lan_peers.json"

echo "================================================================"
echo "  KV260 MiSTer Platform - Multi-Cabinet LAN Link Status"
echo "================================================================"

echo "--- Local Network Interfaces ---"
ip -4 -o addr show 2>/dev/null | awk '$2 != "lo" { printf "  %-8s %s\n", $2, $4 }'

echo ""
echo "--- kv260-lanlink Discovery Daemon (UDP 31390) ---"
if ps w 2>/dev/null | grep '[k]v260-lanlink'; then
    echo "  Status: RUNNING"
else
    echo "  Status: Not running (start via /etc/init.d/S96kv260-lanlink start)"
fi
if [ -r "$PEERS_JSON" ]; then
    echo "  Live Peers ($PEERS_JSON):"
    cat "$PEERS_JSON"
else
    echo "  No peer table yet ($PEERS_JSON)"
fi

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
