#!/usr/bin/env bash
# Shared KV260 Core Isolation & Baseline Protection Guardrail Library.
# Treats every FPGA core (z86-pc, gamecube, etc.) strictly as an ephemeral app
# under /tmp/ that cannot take down KV260 baseline networking, watchdog, or rootfs.

kv260_preflight_check() {
  local kv="$1"
  local ssh_cmd="${2:-ssh -o BatchMode=yes -o StrictHostKeyChecking=no -o ConnectTimeout=5}"
  # 0. Local host collision guard: never touch KV260 if another core/session owns /dev/video0
  # or is actively running a live GameCube/hybrid capture without holding /tmp/kv260-board.lock.
  if pgrep -af "ffmpeg.*/dev/video0|windwaker_to_outset|hyb_run" >/dev/null 2>&1; then
    echo "GUARD_FAIL: another local live capture/core session is active (GameCube/video0); aborting to prevent collision!" >&2
    return 16
  fi
  $ssh_cmd "$kv" 'bash -s' << 'REMOTE'
    set -euo pipefail
    # 1. Reserved DDR carveout MUST exist so PL DMA can never touch Linux kernel/NIC RAM
    if ! grep -q "40000000-5fffffff : reserved" /proc/iomem; then
      echo "GUARD_FAIL: 40000000-5fffffff reserved carveout missing from /proc/iomem!" >&2
      exit 10
    fi
    # 2. Hardware watchdog MUST be active so any unforeseen PL lockup self-recovers
    wdt_state=$(cat /sys/class/watchdog/watchdog0/state 2>/dev/null || echo missing)
    if [ "$wdt_state" != "active" ]; then
      echo "GUARD_FAIL: hardware watchdog0 state=$wdt_state (expected active)!" >&2
      exit 11
    fi
    if ! pgrep -f "/sbin/watchdog" >/dev/null 2>&1; then
      echo "GUARD_FAIL: /sbin/watchdog daemon not running!" >&2
      exit 12
    fi
    # 3. No stale overlays or core processes allowed before loading a new core
    ov=$(ls /sys/kernel/config/device-tree/overlays/ 2>/dev/null || true)
    if [ -n "$ov" ]; then
      echo "GUARD_FAIL: active DT overlay(s) present: $ov" >&2
      exit 13
    fi
    for p in /proc/[0-9]*; do
      c=$(cat "$p/comm" 2>/dev/null || true)
      case "$c" in
        voodoo_daemon*|z86-run*|nbd_client*|z86-drm*|ag_gc*|gamecube*|gc_*|dolphin*|hyb*)
          echo "GUARD_FAIL: leftover core process running: $c ($p)" >&2
          exit 14 ;;
      esac
    done
    if [ -f /tmp/hyb_run.log ] && [ $(( $(date +%s) - $(stat -c %Y /tmp/hyb_run.log 2>/dev/null || echo 0) )) -lt 300 ]; then
      echo "GUARD_FAIL: recent /tmp/hyb_run.log detected (<300s old); GameCube hybrid session may be active!" >&2
      exit 17
    fi
    # 4. Verify PL0 clock is enabled (bit 24 CLKACT=1)
    pl0=$(devmem 0xFF5E00C0 32)
    if [ $(( pl0 & 0x01000000 )) -eq 0 ]; then
      echo "GUARD_FAIL: PL0_REF_CTRL=$pl0 has CLKACT=0!" >&2
      exit 15
    fi
    # 5. Cross-core PL / DP / AFIFM quiesce: if a prior core (e.g., direct fpga_manager loader
    # without a DT overlay) left PL operating with custom clock or DP live video, safely quiesce
    # DP AV_BUF + PL0 to 100 MHz baseline before loading a new core overlay.
    fpga_st=$(cat /sys/class/fpga_manager/fpga0/state 2>/dev/null || echo unknown)
    af0=$(devmem 0xFD380000 32 2>/dev/null || echo ?)
    af1=$(devmem 0xFD390000 32 2>/dev/null || echo ?)
    af2=$(devmem 0xFD3A0000 32 2>/dev/null || echo ?)
    af3=$(devmem 0xFD3B0000 32 2>/dev/null || echo ?)
    if [ "$fpga_st" = "operating" ]; then
      devmem 0xFD4A0300 32 0x00000000 >/dev/null 2>&1 || true
      devmem 0xFD4AB070 32 0x00000054 >/dev/null 2>&1 || true
      devmem 0xFD4AB120 32 0x00000007 >/dev/null 2>&1 || true
      devmem 0xFD4ACC00 32 0x00000000 >/dev/null 2>&1 || true
      devmem 0xFF5E00C0 32 0x01010F00 >/dev/null 2>&1 || true
      pl0=$(devmem 0xFF5E00C0 32)
    fi
    echo "GUARD_OK: reserved=40000000-5fffffff wdt=active overlays=none fpga=$fpga_st PL0=$pl0 AFIFM=$af0,$af1,$af2,$af3"
REMOTE
}

kv260_start_uart_log() {
  local logfile="$1"
  local dev="${KV260_UART_DEV:-/dev/ttyUSB1}"
  if [ -r "$dev" ] && command -v stty >/dev/null 2>&1; then
    stty -F "$dev" 115200 cs8 -cstopb -parenb -echo raw 2>/dev/null || true
    ( exec cat "$dev" >> "$logfile" 2>/dev/null ) </dev/null &
    echo $!
  else
    echo ""
  fi
}

kv260_stop_uart_log() {
  local pid="${1:-}"
  if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
    kill -TERM "$pid" 2>/dev/null || true
  fi
}

kv260_postflight_verify() {
  local kv="$1"
  local ssh_cmd="${2:-ssh -o BatchMode=yes -o StrictHostKeyChecking=no -o ConnectTimeout=5}"
  $ssh_cmd "$kv" 'bash -s' << 'REMOTE'
    set -u
    # Ensure PL0 restored to safe 100 MHz baseline & no overlays left behind
    ov=$(ls /sys/kernel/config/device-tree/overlays/ 2>/dev/null || true)
    if [ -n "$ov" ]; then
      for d in /sys/kernel/config/device-tree/overlays/*; do
        [ -d "$d" ] && rmdir "$d" 2>/dev/null || true
      done
    fi
    devmem 0xFF5E00C0 32 0x01010F00 >/dev/null 2>&1 || true
    wdt_state=$(cat /sys/class/watchdog/watchdog0/state 2>/dev/null || echo unknown)
    echo "POSTFLIGHT: PL0=$(devmem 0xFF5E00C0 32) overlays=$(ls /sys/kernel/config/device-tree/overlays/ 2>/dev/null) wdt=$wdt_state"
REMOTE
}
