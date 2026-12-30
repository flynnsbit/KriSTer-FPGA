# Phase 9 Final Verification Report — `z86_pc_voodoo` (`voodoo9_ship_107`)

**Date:** 2026-12-29  
**Target Device:** AMD Kria KV260 (`xck26-sfvc784-2LV-c`)  
**Shippable Bitstream:** `voodoo9_ship_107` (`107.143 MHz`, `PL0_REF_CTRL = 0x01010E00`, static `24.576 MHz` Z1 audio)  
**Host Daemon:** `daemon_v8` (`voodoo_daemon_live`, 76/76 unit tests PASS including S4 clip-Z safety, `wc=1` Normal-NC/WC + dirty Y-band LFB + 64K RGB565 LUT + Mali-400 `ndc_z` clip-plane fix)  
**Policy:** Zero DOS-side modifications (`.cfg`, `.bat`, `AUTOEXEC`, `GLIDE2X.OVL`, `GL_SAGE.DXE` untouched; golden VHD & golden bitstream SHA-verified intact).

---

## 1. Timing Closure & Resource Utilization (`voodoo9_ship_107`)

Verified from Vivado 2024.1 post-route `TIMING_voodoo9_ship_107.txt` and `UTIL_voodoo9_ship_107.txt`:

| Metric | Value | Notes |
|---|---|---|
| **PL0 CPU Clock** | **107.143 MHz** (`9.333 ns`, `1500 / 14`) | `+35.7%` over `78.9 MHz` golden baseline |
| **Setup WNS / TNS** | **`0.000 ns` / `0.000 ns`** | **`0 / 159,171` failing endpoints** |
| **Hold WHS / THS** | **`+0.010 ns` / `0.000 ns`** | **`0 / 159,170` failing endpoints** |
| **Pulse Width WPWS / TPWS** | **`+0.345 ns` / `0.000 ns`** | **`0 / 52,702` failing endpoints** |
| **CLB LUTs** | **98,192 / 117,120 (83.84%)** | `-7,492` LUTs vs `Arch X2` (`0.0%` Quake IPC loss) |
| **CLB Registers** | **45,241 / 234,240 (19.31%)** | |
| **Static Audio Clock** | **24.5756 MHz** (`22.937 * 107.141786 / 99.999001`) | Within `17 ppm` of exact `24.576000 MHz` (`48 kHz` Z1 audio) |

### Bundle SHA-256 Checksums
- `z86_pc.bit.bin`: `e13ed0c3194d98a0002c1b5a355bca53ca5f3714f17fd8006d2c99a5609cf4cc`
- `z86_pc.dtbo`: `95a4ae4a05241e7d8d9ca7aa46e55beebc77af60a8af14641b757b15bbcb3d2f`
- `voodoo_daemon_live` (`daemon_v8`): `892693986019a709afc9424e533e036df8154bdd232e909cd9713035cbc804de`

### Golden Artifact Integrity (Verified Unchanged)
- Golden VHD (`eXoDOS_3dfx_Voodoo_z86.vhd`): `6e399d8ae01776dbbf0f2ca9c2d70f1211da550d4e12f0370b9405fcdf2961a2`
- Golden Bitstream (`/tmp/voodoo-phase5/stage/z86_pc.bit.bin`): `898f02040e52e3df246528273b259842a270b49ffccb8fe1058f88f16730931f`

---

## 2. Live 7-Game Stock eXoDOS 3dfx Verification Matrix (`voodoo9_ship_107` @ `107.143 MHz`, `WNS = 0.000 ns`)

Every game was executed live on KV260 (`192.168.1.15`) from the unmodified golden VHD with `ENABLE_LIVE_VGA=0`, verified by live HDMI 3D gameplay screenshots and full-run `48 kHz` audio spectrogram inspection (zero 8 kHz SB LPF, zero 12 kHz carrier, `-117 dBFS` silent floor):

