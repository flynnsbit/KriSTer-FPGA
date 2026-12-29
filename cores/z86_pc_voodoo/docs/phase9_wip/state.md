# 3dfx Voodoo1 KV260 — Durable State

Updated: 2026-12-28 22:06 CT (America/Chicago)
Branch (WIP check-in): `voodoo-phase9-wip` on `flynnsbit/KriSTer-FPGA`

## RESUME HERE
1. **Audio Root Cause PROVEN (100% vs 0% hardware test, ZERO LPF!)**:
   - PS DisplayPort ALSA pure 445 Hz sine (`ps_sine.c` -> `hw:0,0`) measured **-80.1 / -80.2 dB CLEAN** (proving capture card `eba4:7588`, DP->HDMI bridge, and DP TX silicon are 100% clean).
   - XSIM (`tb_audio_lr.sv`) proved `z86_audio_mixer + z86_dp_audio` has `max_abs_diff = 0` LSB between L and R.
   - Live PL CD-DA pure 445 Hz sine (`sine_pl.c` @ `0xA0040000`) proved **6/6 (100%) -73 dB CLEAN** when `DP_TX=0 -> AUD_SRST(0xFD4ACC00)=1->0 -> DP_TX=1` runs **BEFORE** `z86_dp_audio` is released from reset (`run=0 -> 1`, Test Z1), and **6/6 (100%) BROKEN (-11.7 dB Left-only 12 kHz 4-sample permutation, asym ~60 dB)** when `AUD_SRST` releases while `z86_dp_audio` is already running (`run=1`, Test Z2).
   - `run_game_v7.sh` was doing Test Z2 (starting `z86-run` at line 151, then reconfiguring `audio_clk_wiz` and running `enable_dp_live_vga_and_audio.sh` at line 173). Fixed in `run_game_v8.sh` / `run_v8_locked.sh` (Test Z1 order).
   - 8 kHz SB low-pass filter was reverted bit-exact (`z86_audio_mixer.sv` == `v7orig`).
2. **Hard Clock Rule & Timing Closure**:
   - `voodoo8_fast` (Tier-3 512-entry BRAM36 posted-write burst FIFO in `voodoo_fifo_capture.sv`) closed timing in Vivado at **78.947 MHz** (`12.666 ns`, **WNS = +0.265 ns**, 0 failing setup endpoints / 176,772, `Vivado Synthesis/Implementation Defaults`).
   - Do NOT ship 125 / 136.4 MHz unless Vivado closes timing (`WNS >= 0`) at that clock. Next Vivado build (`voodoo8_clean_100`, waiting for `/tmp/kv260-vivado-ag.lock` currently held by `builds-ag`): `CLOCK=100`, `Flow_PerfOptimized_high`, `Performance_ExplorePostRoutePhysOpt`, zero LPF.
3. **Daemon (`batch3_fast` v2)**:
   - `drm_scanout.c`: async `glFlush()` + `dma-buf poll(POLLOUT)` in presenter thread (`present_ms`: `11.22 -> 0.19 ms/f`, 59x speedup).
   - `voodoo_daemon_live.c`: 4x-unrolled 64-bit `ring_rd`, branchless `alt_reg_lut`, hoisted float parameter fast-path, `usleep(15)` (`parse`: `7.62 -> 6.33 ms/f`).
   - Next daemon lever: 128-bit `ldp` / `Normal-NC` Write-Combining ring read (`ring_rd = 7.73 ms/f -> <0.5 ms/f`) + inline fast-path in `parse`.
4. **Live 3D Game Runs**:
   - `blood_v8_z1` (`tl_blood_3d2.txt`, timing-closed `78.947 MHz`, Z1 audio fix) currently running on KV260 (`192.168.1.47`).
   - Next live runs: `Descent II` (`tl_d2_mine5.txt`), `Carmageddon` (`tl_carma_race3.txt`), `Furcol` (`tl_furcol_3d2.txt`), then full 7-game pass on final timing-closed `voodoo8_clean` + daemon.
