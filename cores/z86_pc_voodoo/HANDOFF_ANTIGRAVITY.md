# Handoff to Antigravity (agy): 3dfx Voodoo1 / Glide on Kria KV260

Written 2026-12-29 00:10 CT (America/Chicago) when Shawn asked to wind the work down and hand it over.
Repo: `flynnsbit/KriSTer-FPGA`, branch `voodoo-phase9-wip`. `main` stays at v1.1 (`84e3f8b`) until everything below passes.
This document is self-contained. Paths are on **node-worker1** unless marked "box".

---

## 0. Status at handoff (short)

- **Goal NOT met.** Stock-Glide Quake timedemo is **12.0 FPS** on the timing-closed 78.947 MHz `voodoo8_fast` bitstream (target >= 30).
- Furcol fails at `grSstWinOpen` (no 3D match). Carmageddon reaches menus only (no race captured). Descent II shows the Pyro-GX intro/cutscene, not the lit mine.
- Blood: real 3D Level 1 gameplay with clean audio. Quake: 3D timedemo with clean audio. Shadow Warrior and Tomb Raider passed in v1.1 (phase 8) but were **not** re-verified with the Z1 audio order.
- `voodoo8_clean_100` (100 MHz attempt) was **still routing** in Vivado at handoff. Left running. See section 8.
- Board wound down: KV260 now at **192.168.1.81** (was .47; DHCP moved it after a reboot around 23:42 CT). `PL0_REF_CTRL=0x01010F00`, no overlays, no daemon/z86-run, `/tmp/kv260-board.lock` free.

---

## 1. Goal and hard rules

1. **Stock eXoDOS 3dfx games must work out of the box.** All 7: Quake 3dfx, Blood, Shadow Warrior, Tomb Raider, Descent II, Carmageddon, Furcol.
   Fixes are allowed **only** in the core/RTL, the Linux daemon, `z86-run`, `cd_server.py`, or the BIOS. **No** DOS-side, `.cfg`, `.bat`, `AUTOEXEC`, `GLIDE2X.OVL`, `GL_SAGE.DXE`, or driver workarounds.
2. **No visual difference from a real Voodoo.** Triple buffering as on the real card.
3. **Stock-Glide Quake timedemo (`QUAKETD.BAT`, demo1, 969 frames) at >= 30 FPS.** The v1.0 33.1 FPS result used the MiniGL `GL_SAGE.DXE` path and **does not count**.
4. **Ship only clocks with WNS >= 0** in the Vivado `timing_summary.rpt`. 100/125/136 MHz runs so far were exploratory and not closed; never present them as shippable.
5. **Verify audio by spectrogram and by listening to/inspecting content**, never by summary statistics (clip counts, peaks, L/R correlation) alone. No 8 kHz SB low-pass filter.
6. **KV260 safety**
   - Exclusive lock per test: `flock -w 60 /tmp/kv260-board.lock` (the locked runner does this).
   - Before mapping/DMA, confirm `40000000-5fffffff : reserved` in `/proc/iomem`.
   - Keep `/sbin/watchdog` discipline (it runs with `-t 5 -T 30`).
   - On exit restore `PL0_REF_CTRL` (`0xFF5E00C0`) to `0x01010F00` and unload the `z86-pc` overlay.
   - Never touch 192.168.1.110 or 192.168.1.42.
   - Never disturb `builds-ag` or the Vivado queue (`/tmp/kv260-vivado-ag.lock`, `/tmp/vivado-build.lock`).
   - Never mutate the golden VHD or golden bitstream. The runners check before/after SHAs.
     - Golden VHD `/data/misterplex/z486-vhd/eXoDOS_3dfx_Voodoo_z86.vhd` (symlink `Quake_3dfx_z86.vhd`): `6e399d8ae01776dbbf0f2ca9c2d70f1211da550d4e12f0370b9405fcdf2961a2`
     - Golden bitstream `/tmp/voodoo-phase5/stage/z86_pc.bit.bin`: `898f02040e52e3df246528273b259842a270b49ffccb8fe1058f88f16730931f`
   - Runs use a copy-on-write NBD overlay, so the golden VHD is never written.
