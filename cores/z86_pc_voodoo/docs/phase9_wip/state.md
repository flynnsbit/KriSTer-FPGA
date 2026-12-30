# 3dfx Voodoo KV260 — Durable State

Last updated: 2026-12-29 00:15 CT (America/Chicago)
Status: WOUND DOWN at Shawn's request (11:59 PM CT). Handoff: /workspace/bots/voodoo-kv260/HANDOFF_ANTIGRAVITY.md and repo cores/z86_pc_voodoo/HANDOFF_ANTIGRAVITY.md on branch voodoo-phase9-wip.

## RESUME HERE
1. Read the handoff document first. Goal not met.
2. KV260 is now at 192.168.1.81 (was .47). Wound down: leftover furcol_diag4 session stopped, PL0_REF_CTRL=0x01010F00, overlays empty, /tmp/kv260-board.lock free.
3. voodoo8_clean_100 Vivado job left running (routing). Log: /home/flynnsbit/voodoo-stage/phase8_games/voodoo8_clean_100.log; impl log .../rtl_batch1/.build/kv260/app/platform/build/vivado/z86_pc.runs/impl_1/runme.log. Check final WNS before any 100 MHz benchmark.
4. Open, priority order: batch3_bundle head=0 launch hang after IP change; Furcol grSstWinOpen; Quake 12.0 FPS vs 30 on closed 79 MHz; Carmageddon real race; Descent II lit mine + CD music; SW/TR re-verify with Z1 audio; showcase; merge + release.
5. main stays at 84e3f8b (v1.1).