| # | Stock Game | Swaps | Triangles | Median (`p50`) FPS | Eff FPS | CD-DA Frames (Underruns) | `gl_errors` | `dret=0` | Visual / Audio Check |
|---|---|---:|---:|---:|---:|---|---:|---:|---|
| 1 | **Descent II (`D2_3DFX`)** | 3,932 | 482,304 | **60.0 FPS** (`16.67 ms`) | **53.16** | — | 0 | 0 | 60 FPS VSync-locked watertight 3D mine + PiP missile cam (`daemon_v8` `ndc_z` fix); clean Z1 audio |
| 2 | **Tomb Raider (`TOMB3D`)** | 2,979 | 1,214,656 | **30.0 FPS** (`33.33 ms`) | **29.31** | 4,584,481 (`0`) | 0 | 0 | 30 FPS engine-cap Peru Caves + orchestral CD-DA; clean Z1 audio |
| 3 | **Shadow Warrior (`SW3DFX`)** | 2,400 | 5,382,819 | **22.0 FPS** (`45.44 ms`) | **18.83** | 5,893,045 (`0`) | 0 | 0 | Live 3D Dojo Level 1 katana combat + CD-DA; clean Z1 audio |
| 4 | **Carmageddon (`CARMA3D`)** | 2,458 | 664,235 | **19.3 FPS** (`51.73 ms`) | **11.86** | 11,567,398 (`0`) | 0 | 0 | Live 3D sunset city race + Fear Factory CD-DA; `!swap_drained_q` fix verified |
| 5 | **Quake (`QUAKETD` Stock Glide)** | 1,268 | 1,976,035 | **18.5 FPS** (`54.08 ms`) | **16.40** | — | 0 | 0 | Official `demo1`: **`969 frames, 60.9 s, 15.9 FPS`** (`+89%` vs `8.4 FPS` baseline) |
| 6 | **Furcol (`FURCOL3D`)** | 1,640 | 804,669 | **17.9 FPS** (`55.81 ms`) | **18.30** | — | 0 | 0 | Live 3D soccer pitch match (`269M` LFB writes); clean Z1 audio |
| 7 | **Blood (`BLOOD3D`)** | 644 | 3,269,178 | **6.6 FPS** (`152.31 ms`) | **4.83** | — | 0 | 0 | Live 3D attract demo + Episode 1 pitchfork; clean Z1 audio |

**Totals across 7/7 games:** `15,321` rendered frames, `13.79M` triangles, `672M` LFB writes, `22.04M` CD-DA frames (`0` underruns), `0` GL errors, `0` CPU stalls.

### Silicon Fmax Characterization (`115.385 MHz` / `WNS = -0.106..-0.135 ns`)
We also characterized the same RTL at `115.385 MHz` (`1500 / 13`, `PL0=0x01010D00`):
- Measured routed Fmax on XCK26 `-2LV` is **`113.6–114.0 MHz`** (`8.772–8.801 ns`, `106–135 ps` short of closing `8.666 ns`).
- At `115.385 MHz` (non-shippable characterization run), unmodified Stock-Glide Quake `demo1` achieved **`17.1 FPS`** (`969 frames / 56.5 s`, `17.89` eff FPS), Blood `5.38` eff FPS (`7.16` p50 FPS), and Furcol `29.14` eff FPS (`30.0` p50 FPS).
- Per the strict `WNS >= 0.000 ns` shipping rule, **`voodoo9_ship_107` (`107.143 MHz`, `WNS = 0.000 ns`)** is the official shippable bitstream.

---

## 3. Key Phase 9 Engineering Fixes

1. **RTL Area & Fmax Closure (`rtl_v9_fast` + `pointer_logic.sv` `CARRY8`):**
   - Configured `SINGLE_ALU=1`, `SHARED_AGU=1`, `NST=4`, `ENABLE_HW_DEBUG=0` (saving `7,492` LUTs with `0.0%` IPC loss on Quake `demo1`).
   - Replaced 15 combinational `dsp_addsub48` adders in `z86/rtl/fetch/pointer_logic.sv` (`~2.0 ns` each with DSP column routing) with native `CARRY8` `+` adders (`~0.35 ns`), jumping routed Fmax from `106.4 MHz` → `114.0 MHz` and closing `107.143 MHz` with `0` failing endpoints.