7. **Never pass `--print-timeout` to agy.** It truncated reviews before.
8. **Board sharing:** MisterFPGA Developer shares the KV260 for GameCube tests. If the board is lent out or busy (`BOARD_BUSY` from the runner), keep working offline: merge fixes, build, stage the next bundle.
9. Verify milestones live over HDMI with real captures before calling them done.

---

## 2. Architecture

- Board: AMD Kria KV260 (xck26). PL runs the cycle-accurate z86 x86 CPU plus 2D VGA/SVGA (ET4000) and a **Voodoo1 PCI bridge + FIFO capture** (`rtl/pc/voodoo_pci_bridge.sv`, `voodoo_fifo_capture.sv`, `z86_voodoo_subsystem.sv`).
- Voodoo register/LFB/texture writes are posted into a command ring in shared DDR (`0x5F000000` slice inside the reserved PL region `0x40000000-0x5fffffff`). Ring offset `0x10000`, 1,302,528 entries; TMU0 at `0xa00000`; LFB shadow at `0xe00000`.
- A Linux aarch64 daemon (`voodoo_daemon_live`) follows the ring, replays SST-1 commands onto the PS **ARM Mali-400 MP2** via Mesa Lima **OpenGL ES 2.0**, and presents through DRM (`drm_scanout.c`, plane 37) composited to HDMI (ZynqMP display pipeline / V_BLEND) at 1080p.
- Register reads (status, fbiInit0-4, vRetrace, DAC readback) are answered locally by the PL so the guest never waits on the daemon, except status reads that need a drain.
- Audio: SB16 + OPL + PL CD-DA FIFO (Redbook from CHD via `cd_server.py`) -> `z86_audio_mixer` -> `z86_dp_audio` -> DisplayPort -> HDMI capture card (`/dev/video0` + ALSA `plughw:0,0` on node-worker1).
- `z86-run` is the PS-side launcher: loads the bitstream overlay, serves the disk over NBD, injects keyboard via `ukbd`.

---

## 3. Machines and paths

### node-worker1 (build + capture host, user `flynnsbit`)
- Workspace: `P=/home/flynnsbit/voodoo-stage/phase8_games`
- Git checkout: `$P/repo_push` (core at `cores/z86_pc_voodoo/`)
- RTL build tree: `$P/rtl_batch1` (working copy; its Voodoo RTL matches the repo)
- Bundles:
  - `$P/batch3_bundle/` = **voodoo8_fast**, Tier-3 burst FIFO, timing-closed at 78.947 MHz, `z86_pc.bit.bin` sha256 `bbe26f7ceac6e46c07476fefbdc45ec48f8ff46eb9d9ad847a18b155333fa6f3` (same as `$P/voodoo8_stage/z86-pc/z86_pc.bit.bin`). Also holds `pl0-<hz>.dtbo` clock overlays and daemon binaries.
  - `$P/voodoo7_bundle/` = voodoo7_phase8 (v1.1), sha256 `92d4b47b432bfd18a10c011243d240fbdde3b1651d809e1c4bf5af675ef69a2a`, closed at 100 MHz.
  - Daemon v4: `$P/batch3_bundle/voodoo_daemon_live` sha256 starts `bacaaa4c9d8e9904`. Source `$P/batch3_bundle/daemon_src/voodoo_daemon_live.c` (now committed).
  - Diag daemon: `$P/batch3_bundle/voodoo_daemon_diag` (source `voodoo_daemon_diag.c`, prints the first 220 register writes while `swaps==0`).
- Runs: `$P/runs/<name>/` (`daemon.log`, `z86.log`, `ukbd.log`, `raw.mkv`, `scan/*.png`, `cow_text.txt`, `loaded.sha256`). Many old `raw.mkv` files were deleted to free disk; `/home` is ~99% full and `/tmp` (tmpfs) refuses writes with "Disk quota exceeded", so write temp files under `$P/tmp`.
- Vivado 2024.1: `/data/misterplex/Xilinx/Vivado/2024.1/bin/vivado` and `.../bootgen`. Set `export LD_LIBRARY_PATH=/data/misterplex/compat-lib:${LD_LIBRARY_PATH:-}`.

