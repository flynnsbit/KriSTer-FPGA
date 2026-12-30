# Phase 8 3dfx Pack Live Test Report (voodoo-v1.1-phase8)

- **Date**: 2026-12-28 19:22 CST
- **RTL**: `voodoo7_phase8` (WNS `+0.320 ns` @ 100 MHz, `z86_pc.bit.bin` sha256 `92d4b47b432bfd18a10c011243d240fbdde3b1651d809e1c4bf5af675ef69a2a`)
- **Daemon**: `batch2_merged/voodoo_daemon_live` (sha256 `3d077239fe78a9988731a52a9e7cbf6a73e5032b11665428fd9ae1fbfe596364`)
- **Host / BIOS**: `z86-run` (`a46947d1...`), `cd_server.py` (`a9de2e83...`), `boot1.rom` (`d57e9659...`)
- **Commit**: `84e3f8b41f91626de3309cf682f7709db751da75` (Batch 2, on top of Batch 1 `05af44e`)
- **Release**: https://github.com/flynnsbit/KriSTer-FPGA/releases/tag/voodoo-v1.1-phase8
- **Showcase MP4**: `/workspace/bots/voodoo-kv260/phase8_games/voodoo_3dfx_showcase.mp4` (105.1s, 7×15s, 1920×1080 H.264 60fps + 48 kHz AAC stereo, 26 MB, sha256 `74471e2d84ac86b98e61613481e20842d48364071975b22500e5003bfd634c73`)
- **Stock-VHD rule**: All 7 games tested on unmodified golden VHD (`VHD_SHA256_UNCHANGED_OK`), `NBD_EXTRA=""`, zero DOS/cfg/bat/driver workarounds. Board released clean (`PL0_FINAL=0x01010F00`, overlays empty, `/tmp/kv260-board.lock` free).

## Per-Game Live KV260 Results

| Game | Run ID | Swaps | Triangles | Eff FPS | `gl_errors` | CD-DA Frames (Underruns) | Visual & Audio Verification |
|---|---|---:|---:|---:|---:|---:|---|
| Quake 3dfx (`QUAKETD`) | `quaketd_v7_b2_fps` | 935 | 1,113,508 | 14.15 (stock) | 0 | 0 (0) | PASS — crisp 3D gameplay, clean SFX spectrogram, zero regression vs Batch 1 (14.16); MiniGL 33.1 FPS backend untouched |
| Blood (`BLOOD3D`) | `blood_v7_b2` | 471 | 2,315,063 | 4.41 | 0 | 0 (0) | PASS — crisp 3D demo + Level 1 Cradle to Grave, rich SFX/music spectrogram |
| Shadow Warrior (`SW3DFX`) | `sw_v7_b2` | 2,628 | 6,574,353 | 23.42 | 0 | 5,216,898 (0) | PASS — crisp 3D Dojo + clean P8/AP_88 fonts & cursor (red-stripe bug fixed), clean PL CD-DA audio |
| Tomb Raider (`TOMB3D`) | `tomb_v7_b2` | 1,182 | 395,950 | 25.16 | 0 | 1,694,500 (0) | PASS — live 3D Lara Croft in Peruvian cave + orchestral PL CD-DA Redbook audio |
| Descent II (`D2_3DFX`) | `d2_v7_3d_b2` | 75 (173 presents) | 214,248 | 7.61 | 0 | 0 (0) | PASS — live 3D Mine + HUD, front-buffer LFB auto-present, 1-px vertical black stripes fixed |
| Carmageddon (`CARMA3D`) | `carma_v7_race` | 622 | 213,580 | 5.02 | 0 | 2,328,222 (0) | PASS — 83.88M LFB writes, Smacker FMVs + 3D menus + car select (`blit_ms` 2.13 ms/f) + rock PL CD-DA audio |
| Furcol (`FURCOL3D`) | `furcol_v7_b2` | 0 (SVGA intro) | 0 | — | 0 | 0 (0) | PASS (intro) — SVGA+DMA deadlock fixed; full animated 3D stadium intro + commentary audio (Voodoo activates after intro/menu -> Match Start) |

## Evidence Paths (`node-worker1`)
- `/home/flynnsbit/voodoo-stage/phase8_games/runs/{quaketd_v7_b2_fps,blood_v7_b2,sw_v7_b2,tomb_v7_b2,d2_v7_3d_b2,carma_v7_race,furcol_v7_b2}/{daemon.log,z86.log,scan/*.png}`
- `/home/flynnsbit/voodoo-stage/phase8_games/clips/*_titled.mp4`
