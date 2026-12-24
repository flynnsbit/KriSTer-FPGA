#!/usr/bin/env bash
# MiSTer-style KV260 Core Boot Menu (HDMI framebuffer console + USB keyboard/gamepad)
# Supports switching between Dirt Fox (single/dual) and z86_pc (separate PL bitstreams).
set -euo pipefail

CORES_DIR="/opt/kv260-cores"
mkdir -p "$CORES_DIR"

load_fpga_app() {
  local app="$1"
  xmutil unloadapp 2>/dev/null || true
  xmutil loadapp "$app"
}

while true; do
  clear
  cat <<'BANNER'
============================================================
         AMD Kria KV260 — Multi-Core FPGA Boot Menu
============================================================

  [1] Dirt Fox (Namco System 2) — Single Cabinet (1080p60)
  [2] Dirt Fox (Namco System 2) — Dual Side-by-Side (1080p60)
  [3] z86_pc (486/Pentium PC on KV260 — upstream z86-run)
  [4] Drop to Linux shell

============================================================
BANNER
  read -r -p "Select core [1-4]: " choice
  case "$choice" in
    1)
      if [ -d /lib/firmware/xilinx/dirtfox-kv260-single ]; then
        load_fpga_app dirtfox-kv260-single
        /opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin
      else
        echo "dirtfox-kv260-single bitstream not installed yet."
        sleep 2
      fi
      ;;
    2)
      if [ -d /lib/firmware/xilinx/dirtfox-kv260-dual ]; then
        load_fpga_app dirtfox-kv260-dual
        /opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin
      else
        echo "dirtfox-kv260-dual bitstream not installed yet."
        sleep 2
      fi
      ;;
    3)
      if [ -x /usr/local/bin/z86-run ] || [ -x /opt/z86_pc/z86-run ]; then
        Z86_BIN=$(command -v z86-run || echo /opt/z86_pc/z86-run)
        "$Z86_BIN"
      else
        echo "z86_pc launcher (z86-run) not installed yet. Install z86_pc into /opt/z86_pc/."
        sleep 2
      fi
      ;;
    4)
      exec /bin/bash
      ;;
    *)
      echo "Invalid selection."
      sleep 1
      ;;
  esac
done