### Build command (nested locks, does not disturb builds-ag)
```bash
P=/home/flynnsbit/voodoo-stage/phase8_games
export LD_LIBRARY_PATH=/data/misterplex/compat-lib:${LD_LIBRARY_PATH:-}
# see cores/z86_pc_voodoo/tools/phase9_wip/build/build_voodoo8_fast.sh
nohup $P/build_voodoo8_fast.sh > /dev/null 2>&1 &
# It does: flock /tmp/kv260-vivado-ag.lock flock /tmp/vivado-build.lock ...
#   cd $P/rtl_batch1/boards/kv260
#   make bitstream VIVADO=/data/misterplex/Xilinx/Vivado/2024.1/bin/vivado BOOTGEN=.../bootgen RUN=<name> CLOCK=<mhz> \
#        SYNTH_STRATEGY="..." IMPL_STRATEGY="..." DEFINES="Z86_PROFILE_LITE"
#   make package ...
```
The Makefile variable is `RUN=`, not `BUILD_NAME=`. `make -C $P/rtl_batch1 bitstream` fails (no such target); use `boards/kv260`.
Note: the running `voodoo8_clean_100` job was started with `BUILD_NAME=` and landed in `$P/rtl_batch1/.build/kv260/app/`.

### Cross-compile the daemon (works, ~2 s)
```bash
P=/home/flynnsbit/voodoo-stage/phase8_games
LIB_DIR=$P/tmp/lima_sysroot/voodoo-lima/lib
docker run --rm -v $P:/p8 -v "$LIB_DIR:/libs" kv260-aarch64-builder:latest sh -c \
  "cd /p8/batch3_bundle/daemon_src && aarch64-linux-gnu-gcc -O3 -march=armv8-a -Wno-unused-function -Wno-misleading-indentation -Wno-unused-variable -I/p8/tmp/inc_sysroot -I/p8/tmp/inc_sysroot/libdrm voodoo_daemon_live.c drm_scanout.c -o /p8/batch3_bundle/voodoo_daemon_live -L/libs -Wl,-rpath-link,/libs -Wl,--allow-shlib-undefined -lEGL -lGLESv2 -ldrm -lpthread -lm"
```

### Run a game (locked, Z1 audio order)
```bash
env KV=root@192.168.1.81 BUNDLE_DIR=$P/batch3_bundle DAEMON_BIN=$P/batch3_bundle/voodoo_daemon_live Z86_BIN=$P/batch1_stage/z86-run \
  $P/run_v8_locked.sh <RUN_NAME> <GAME_CMD> <TIMELINE> 0x01011300 78946579 79 0x00fa0f01 0x00000031
```
- Args: `NAME GAME_CMD TIMELINE PL0_REG CLOCK_HZ LABEL AUDIO_WIZ_REG0 AUDIO_WIZ_REG2`.
- `0x01011300` + `78946579` = 78.947 MHz. `run_game_v8.sh` defaults `BUNDLE_DIR` to `voodoo7_bundle`, so **always pass `BUNDLE_DIR` explicitly** and check `runs/<name>/loaded.sha256`.
- Game commands that work: `QUAKETD.BAT`, `BLOOD3D`, `D2_3DFX`, `CARMA3D`, `FURCOL3D`, `SW3DFX`, `TR3DFX` (check `ukbd.log` of older SW/TR runs).
- Timelines: `cores/z86_pc_voodoo/tools/phase9_wip/timelines/`. Quake timedemo: `$P/tl_wait150.txt` (just `150 key esc`). There is no `tl_quake_td.txt`; passing a missing timeline leaves the run at the DOS prompt (`head=0`).
- `run_game_v8.sh` boot wait `BWAIT=52` s when `CLOCK_HZ < 90 MHz`.
- Runner refuses with `BOARD_BUSY` if an overlay or a voodoo/z86/nbd/gc process is on the board.

