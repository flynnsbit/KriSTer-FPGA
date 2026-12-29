# Phase 9 WIP Report — 3dfx Voodoo1 KV260 (voodoo-phase9-wip)

Date: 2026-12-28 22:06 CT (America/Chicago)
Status: **WIP branch** (contains unvalidated / in-progress items — do not merge to `main` until timing closure & full 7-game verification complete).

## 1. RTL: `voodoo8_fast` Tier-3 Posted-Write Burst FIFO
- File: `cores/z86_pc_voodoo/rtl/pc/voodoo_fifo_capture.sv`
- Testbench: `cores/z86_pc_voodoo/tests/tb_voodoo_fifo_burst.sv` (`xsim`: `ALL_TESTS_PASSED`)
- Architecture: 512-entry BRAM36 posted-write queue + up to 16-beat AXI4 INCR burst drain + batched `HEAD_ADDR` publication + non-blocking local status/register reads.
- **Vivado Timing Summary** (`docs/phase9_wip/timing_summary_voodoo8_fast.rpt`):
  - **Closed clock**: `clk_pl_0` = **78.947 MHz** (`12.666 ns`)
  - **WNS = +0.265 ns**, TNS = 0.000 ns (0 / 176,772 failing setup endpoints), WHS = +0.010 ns
  - Critical path: unchanged x86 decoder (`grabbed_valid_q_reg -> byte_len_ok_q_reg[8]/CE`, 24 logic levels, `12.184 ns`, 72% route) built with default Vivado synth/impl strategies.
  - Utilization: LUTs 91.00%, BRAM 94.10% (135.5/144), DSP 1.84%.
  - **Hard clock rule**: 100 / 125 / 136.4 MHz runs were exploratory only and NOT timing-closed (150 MHz hung at BIOS). Shipped runs must only use clocks with `WNS >= 0` in Vivado. Next build (`voodoo8_clean_100`) targets 100 MHz closure with `Flow_PerfOptimized_high` + `Performance_ExplorePostRoutePhysOpt` and zero LPF.
- Live Stock eXoDOS Glide Quake scaling (exploratory):
  - `voodoo7` @ 100 MHz: 13.6 FPS steady (+68 swaps/5s)
  - `voodoo8_fast` @ 100 MHz: 17.6 FPS steady (+88 swaps/5s, +29.4% at same clock)
  - `voodoo8_fast` @ 125 MHz: 22.0 FPS steady (+110 swaps/5s)
  - `voodoo8_fast` @ 136.4 MHz: 24.0 FPS steady (+120 swaps/5s)

## 2. Daemon: `batch3_fast` v2
- Files: `cores/z86_pc_voodoo/software/host/daemon/{drm_scanout.c,voodoo_daemon_live.c}`
- `drm_scanout.c`: async `glFlush()` + `dma-buf poll(POLLOUT)` in `presenter_thread` -> `present_ms` dropped 59x (`11.22 -> 0.19 ms/f`), `glFinish` `11.18 -> 0.07 ms/f`, `gl_errors=0`.
- `voodoo_daemon_live.c`: 4x-unrolled aligned 64-bit `ring_rd`, branchless `alt_reg_lut`, hoisted float parameter register fast-path, `usleep(15)` active idle -> `parse` dropped 17% (`7.62 -> 6.33 ms/f`).
- Remaining hot path: `ring_rd = 7.73 ms/f` (Linux 6.x maps `/dev/mem` `no-map` reserved-memory as `Device-nGnRnE`; next step is 128-bit `ldp` / `Normal-NC` Write-Combining mapping) + inline fast-path in `parse`.

## 3. Audio Root-Cause Investigation & Z1 Fix (ZERO 8 kHz LPF)
- The experimental 8 kHz SB low-pass filter was **reverted and excluded** (`z86_audio_mixer.sv` is bit-exact clean).
- Tools: `tools/audio/{check_audio_lr.py,ps_sine.c,sine_pl.c}`, `tests/audio/{tb_audio_lr.sv,sb_volume_only.sv}`.
- **Proven root cause**:
  1. XSIM (`tb_audio_lr.sv`) proved `z86_audio_mixer + z86_dp_audio` has `max_abs_diff = 0` LSB between L and R.
  2. KV260 PS DisplayPort ALSA pure 445 Hz sine (`ps_sine.c` -> `hw:0,0`) measured **-80.1 / -80.2 dB CLEAN** (capture card `eba4:7588` and DP->HDMI bridge are clean).
  3. Live PL CD-DA pure 445 Hz sine (`sine_pl.c` @ `0xA0040000`) proved:
     - **Test Z1** (`run=0` -> `DP_TX(0xFD4A0300)=0` -> `AUD_SRST(0xFD4ACC00)=1->0` -> `DP_TX=1` -> `run=1`): **6/6 (100%) -72 to -74 dB CLEAN**, `asym <= 2.7 dB`, `hi16-22k = -72 to -73 dB`.
     - **Test Z2** (releasing `AUD_SRST` while `z86_dp_audio` is already running with `run=1`): **6/6 (100%) BROKEN** with `-11.7 dB` Left-only 12 kHz (`fs/4`) 4-sample permutation (`asym = 58.6..62.3 dB`).
  4. `run_game_v7.sh` started `z86-run` (`run=1`) BEFORE reconfiguring `audio_clk_wiz` and running `enable_dp_live_vga_and_audio.sh` (Test Z2!).
  5. `tools/phase9_wip/run_game_v8.sh` + `run_v8_locked.sh` reorder startup to Test Z1 (pending live game audio spectrogram validation across all 7 titles).

## 4. Test Harness, Build Scripts & Timelines
- Build scripts: `cores/z86_pc_voodoo/boards/kv260/{Makefile,scripts/prepare.py,scripts/build.tcl,scripts/check_timing.py}`
- Test scripts & timelines: `cores/z86_pc_voodoo/tools/phase9_wip/{run_game_v7.sh,run_game_v8.sh,run_v7_locked.sh,run_v8_locked.sh,enable_dp_live_vga_and_audio.sh,timelines/tl_*.txt}`
