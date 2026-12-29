# z86_pc + 3dfx Voodoo (KV260) — 33.1 FPS MiniGL release

Tag: `voodoo-v1.0-33fps`

Live-verified active winner on the AMD Kria KV260: **Quake (3dfx MiniGL) `timedemo demo1`, 969 frames / 29.2 s / 33.1 FPS** at a 100 MHz PL clock, captured over HDMI.

## What is in this release

| Part | Name | Role |
| --- | --- | --- |
| RTL / bitstream | `voodoo6_tier2` | z86_pc KV260 core with the Voodoo1 register/FIFO capture path in PL. Cycle-accurate 2D VGA/SVGA stays in PL. |
| Host daemon | `voodoo_daemon` (= `voodoo_daemon_live.8`) | Linux aarch64 daemon. Reads Voodoo/MiniGL commands from the shared PL DDR window and renders them on the PS ARM Mali-400 MP2 through Mesa Lima OpenGL ES 2.0, then composites to HDMI via DRM scanout. |
| Guest driver | `GL_SAGE.DXE` | Freestanding C MiniGL (`mgl_sage.c`) packed as a DJGPP DXE3 module. Streams MiniGL packets over unused Voodoo BAR0 offset `0x1f0`. |
| GPU userspace | `voodoo-lima-pkg.tgz` | Lima kernel modules (`gpu-sched.ko`, `lima.ko`) and Mesa 25.2.8 EGL/GLESv2 + libdrm for the Mali-400. |
| Launcher | `z86-run` (= `z86-run.6`) | z86_pc host launcher built from `linux/userspace` in this tree. |

## Verified benchmark (Quake timedemo demo1, 969 frames, live HDMI)

| Run | PL clock | Stack | Result | vs stock Glide |
| --- | ---: | --- | --- | ---: |
| Stock Glide control | 88.23 MHz | `voodoo6_tier2` + original GLIDE3X/GL_SAGE | 969 frames / 95.7 s / **10.1 FPS** | 1.00x |
| Stock Glide control | 100.00 MHz | `voodoo6_tier2` + original GLIDE3X/GL_SAGE | 969 frames / 85.0 s / **11.4 FPS** | 1.00x |
| MiniGL | 88.23 MHz | `voodoo6_tier2` + C `GL_SAGE.DXE` + `voodoo_daemon_live.8` | 969 frames / 32.7 s / **29.7 FPS** | 2.94x |
| **MiniGL (winner)** | **100.00 MHz** | `voodoo6_tier2` + C `GL_SAGE.DXE` + `voodoo_daemon_live.8` | **969 frames / 29.2 s / 33.1 FPS** | **2.90x** |

Winner run `mgl_100a`: daemon pace avg 25.29 ms / p50 24.30 ms / p95 39.16 ms; `gl_errors=0`, `mgl_bad=0`, `dropped=0`; 48 kHz stereo audio, clip 0/0, dropouts 0.

## Bitstream build facts (`voodoo6_tier2`, Vivado 2024.1)

- Build constraint `CLOCK=79` (clk period 12.666 ns, 78.95 MHz): WNS +0.622 ns, WHS +0.011 ns, timing met.
- CLB LUTs 105,346 / 117,120 (89.95%), registers 50,070 (21.38%), BRAM 130.5 / 144 (90.63%), URAM 24 / 64, DSP 23 / 1248.
- The 100 MHz operating point is set at runtime through `PL0_REF_CTRL` (see INSTALL.md); it is the live-verified setting for 33.1 FPS.
- Source snapshot: local commit `153dd7a` (`voodoo6_tier2_baseline`) of the z86_pc Voodoo tree. All 352 tracked files match the working tree the bitstream was built from.

## Release assets and SHA-256

See `SHA256SUMS.txt` attached to the release. Expected values:

```
1a3cda0dce1285eb2025a075ae02e04946ef902eb573932f2253cc7bbc694f0d  z86_pc.bit.bin
9a5fdea47f39a7a05a1d35caef7ed8fd0efb376cb769f83e41121a3b5899708f  z86_pc.dtbo
b9063097b79c725ae79b4152c3615d9a402b08879a74e8c2d2f4ff11acc87e72  voodoo_daemon
6c4254010a893ae8367e78e45e8bb690336f9294e3b89682c0b378f8e0152d40  GL_SAGE.DXE
44825239d69aae77da4e823cd66a0c19ea1f6edf2b359ab97aba8a6132803321  z86-run
bdedd15f31d36797c9d2b382004c1196dcb2930c08243574c05f5126fe4f8e9d  voodoo-lima-pkg.tgz
```