### Finding the KV260 IP
The IP is DHCP and changes after reboot (.151, .47, now **.81**). Serial `/dev/ttyUSB1` on node-worker1 is a login prompt and was not usable without credentials. Discovery that worked (skips .42 and .110):
```bash
for i in $(seq 1 254); do [ $i = 42 ] || [ $i = 110 ] || (timeout 2 ssh -o BatchMode=yes -o ConnectTimeout=1 -o StrictHostKeyChecking=no root@192.168.1.$i hostname 2>/dev/null | grep -q z86-kv260 && echo 192.168.1.$i) & done; wait
```

### Capture and analysis
- Capture is automatic: ffmpeg v4l2 `/dev/video0` (HDMI capture) + ALSA `plughw:0,0` -> `runs/<name>/raw.mkv` (starts ~18 s in).
- Frames: `ffmpeg -ss <t> -i raw.mkv -frames:v 1 scan/t<t>.png`, then look at them.
- Audio windows: `ffmpeg -ss <s> -t 10 -i raw.mkv -f wav a_<s>.wav && python3 $P/batch3_bundle/check_audio_lr.py a_<s>.wav` gives a first screen only. Then make a spectrogram and inspect it:
  `ffmpeg -i a_<s>.wav -lavfi showspectrumpic=s=1024x512:legend=1 spec_<s>.png`.
- Quake FPS: the timedemo end screen prints `969 FRAMES <secs> SECONDS <fps> FPS`. Daemon `pace:` line gives swap pacing.
- Daemon profile: `grep prof_detail daemon.log` -> `ring_rd`, `parse`, `gl_flush`, `idle` per frame.

---

## 4. Releases and commits

| Item | Commit / tag | Notes |
|---|---|---|
| v1.0 | tag `voodoo-v1.0-33fps` (`e79db48`) | 33.1 FPS Quake via MiniGL `GL_SAGE.DXE`. **Does not count** for the stock-Glide goal. |
| v1.1 | tag `voodoo-v1.1-phase8`, `main` = `84e3f8b41f91626de3309cf682f7709db751da75` | Phase 8 Batch 2. Stock Quake 14.15 FPS at 100 MHz on voodoo7. |
| WIP | `8086d5f`, then `6393947fd49badc921e0f1c711bc3a3cb09c5939` | Tier-3 FIFO, async DRM daemon, Z1 audio proof, scripts. |
| WIP head | see `git log voodoo-phase9-wip` (wind-down check-in) | v4 daemon source, diag daemon, timelines, build scripts, evidence, this handoff. |

---

## 5. Per-game status

Evidence copies: `cores/z86_pc_voodoo/docs/phase9_wip/evidence/<run>/`. Full runs on node-worker1: `$P/runs/<run>/`.