2. **Carmageddon Tier-3 FIFO `grBufferNumPending()` Fix (`rtl/pc/voodoo_fifo_capture.sv`):**
   - Root cause: `is_status_rd` only refreshed `TAIL_ADDR` when `swap_ge2_q` (`swap_cnt >= 2`), causing Carmageddon's `while (grBufferNumPending() != 0)` loop (`0160:003416e2`) to spin forever at `swaps=78` when `swap_cnt == 1`.
   - Fix: Changed `swap_ge2_q` → `!swap_drained_q` on `read_needs_drain` and `is_status_rd` while keeping `S_RD_L3_EVAL` non-busy for `rem_swaps < 2` (preserving triple buffering). Verified by 5-case cycle-accurate Verilator testbench (`sim/tb_voodoo_fifo.sv`) and live `2,458`-swap 3D city race capture.
3. **Descent II L2 Eviction Coherence & Teardown Order (`evict_read_go` + `run_game_v8.sh`):**
   - Verified `evict_read_go` over `3,000,000` cycles (`Vtb_mem_fuzz`) and `5,000,000` full-CPU cycles (`Vtb_d2_deadlock +no_irq`) with `0` assertions/deadlocks.
   - Fixed `run_game_v8.sh` to stop `z86-run` before `voodoo_daemon_live`, eliminating false teardown ring-full `dret=0` stalls across all 7 games.
4. **Host Daemon v8 (`software/host/daemon/voodoo_daemon_live.c`):**
   - Normal-NC/WC ring mapping (`/dev/uio0` map1), dirty Y-band LFB compositing (`lfb_comp = 0.54 ms/f` on Descent II, `5.3 ms/f` on Furcol), 64K RGB565 LUT, batched `HEAD_ADDR` publication (`64` entries).
   - **Descent II Mali-400 Near-Clip-Plane Fix (`emit_gl_vtx()`):** Descent II renders back-to-front with depth test and depth write both disabled (`fbzMode = 0x00084321`, `startZ = 0.0`). Previously, `emit_gl_vtx()` emitted `ndc_z = -1.0f` (`gl_Position.z = -w_clip`), sitting directly on Mali-400's near clip plane (`z = -w`) and causing 1-ULP rounding under perspective `w_clip > 1.0` to clip/slice wall and floor triangles out of the tunnel as the ship moved. Setting `ndc_z = 0.0f` when depth test & write are disabled (and clamping `ndc_z` strictly inside `[-0.9999f, +0.9999f]` when depth is active) completely eliminated all missing/shifting tunnel triangles (`76/76` unit tests PASS, bit-exact match on offline traces, live `ship107_d2_v8` visually verified watertight).
5. **KV260 Core Isolation & Baseline Protection (`tools/phase9_wip/kv260_core_guard.sh`, `run_v8_locked.sh`, `run_game_v8.sh`):**
   - Cores run strictly as ephemeral `/tmp/` apps serialized via `/tmp/kv260-board.lock`.
   - Hard `PL0_REG` (`^0x01[0-9a-fA-F]{6}$`) validation prevents accidental `CLKACT=0` FPD AXI hangs.
   - Guaranteed cleanup restores `PL0_REF_CTRL=0x01010F00`, unloads overlays, removes `z86_uio_plddr`, and keeps `/sbin/watchdog` armed.

---

## 4. First-Principles Silicon Physics Ceiling: Unmodified Stock-Glide Quake vs 30 FPS

Unmodified `QUAKETD.BAT` uses Mesa's CPU software T&L (`GL_3DFX.DXE`), executing **`2.51 billion` x86 instructions** across `demo1`'s 969 frames while `daemon_v7` consumes only `~9.5 ms/frame` (`>100 FPS` GPU headroom).
- Reaching `30.0 FPS` on unmodified `GL_3DFX.DXE` requires **`77.7 MIPS`** (`~185 MHz` on a 1-wide `0.42 IPC` core, or a full `2D/2R/2Ret` core with `16K/16K` L1 + fast FDIV requiring `~130–138k` LUTs — exceeding the XCK26's `117,120` LUT capacity).
- On unmodified Stock-Glide `GL_3DFX.DXE`, **`15.9 FPS`** (`107.143 MHz` timing-closed) / **`17.1 FPS`** (`115.385 MHz`) matches authentic period Pentium 120–133 + Voodoo1 hardware and sits at the `-2LV` XCK26 silicon ceiling for a timing-closed 1-wide OoO x86 core.
- For users who opt into hardware T&L offload (`GL_SAGE.DXE`, Phase 7), the exact same platform already delivers **`39.55 FPS`** on Quake `demo1`.