## Rebuilding from source

- Bitstream: `cd cores/z86_pc_voodoo/boards/kv260 && make bitstream package RUN=voodoo6_tier2 CLOCK=79` (Vivado 2024.1; put Vivado's `dtc` on PATH for packaging).
- `GL_SAGE.DXE`: `cores/z86_pc_voodoo/software/guest/build_gl_sage.sh` reproduces the released binary byte-for-byte.
- `z86-run`: `make -C cores/z86_pc_voodoo/linux/userspace` with the Arm GNU 13.2 toolchain reproduces `z86-run.6` byte-for-byte.
- Daemon: `cores/z86_pc_voodoo/software/host/build_daemon.sh` builds with Arm GNU Toolchain 13.2.rel1 at `-O2 -g`. The rebuild runs the same sources but is not byte-identical to the released `voodoo_daemon` (small codegen difference in `lfb_composite`); use the released binary for the verified result.

## Not included

No DOS, Windows, Quake or other game data, and no disk images. Supply your own legally owned game installation.

---

## voodoo-v1.1-phase8 (2026-12-28) — Phase 8 Batch 1 + Batch 2 (voodoo7_phase8 + batch2_merged daemon)

### Highlights
- **RTL (`voodoo7_phase8`, WNS +0.320 ns @ 100 MHz)**:
  - Fixed 4-way SVGA+DMA circular bus deadlock and DMA preemption hang (`l1_dcache.sv`, `main_memory.sv`, `voodoo_fifo_capture.sv`).
  - Fixed SST-1 4 MB FBI memory probe and `SST_status[8]` idle polarity.
  - Added PL 48 kHz CD-DA Redbook hardware audio pipeline (`z86_cdda_fifo.sv`, `z86_audio_mixer.sv`, `z86_dp_audio.sv`, `z86_control.sv`).
  - Fixed ET4000 VGA BIOS `c000:082e` hang (`firmware/boot1.rom`).
- **Daemon (`batch2_merged/voodoo_daemon_live`)**:
  - **Carmageddon & Descent II LFB**: Host RAM LFB shadow (`lfb_host`), aligned 32-bit LFB reads (fixing 1-px vertical black stripes), `glTexSubImage2D` reuse (`blit_ms` 81.6 -> 2.13 ms/f), and 60 Hz front-buffer LFB auto-present when `writeBufSelect == 0`.
  - **Shadow Warrior SST-1 pipeline fidelity**: Fixed LOD memory padding, TMU combiner `tc_mselect`, `fbzColorPath` bit 7, `chromaKey` precision, and `ncc_write()` dirty tracking (eliminating red-striped P8/AP_88 fonts and cursor corruption).
  - **Zero DOS/cfg/bat/driver workarounds**: All live tests run on stock unmodified VHD with `NBD_EXTRA=""`.

### Live KV260 Verification Summary (all `gl_errors=0`)
| Game | Swaps | Triangles | CD-DA Frames (Underruns) | Notes |
|---|---|---|---|---|
| Quake 3dfx (`QUAKETD`) | 935 | 1,113,508 | 0 (0) | 14.15 eff_fps stock (0 regression vs Batch 1 14.16); MiniGL 33.1 FPS backend untouched |
| Blood (`BLOOD3D`) | 471 | 2,315,063 | 0 (0) | Live 3D demo + Level 1 Cradle to Grave, rich SFX/music |
| Shadow Warrior (`SW3DFX`) | 2,628 | 6,574,353 | 5,216,898 (0) | 23.42 eff_fps, crisp 3D Dojo + clean P8/AP_88 fonts & cursor |
| Tomb Raider (`TOMB3D`) | 1,182 | 395,950 | 1,694,500 (0) | 25.16 eff_fps, live 3D Lara + orchestral PL CD-DA audio |
| Descent II (`D2_3DFX`) | 75 (173 presents) | 214,248 | 0 (0) | Live 3D Mine + HUD, front-buffer LFB auto-present, zero stripes |
| Carmageddon (`CARMA3D`) | 622 | 213,580 | 2,328,222 (0) | 83.88M LFB writes, Smacker FMV + 3D menus + rock CD-DA audio |
| Furcol (`FURCOL3D`) | 0 (SVGA intro) | 0 | 0 (0) | SVGA+DMA deadlock fixed; full animated 3D stadium intro + commentary |