| Game | Status | Evidence |
|---|---|---|
| Quake 3dfx (stock Glide) | 3D timedemo works, **12.0 FPS** (969 frames / 80.6 s) at closed 78.947 MHz, voodoo8_fast + daemon v4, `gl_errors=0`. Audio clean (spectrogram inspected). **Below 30.** | `evidence/quaketd_v8_t3_b4_79/` (t180.png shows "969 FRAMES 80.6 SECONDS 12.0 FPS"), `evidence/quake_z1_spectrogram.png` |
| Blood | **PASS**: real 3D Level 1 (Cradle to Grave), 394 swaps, `gl_errors=0`, clean Z1 audio. | `evidence/blood_v8_z1_79b/` (t175.png, t195.png) |
| Shadow Warrior | Passed in v1.1 (23.4 FPS, fonts fixed, CD-DA). Not re-verified with Z1 audio order. | `$P/runs/sw_v7_b2/` |
| Tomb Raider | Passed in v1.1 (25.2 FPS, CD-DA). Not re-verified with Z1 audio order. | `$P/runs/tomb_v7_b2/` (if present), phase 8 report |
| Descent II | 75 swaps, `gl_errors=0`. Latest run `d2_v8_z1_79_mine2` shows the Pyro-GX ship intro/cutscene (t170, t200), **not** the lit mine. CD mounted: `descent.chd` 13 tracks, 12 audio. Audio at 160 s clean; 200/240/265 s flagged CHECK (12 kHz asym 5-7 dB) and **not** spectrogram-verified. | `evidence/d2_v8_z1_79_mine2/` |
| Carmageddon | 3D menus render (NEW GAME, SELECT DRIVER, ENTER NAME "RON TUR"), ~1200 swaps, `gl_errors=0`. **No actual race captured.** Extra `enter` presses walked the menu highlight down to QUIT / LOAD GAME and the screen went black. Audio mostly CLEAN. | `evidence/carma_v8_z1_79_race/`, `evidence/carma_v8_z1_79_race4/` |
| Furcol | **FAIL**: `Assertion failed: grSstWinOpen(...) GRAPH3DF.C line 543`, `swaps=0`, `head=173`, `tris=2`, `fbiInit0=0x6c402350`. Later diag attempts on `batch3_bundle` never started the game (`head=0`, black capture). | `evidence/furcol_fix1/` (f080.png logo, f095.png assertion), `evidence/furcol_diag2/`, `evidence/furcol_diag3/` |

---

## 6. Solved root causes

1. **`SST_status[8]` (TREX busy) falsely asserted on daemon lag.** A `0xF00000` write bumped head while the daemon slept; status bit 8 read 1, Glide called `sst1InitResetTmus()`, polled only 100 times and failed init. Fix: never assert bit 8 for daemon lag (only bits 7 and 9 during explicit sync). See `swarm/rtl_fbi4mb/out/RCA_FBI4MB.md` on node-worker1.
2. **`l1_dcache.sv` 4-way circular deadlock** between uncached SVGA writes and SB16 DMA snoops needing dirty-line writebacks. Fix: dedicated 1-entry uncached sideband (`uc_*_q`), cacheable queue keeps priority.
3. **`main_memory.sv` FB_READ lost pulse**: `fb_ddram_rd` was a 1-cycle pulse that DMA could steal. Fix: `assign fb_ddram_rd = (state == FB_READ);` held until accepted.
4. **VIPT gating**: VIPT probes/fast hits gated on `!uc_valid_q` so the sideband cannot race a probe (TB T8). Items 2-4 fixed Blood/Furcol/Tomb Raider freezes. See `swarm/rtl_svga_dma/out/RCA_SVGA_DMA.md`.
5. **CD-DA**: PL CD-DA FIFO at 48 kHz fed from CHD audio tracks through `cd_server.py` (Shadow Warrior, Tomb Raider, Carmageddon music in v1.1).
6. **Shadow Warrior font**: red-stripe / corrupt P8/AP_88 fonts and cursor fixed in phase 8 (SST-1 font/chroma/NCC fidelity).
7. **Carmageddon / Descent II LFB front-buffer present**: games draw menus through LFB writes to the front buffer; daemon auto-presents the front buffer (plus LFB host shadow), fixing black menus and 1-px vertical stripes.
8. **Audio, DP `AUD_SRST` ordering (Z1)**: releasing `AUD_SRST` (0xFD4ACC00) while `z86_dp_audio` runs (`run=1`) gives a left-only 12 kHz (fs/4) 4-sample permutation, 6/6 broken. Correct order: `run=0` -> DP_TX off -> AUD_SRST 1->0 -> DP_TX on -> `run=1`, 6/6 clean at -72..-74 dB. `run_game_v7.sh` had the bad order; `run_game_v8.sh` fixes it. The 8 kHz LPF was reverted.
9. **`ldp` earlyclobber**: 128-bit AArch64 `ldp` ring copy corrupted data until outputs were marked `"=&r"`. With the fix, `ring_rd` fell to ~3.6-6 ms/frame.

---

## 7. OPEN items, in priority order

1. **`batch3_bundle` launch hang (`head=0`).** `quaketd_v8_t3_b4_79` on `batch3_bundle` worked (12.0 FPS). Later `furcol_diag2/3/4` on `batch3_bundle` (after the board moved to .81) typed `FURCOL3D` (see `ukbd.log`) but stayed `head=0`, and the HDMI capture is black. `furcol_diag1` has no `ukbd.log`. `quaketd_v8_b4_79` was `head=0` only because its timeline file did not exist. Not yet root-caused. Check: capture path (black frames of 8.5 KB), whether the guest booted (`z86.log` `cpu=`/`requests=`), dtbo/clock overlay, and whether the board reboot changed anything. `cow_text.txt` "Invalid system disk" strings also appear in good runs, so they are not proof of a boot failure.
2. **Furcol `grSstWinOpen` failure** (`fbiInit0=0x6c402350`, `tris=2`, `swaps=0`). Furcol's `lfb_sync #1/#2` are `box=(0,0)-(27,27) px0=0x0000 fbz=0x00000000`; working games show `fbz=0x00000300` and later `px0=0x0020`. The 27x27 box matches the dummy triangle drawn by `sst1InitResetTmus()`, which Glide calls when it thinks the TMU is busy. Hypothesis, not proven: a readback (status bit 8, fbiInit, dacData, vRetrace) differs from real hardware for Furcol's Glide 2.x path. Next: get a diag-daemon trace of Furcol's register writes (the diag runs did not reach the game), compare with a working Glide init, and check the read paths in `voodoo_fifo_capture.sv` lines ~350-405 (status, fbiinit2/DAC readback, fbiInit0/1/3/4, vRetrace at 0x81/0x82; other registers read back 0).
3. **FPS gap.** Stock Quake: 12.0 FPS at closed 78.947 MHz on voodoo8_fast + v4; 11.2 FPS on voodoo7 at 79; ~14 FPS at 100 MHz on v7; ~24 FPS at unclosed 136 MHz on voodoo8_fast. Daemon v4 per frame: `ring_rd=3.59 ms`, `parse=5.29 ms`, `gl_flush=1.95 ms` (~10.8 ms, ~92 FPS daemon ceiling), `idle=155 ms/f`. So the daemon is not the limiter; the guest/PL is waiting (ring back-pressure or guest CPU speed). Guest PMU during timedemo: `ipc≈0.449`, `dret≈35.5M/s`. Normal-NC write-combining mapping of the ring (instead of Device-nGnRnE `/dev/mem`) and inline parse were planned but **not done**; no `6.18.0-z86` kernel build tree (`Module.symvers`) was found on node-worker1, which blocks building a new kernel module. 100 MHz build status: section 8.
4. **Carmageddon real race.** Menus: NEW GAME -> SELECT DRIVER -> ENTER NAME. Blind `enter` spam moved the highlight. Step through one screen at a time, capture frames between keys, and use arrows/typing as each screen needs.
5. **Descent II lit mine + CD music.** `tl_d2_mine5.txt` had `esc` at 168/180 that backed out; `mine6`/`mine7` removed them but stopped at the ship cutscene with swaps frozen at 75. Find where it waits (maybe a key other than enter/space, or a long load) and confirm CD-DA playback by spectrogram.
6. **Re-verify Shadow Warrior and Tomb Raider** with the Z1 audio order, spectrogram included.
7. **Showcase rebuild**: `/workspace/bots/voodoo-kv260/phase8_games/voodoo_3dfx_showcase.mp4` (box) with in-game 3D clips and clean audio for all 7, plus per-game FPS.
8. **Merge `voodoo-phase9-wip` to `main` and cut the release** only after all of the above pass.

---

## 8. Vivado job `voodoo8_clean_100`

- Started 23:16 CT, Dec 28, under `flock /tmp/kv260-vivado-ag.lock`. Wrapper PID 2941789, Vivado PID 2941853.
- Settings: `CLOCK=100`, `SYNTH_STRATEGY="Vivado Synthesis Defaults"`, `IMPL_STRATEGY="Performance_ExplorePostRoutePhysOpt"`, `DEFINES="Z86_PROFILE_LITE"`.
- The first attempt (22:48 CT, `Flow_PerfOptimized_high`) failed placement: LUT over-utilized, 118,205 needed vs 117,120 available.
- Build dir: `$P/rtl_batch1/.build/kv260/app/`; log `$P/voodoo8_clean_100.log`; impl log `$P/rtl_batch1/.build/kv260/app/platform/build/vivado/z86_pc.runs/impl_1/runme.log`.
- At handoff it was in routing (rip-up/reroute). Intermediate route WNS went -1.456 -> -0.717 -> -0.373 -> -0.172; post-placement phys-opt estimate was +0.033. **Not closed yet; do not treat 100 MHz as shippable until the final `timing_summary.rpt` shows WNS >= 0.**
- Left running to finish on its own. A GameCube Vivado job (`builds-gc`) is queued on the same lock; do not kill anything.

---

## 9. Ready-to-paste agy prompts (never add --print-timeout)

**A. Launch hang on batch3_bundle**
```
On node-worker1, P=/home/flynnsbit/voodoo-stage/phase8_games. Read cores/z86_pc_voodoo/HANDOFF_ANTIGRAVITY.md in $P/repo_push.
Find why runs/furcol_diag2, furcol_diag3 and furcol_diag4 (BUNDLE_DIR=$P/batch3_bundle, KV260 now 192.168.1.81) stayed at daemon head=0 with a black HDMI capture, while runs/quaketd_v8_t3_b4_79 on the same bundle ran the Quake timedemo.
Compare loaded.sha256, z86.log (cpu=, requests=), ukbd.log, nbd.log and ffmpeg.log across those runs. Only fix core/daemon/z86-run/BIOS. Do not change DOS files. Report the root cause with evidence.
```

**B. Furcol grSstWinOpen**
```
Read cores/z86_pc_voodoo/HANDOFF_ANTIGRAVITY.md. Furcol fails: "Assertion failed: grSstWinOpen(...), file GRAPH3DF.C, line 543", daemon head=173 tris=2 fbiInit0=0x6c402350 swaps=0, lfb_sync boxes (0,0)-(27,27) with fbz=0.
Using runs/furcol_fix1 logs and the diag daemon (software/host/daemon/voodoo_daemon_diag.c, prints register writes while swaps==0), determine which register readback (SST status bit 8, fbiInit0-4, fbiInit2/dacData, vRetrace 0x204/0x208) differs from real Voodoo1 behaviour, and fix it in rtl/pc/voodoo_fifo_capture.sv or the daemon.
Prove it with a testbench or a live run showing swaps>0 and a real 3D match frame. Core/daemon only.
```

**C. Quake FPS**
```
Read cores/z86_pc_voodoo/HANDOFF_ANTIGRAVITY.md. Stock-Glide Quake timedemo is 12.0 FPS at the timing-closed 78.947 MHz voodoo8_fast with daemon v4.
Daemon active time is ~10.8 ms/frame, idle ~155 ms/frame, so find where the guest waits: ring back-pressure, status/sync reads, PCI write posting, or guest CPU.
Check the finished voodoo8_clean_100 timing_summary.rpt; only benchmark 100 MHz if WNS >= 0.
Propose and implement core/daemon changes that raise timedemo FPS toward 30 on a timing-closed clock, and measure with QUAKETD.BAT and tl_wait150.txt.
```

**D. Carmageddon and Descent II**
```
Read cores/z86_pc_voodoo/HANDOFF_ANTIGRAVITY.md. Carmageddon: reach an actual 3D race (menus seen: NEW GAME, SELECT DRIVER, ENTER NAME). Descent II: reach the lit 3D mine level, not the Pyro-GX cutscene, and confirm CD-DA music by spectrogram.
Drive menus one key at a time and inspect frames between keys. Timelines are test input only; no DOS/cfg/bat changes. Save frame evidence and spectrograms.
```
