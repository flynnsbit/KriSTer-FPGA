# KriSTer FPGA — Authoritative MiSTer Feature Parity Matrix

This matrix audits upstream **Main_MiSTer** + **Template_MiSTer/sys** subsystem-by-subsystem against **KriSTer FPGA** (the KV260 MiSTer Platform), plus first-principles **KV260-Beyond** innovations enabled by ZynqMP (4x Cortex-A53, 4 GB DDR4, 256K LUTs, URAM, VCU H.264/H.265, DisplayPort 1.4, INA260 power telemetry, Gigabit Ethernet).

Legend: **DONE** (shipped & live-verified on KV260) | **PARTIAL** (core shipped, advanced items remain) | **MISSING** (planned) | **KV260-BEYOND** (exceeds DE10-Nano MiSTer)

---

## 1. Menu & Navigation
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| Framebuffer 1080p menu UI | `Main_MiSTer` OSD | **DONE** | 1080p32 native `kv260-menu` with 3 themes |
| Hierarchical `_Arcade/_Console/_Computer/_Utility` folders | Yes | **DONE (Iter 1)** | Folder browser + flat `.kvcore` discovery |
| Favorites & Recents lists | `favorites`, `recents` | **DONE (Iter 1)** | `F` toggle -> `favorites.txt`, launch -> `recents.txt` |
| Search / alphabetical jump | Quick jump | **PARTIAL** | Iter 2: live prefix search filter in menu |
| Custom wallpapers & menu fonts | `menu.png`, `font=` | **MISSING** | Iter 2: PNG/BMP wallpaper + custom bitmap font |
| Clock / NTP status bar | RTC / NTP | **DONE (Iter 1)** | Live clock + HW telemetry bar in menu header |
| In-menu Screenshots viewer | `/media/fat/screenshots` | **PARTIAL** | Iter 1: PNG capture (`S`) + WebUI viewer; Iter 2: in-menu gallery |

## 2. `MiSTer.ini` & Configuration
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| `[MiSTer]` global INI parser/writer | `MiSTer.ini` | **DONE** | Atomic save, comment-safe |
| Per-core `[core]` section overrides | `[dirtfox]`, `[ao486]` | **DONE (Iter 1)** | `mister_ini_get_core()` falls back to `[MiSTer]` |
| `MiSTer_alt_1..3.ini` runtime profile switching | Yes | **DONE (Iter 1)** | Active profile switcher in menu & WebUI |
| Core key parity (`vscale_mode`, `vsync_adjust`, `reset_combo`, `controller_info`, `recents`, `scanlines`, `shadow_mask`) | Yes | **DONE (Iter 1)** | Full key support in `mister_ini` + menu |

## 3. Core `CONF_STR` Dynamic OSD Protocol & `/sys` Framework
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| Reusable PL AXI-Lite 40x16 OSD compositor | `sys/osd.v` | **DONE** | `rtl/kv260_osd_overlay.sv` (`0x60..0x68`) |
| Dynamic `CONF_STR` parser (`O`, `T`, `F`, `S`, `DIP`, `P1..P9`, `-`) | `user_io.cpp` | **DONE (Iter 1)** | `platform/src/conf_str.c/.h` + 64-bit `status` word |
| Per-core `<core>.cfg` persistence | `/media/fat/config/*.cfg` | **DONE (Iter 1)** | Binary/text persistence in `conf_str` |
| Live PL `hps_io` AXI-Lite bridge for `CONF_STR` + 64-bit `status` | `sys/hps_io.sv` | **MISSING** | Iter 2: reusable `rtl/kv260_hps_io.sv` for any ported core |
| In-core file picker (`F`/`S` ROM/VHD/ISO mount from OSD) | `user_io` | **MISSING** | Iter 2: wire `conf_str` file mounts into PL OSD |

## 4. Storage & Virtual Media
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| `/media/fat` MiSTer layout | Yes | **DONE** | `Cores`, `games`, `config`, `Scripts`, `savestates`, `screenshots` |
| `.mra` Arcade ROM auto-packer | `mra` | **DONE** | `kv260-mra` XML + interleave + repeat + CRC32 |
| VHD / disk image launcher (`z86_pc`) | `ao486` VHD | **DONE** | Auto-discovers `.vhd` images under `/media/fat/games/z86_pc` |
| Persistent NVRAM / SRAM autosave | `autosave` | **PARTIAL** | Dirt Fox Cab 0/1 NVRAM preserved; Iter 2: generic BRAM autosave daemon |
| USB / SMB / CIFS / NFS network mounts | `cifs` | **PARTIAL** | `network_smb.sh` ready; kernel fragment staged (`CONFIG_CIFS`) |

## 5. Video Pipeline
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| EDID-aware resolution modes (`720p60`, `1080p60`, `1440p60`, `4k30`) | `video_mode` | **DONE** | `kv260-video-mode.sh` + `MiSTer.ini` |
| Integer / aspect ratio scaling | `vscale_mode` | **PARTIAL** | 3x integer 1080p60 native in PL; Iter 2: dynamic PL aspect scaler |
| Hardware Scanlines (25/50/75%) | `sys/video_mixer` | **DONE (Iter 1)** | `rtl/kv260_crt_filter.sv` (`0x6C CRT_CTRL`) |
| Hardware CRT Shadow Masks (Aperture Grille / Slot / Triad) | `shadow_mask` | **DONE (Iter 1)** | Live AXI-Lite programmable in `kv260_crt_filter.sv` |
| Brightness boost compensation | Gamma / luma | **DONE (Iter 1)** | Saturating +12.5% / +25% / +37.5% in `kv260_crt_filter.sv` |
| Custom 256x8 per-channel RGB Gamma LUT | `gamma/*.txt` | **DONE (Iter 3)** | `rtl/kv260_gamma_lut.sv` (AXI-Lite, Verilator 3/3 PASS) |
| Low-latency VSync / genlock (`vsync_adjust=2`) | `sys_top` | **PARTIAL** | PL locked to DP pixel clock; Iter 2: dynamic PLL lock |

## 6. Audio Pipeline
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| 48 kHz HDMI / DisplayPort PCM audio | Yes | **DONE** | Zero-xrun ALSA FIFO from PL (`kv260_dp_audio.sv`) |
| Dual-cabinet Split L/R & Blend stereo routing | N/A | **KV260-BEYOND** | Live PL split (L=Cab0, R=Cab1) / Blend / Per-cab mute |
| Programmable audio low-pass filters & volume/balance | `audio_filter` | **DONE (Iter 3)** | `rtl/kv260_audio_lpf.sv` (6/10/14 kHz IIR + Q1.15 sat, Verilator 4/4 PASS) |
| USB Audio DAC routing | ALSA | **MISSING** | Iter 2: selectable ALSA sink in `MiSTer.ini` |

## 7. Input & Peripherals
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| Evdev USB gamepads & keyboards | `input.cpp` | **DONE** | VID/PID per-device mapping (`input_map.c`) |
| Interactive Gamepad Remap Wizard | Define Buttons | **DONE (Iter 1)** | Live remap wizard in `kv260-menu` Controllers tab |
| Hot-plug USB input rescan | Yes | **DONE (Iter 1)** | Auto-rescan in menu + loader |
| Turbo / autofire, analog deadzone, `reset_combo`, `controller_info` toast | Yes | **PARTIAL** | INI keys in Iter 1; Iter 2: PL turbo/autofire + OSD toast |
| Mouse / spinner / steering wheel / SNAC PMOD | Yes | **MISSING** | Iter 2: evdev relative axis + KV260 PMOD SNAC pinout |

## 8. Savestates, Cheats & Screenshots
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| Versioned CRC32 Savestate Slots 0–3 (`.kss`) | `savestates` | **DONE** | `savestate.c/.h` wired into live PL OSD |
| Full CPU/RAM PL freeze savestates | Core-specific | **MISSING** | Iter 2: wire `ns2_rtl/savestate/` M68K/M6809 park & DDR4 dump |
| Cheat engine (`.cht` / `.zip` + OSD toggle) | `cheats.cpp` | **MISSING** | Iter 2: `.cht` parser + AXI-Lite cheat bus |
| PNG Screenshot capture (Menu + WebUI) | `ScreenShot` | **DONE (Iter 1)** | Pure-C PNG writer -> `/media/fat/screenshots/` + `/api/screenshot.png` |

## 9. System, Networking & Ecosystem
| Feature | Upstream MiSTer | KV260 Status | Notes / Target Iteration |
|---|---|---|---|
| Quiet boot (`boot_debug=0|1`) preserving serial recovery | N/A | **DONE** | `kv260-boot-config.sh` + `kv260-mkimage` |
| Core & platform updater (`update_cores.sh`) | `update_all` | **DONE** | Manifest SHA256 verify + atomic backup/rollback |
| Bluetooth (`btusb`/BlueZ) & CIFS kernel support | Built-in | **PARTIAL** | Buildroot fragment ready; needs kernel/rootfs refresh |
| NTP / mDNS / Samba server | Built-in | **MISSING** | Iter 2: Buildroot rootfs refresh bundle |

---

## 10. KV260-Beyond First-Principles Innovations (Impossible on DE10-Nano)
| Innovation | Why KV260 Enables It | Status | Roadmap |
|---|---|---|---|
| **Dual-Cabinet 1080p60 + Split L/R Audio** | 256K LUTs + URAM dual-FB | **KV260-BEYOND (DONE)** | Shipped for Dirt Fox Dual; reusable `kv260_video_out` |
| **Zero-Dep Companion WebUI & REST API (`kv260-webui`)** | 4x Cortex-A53 + GbE | **KV260-BEYOND (Iter 1)** | Mac/iPhone control plane: telemetry, launch, INI, screenshots, scripts |
| **Live Hardware Telemetry HUD (INA260 W/V/A + SYSMON °C)** | KV260 INA260 + ZynqMP AMS | **KV260-BEYOND (Iter 1)** | Live in `kv260-menu` & `kv260-webui`; Iter 2: optional PL OSD corner HUD |
| **Programmable PL CRT Pipeline (Scanlines + 3 Masks + Boost)** | Abundant PL DSP/LUTs | **KV260-BEYOND (Iter 1)** | `rtl/kv260_crt_filter.sv` (`0x6C CRT_CTRL`) before OSD |
| **DDR4 Ring-Buffer Instant Rewind Engine** | 4 GB 64-bit DDR4 + HP0..HP3 | **KV260-BEYOND (DONE — Iter 3)** | `rewind_ring.c/.h`: 64–512 MiB XOR-RLE + CRC32 (13.08× ratio, 5/5 PASS) |
| **Live LAN Gameplay Stream & Session Recorder** | 4x A53 + GbE (+ VCU ready) | **KV260-BEYOND (DONE — Iter 3)** | `kv260-webui` v3 `/api/stream` + `/api/record/*` live-verified; VCU awaits `CONFIG_MEDIA_SUPPORT=y` |
| **Multi-Cabinet LAN Link Auto-Discovery Daemon** | GbE + PL C139 FIFO bridge | **KV260-BEYOND (DONE — Iter 3)** | `kv260-lanlink` UDP 31390 + `/api/peers` + `S96kv260-lanlink` live-verified |

---

## Iteration Roadmap
- **Iteration 1 (Current):** Parity Matrix, `CONF_STR` parser, `MiSTer.ini` `[core]` + alt-INI, `hw_telemetry`, `kv260-menu` v2 (folders, Favorites, Recents, Remap Wizard, PNG screenshots, telemetry bar), `kv260-webui` (HTTP/REST SPA), and `rtl/kv260_crt_filter.sv` + Verilator + Vivado.
- **Iteration 2:** Reusable `rtl/kv260_hps_io.sv` (live `CONF_STR` + 64-bit `status` + file mount in PL OSD), `.cht` cheat engine, PL gamma LUT + audio LPF, full M68K/M6809 savestate freeze + DDR4 rewind ring-buffer, Buildroot BT/CIFS/mDNS/Samba rootfs refresh.
- **Iteration 3:** ZynqMP VCU H.264/H.265 zero-overhead recording/streaming, PMOD SNAC adapter support, multi-core arcade/console ports using the unified `kv260_sys` template.

## Iteration 2 Completed (Input Mapping Parity, Direct Video CRT, hps_io, Cheats, Menu v3 & WebUI v2)
- **Full MiSTer Input Mapping & Peripherals (`platform/src/input_map.c/.h`, `test_input_map`):** Interactive 14-button On-Screen Remap Wizard in `kv260-menu` Controllers tab (gamepad `EV_KEY`/`EV_ABS` + keyboard), MiSTer per-core override precedence (`<core>_input_<vid>_<pid>.map` -> `input_<vid>_<pid>.map` -> defaults), analog deadzone/min/max calibration & axis-to-dpad, per-button turbo (`turbo_mask` + `turbo_hz`), `kbd_as_joy`, configurable `reset_combo`, mouse/wheel state, and `inotify` USB hot-plug watcher + 3s `controller_info` OSD toast.
- **MiSTer Direct Video 15 kHz CRT (`platform/kv260-video-mode.sh`, `docs/KV260_CRT_AND_PMOD.md`):** Added `direct_video`, `direct_video_mode` (`1920x240p60`, `2560x240p60`, `1440x480i60`, `640x480p60`), `vscale_mode`, and `vga_scaler` to `MiSTer.ini`, `kv260-menu` v3, and `kv260-webui` v2 with strict `--dry-run` + EDID safety guard; documented STDP4320 cloned DP/HDMI hardware limitation and single 12-pin PMOD J2 SNAC/UART pinout.
- **Reusable PL `rtl/kv260_hps_io.sv` (`sim/tb_hps_io.sv/.cpp`):** AXI4-Lite MiSTer `hps_io` bridge (64-bit `status`, 4-player `joystick_0..3`, `ps2_key`, `ps2_mouse`, `ioctl_*` ROM/cheat streaming with auto-increment, `sd_lba`/`sd_rd`/`sd_wr`/`sd_ack`). Verilator `-Wall` 0 warnings, 5/5 PASS.
- **Cheats Engine (`platform/src/cheats.c/.h`, `test_cheats`):** MiSTer `.cht` parser, toggle, `.cht.state` persistence, and 16-byte `kv260_hps_io` packet serializer.
- **`kv260-menu` v3 & `kv260-webui` v2:** Category/Folder filter bar (`All`/`Arcade`/`Computer`/`Console`/`Utility`/`Favorites`/`Recents`), `recents.txt` auto-tracking, Remap Wizard modal, Screenshot Gallery, `/media/fat/menu.png` wallpaper hook, plus WebUI `GET /api/inputs`, `POST /api/direct_video`, and allowlisted `POST /api/upload`.

## Iteration 3 Completed (PL Video/Audio Filters, DDR4 Rewind Ring, Live LAN Stream/Recorder & Multi-Cabinet Auto-Discovery)
- **PL RGB Gamma LUT (`rtl/kv260_gamma_lut.sv`, `sim/tb_gamma_lut.sv/.cpp`):** Reusable 256×8-bit per-channel RGB Gamma LUT loadable via AXI4-Lite from standard MiSTer `/media/fat/gamma/*.txt` tables, 1-cycle pipelined video path, live identity bypass when disabled. Verilator `-Wall` 0 warnings, 3/3 PASS (256/256 exact CRT-2.2, sRGB, and per-channel curves + AXI readback).
- **PL Stereo Audio LPF & Gain (`rtl/kv260_audio_lpf.sv`, `sim/tb_audio_lpf.sv/.cpp`):** Reusable 48 kHz signed 16-bit 2-pole cascaded IIR Low-Pass Filter (bypass / 6 kHz / 10 kHz / 14 kHz) + mono mix + Q1.15 unsigned volume/balance with signed 16-bit saturation and mute. Verilator `-Wall` 0 warnings, 4/4 PASS (**21.66 dB** attenuation at 20 kHz for 6 kHz cutoff, DC pass-through, stereo isolation, overflow saturation).
- **KV260-Beyond #3 — DDR4 Ring-Buffer Instant Rewind Engine (`platform/src/rewind_ring.c/.h`, `test_rewind_ring`):** Zero-allocation circular ring buffer (64 MiB default, configurable up to 512 MiB) storing periodic keyframes + XOR-delta RLE compressed frames with IEEE CRC32 integrity verification on both compressed records and reconstructed states. Host unit test (`-Wall -Wextra -Werror`): 5/5 PASS (**13.08×** compression ratio across 240 simulated 8 KiB RAM frames, 240/240 bit-exact `seek`, `pop` + branched re-push, CRC32 corruption detection, tight 64 KiB wrap-around stability).
- **KV260-Beyond #4 — Live LAN Gameplay Stream & Recorder (`kv260-webui` v3 + VCU Probe):**
  - Read-only kernel probe confirmed stock `6.18.0-z86` has `CONFIG_MEDIA_SUPPORT=n` (no `/dev/allegro*`, no `v4l2`, no `ffmpeg`).
  - Added forked zero-dependency pure-C `GET /api/stream` (`multipart/x-mixed-replace; boundary=frame`, ~5 fps live PNG frames from `/dev/fb0` with clean client-disconnect handling) and On-Demand Session Recorder (`POST /api/record/start`, `POST /api/record/stop`, `GET /api/recordings` saving timestamped PNG sequences + `manifest.json` under `/media/fat/recordings/`) plus embedded **Live View & Record** card in the WebUI SPA.
  - Also fixed `SIGTERM`/`SIGINT` `SA_RESTART` handling via `sigaction(..., sa_flags=0)` so daemon shutdown exits immediately.
- **KV260-Beyond #5 — Multi-Cabinet LAN Link Auto-Discovery Daemon (`platform/src/lanlink.c/.h`, `platform/src/kv260_lanlink.c`, `test_lanlink`):** Zero-dependency UDP broadcast peer discovery & heartbeat daemon (UDP port `31390`, 2s JSON beacon `kv260_mister_v1`, 10s stale-peer TTL expiry, atomic `/run/kv260_lan_peers.json`), exposed via `GET /api/peers` in `kv260-webui` v3, integrated into `/media/fat/Scripts/lan_link_status.sh`, and deployed via `/etc/init.d/S96kv260-lanlink`.

## Parity Summary & Remaining Stretch Items
- **At Full MiSTer Parity (Iterations 1–3):** Menu/Folders/Favorites/Recents/Gallery/Wallpaper, `MiSTer.ini` global + `[core]` + `MiSTer_alt_1..3.ini`, dynamic `CONF_STR` + `kv260_hps_io.sv` AXI-Lite bridge, full 14-button input remapping/per-core maps/deadzone/turbo/hot-plug/`controller_info` toast, Direct Video 15 kHz 240p/480i CRT mode (with EDID guard), `.mra` ROM packer, `.cht` cheat engine, `.kss` CRC32 savestate slots, quiet boot, core updater, PL OSD overlay, PL CRT scanlines/masks/boost, PL 256×8 RGB Gamma LUT, and PL 48 kHz Audio LPF/Gain.
- **KV260-Beyond Innovations Shipped:** Dual-cabinet 1080p60 + split L/R HDMI audio, live INA260 board power & ZynqMP telemetry HUD, zero-dep Companion WebUI v3 with live LAN `/dev/fb0` streaming & session recording, DDR4 XOR-RLE Instant Rewind ring engine, and Multi-Cabinet UDP LAN auto-discovery.
- **Remaining Kernel / Per-Core RTL Stretch Items:**
  1. **Buildroot Kernel Refresh:** Rebuilding the KV260 Linux kernel/rootfs with `CONFIG_BT`, `CONFIG_CIFS`, and `CONFIG_MEDIA_SUPPORT` + Xilinx Allegro VCU (`/dev/allegro*`) to unlock native Bluetooth, SMB/CIFS kernel mounts, and 0%-CPU H.264/H.265 hardware encoding.
  2. **Per-Core CPU/RAM Savestate Freeze & Vivado Wiring:** Wiring `kv260_gamma_lut.sv` and `kv260_audio_lpf.sv` into the next Vivado bitstream alongside individual core CPU/RAM freeze hooks (e.g., `ns2_rtl/savestate/` M68K/M6809 park) to feed `rewind_ring` live at 60 fps.

## Iteration 4 — KV260 `Template_MiSTer/sys` Drop-In Core Kit (Sprints 4A, 4B & 4C Completed)
- **Sprint 4A — Full `kv260_hps_io` v2 RTL + PS Host / `boot.rom` / Autosave / `.cue` CD-ROM Engine:**
  - **`rtl/kv260_hps_io.sv` v2 (`sim/tb_hps_io.sv/.cpp`):** Upgraded to full MiSTer `hps_io` v2 contract over a 4 KB AXI4-Lite window (100% backward-compatible with v1 offsets `0x000..0x038`): BCD `rtc[64:0]` + Unix `timestamp[32:0]` with toggle bits, 4-slot virtual block storage (`VD=4`, `img_mounted[3:0]`, `img_readonly[3:0]`, `img_size[63:0]`, per-slot `sd_lba_0..3`, `sd_rd/wr/ack[3:0]`) + real 512-byte dual-port sector buffer (`0x200..0x3FF`), dual analog sticks (`joystick_l/r_analog_0..3`), 4 spinners, 4 paddles, lightgun X/Y/triggers, core->PS `rumble[3:0]`, 64-byte UART/MIDI TX & RX FIFOs, `ioctl_wait`, and latched `info_req`/`info_code` + `bk_dirty`/`bk_save_ack`. Verilator `-Wall` 0 warnings, **10/10 PASS**.
  - **`platform/src/hps_io_host.c/.h` (`test_hps_io_host`):** Pluggable register-I/O PS host service implementing MiSTer BCD RTC/Timestamp feeding, `boot.rom`/`boot0..3.rom` auto-loader with exact `/games/<core>/` -> `/<core>/` precedence, 4-slot virtual disk sector server with bounds checking, and atomic (`*.tmp` + `fsync` + `rename`) SRAM/NVRAM autosave & restore. Host C (`-Wall -Wextra -Werror`): **4/4 PASS**; `aarch64` cross-compile verified.
  - **`platform/src/cdrom_cue.c/.h` (`test_cdrom_cue`):** Standard MiSTer `.cue`/`.bin` parser (`MODE1/2048`, `MODE1/2352`, `MODE2/2352`, `AUDIO`, `INDEX 00/01`, `PREGAP`) with full TOC, MSF <-> LBA conversion, automatic 16/24-byte raw header stripping to cooked 2048-byte data sectors, and 2352-byte 44.1 kHz stereo S16_LE CDDA PCM readback. Host C (`-Wall -Wextra -Werror`): **4/4 PASS**; `aarch64` cross-compile verified.
- **Sprint 4B — MiSTer Memory Contracts for KV260 (`DDRAM` + `SDRAM`):**
  - **`rtl/kv260_ddram_axi.sv` (`sim/tb_ddram_axi.sv/.cpp`):** Exact MiSTer 64-bit `DDRAM` burst interface translated to a 64-bit AXI4 Master (`BASE_ADDR` configurable for ZynqMP `S_AXI_HP0..3_FPD`) supporting single-beat and 1..255-beat INCR bursts, `DDRAM_BE -> WSTRB`, and full AXI4 backpressure. Verilator `-Wall` 0 warnings, **4/4 PASS** under random AXI stalls.
  - **`rtl/kv260_sdram_bridge.sv` (`sim/tb_sdram_bridge.sv/.cpp`):** Drop-in MiSTer 16-bit `SDRAM` replacement using a direct-mapped write-back on-chip BRAM/URAM L1 cache (64 KB default = 1024 lines x 64 B = 8-beat AXI4 bursts) backed by 64-bit AXI4 DDR4. Delivers **1-cycle deterministic hit latency**, byte-masked writes (`ds[1:0]`), and clean dirty-line write-back eviction. Verilator `-Wall` 0 warnings, **4/4 PASS** (including 4096 random R/W stress across 4 MB).
- **Sprint 4C — Generic `kv260_ascal` + TATE, Reusable `rtl/kv260_sys/` Drop-In Library, End-to-End `emu` Proof & `kv260-webui` v4:**
  - **`rtl/kv260_ascal.sv` (`sim/tb_ascal.sv/.cpp`):** Dual-clock `CLK_VIDEO`/`CE_PIXEL` -> `clk_out` CDC video scaler with per-frame active `src_w x src_h` auto-measurement, dynamic `VIDEO_ARX/ARY` aspect-ratio pillarbox/letterbox centering (32-cycle iterative divider FSM), hardware **TATE 90° CW / 180° / 270° CCW** rotation, internal double-buffered URAM/BRAM framebuffer, and external DDR4 triple-buffer pointer hooks. Verilator `-Wall` 0 warnings, **3/3 PASS** (`256x224` 4:3 -> `1920x1080`/`640x480`, TATE 90° CW & 270° CCW quadrant verification, mid-stream `256x224 -> 320x240` re-lock).
  - **`rtl/kv260_sys/` Drop-In Library:** `kv260_scandoubler.sv` (2x line-doubler + 25/50/75% scanlines), `kv260_hq2x.sv` (3x3 edge-preserving 2x scaler), `kv260_video_mixer.sv`, `kv260_arcade_video.sv`, and **`kv260_sys_top.sv`** (16 KB AXI4-Lite decoder + HP0 `kv260_ddram_axi` + HP1 `kv260_sdram_bridge` + full video/audio pipeline instantiating standard MiSTer `emu` directly).
  - **End-to-End Drop-In Proof (`rtl/examples/mister_template_emu.sv`, `sim/tb_sys_top.sv/.cpp`):** Genuine `Template_MiSTer` `emu` core simulated end-to-end inside `kv260_sys_top` (16 modules: `hps_io` v2, `sdram_bridge`, `ddram_axi`, `video_mixer`/`hq2x`, `ascal`, `gamma_lut`, `crt_filter`, `osd_overlay`, `audio_lpf`). Verilator `-Wall` 0 warnings, **2/2 PASS** (`diag=0xa55a5a0f`, `meas=256x224`, 137 filtered audio samples, pillarboxed quadrant pixel match).
  - **`kv260-webui` v4 & Porting Guide (`docs/PORTING_MISTER_CORES_TO_KV260.md`):** Wired `hps_io_host` & `cdrom_cue` into `GET/POST /api/media` (4-slot `.vhd`/`.img`/`.dsk` mount/unmount + `.cue` TOC inspector with traversal guard) and `GET /api/saves`. Deployed static `aarch64` binary to live KV260 and verified HTTP 200 JSON on `/api/status`, `/api/media`, `/api/saves`, and `/api/peers`.
- **Sprint 4D — All 14 RTL Review Fixes + Real Vivado 2024.1 Synthesis, BRAM Inference & Timing Closure (`xck26-sfvc784-2LV-c`):**
  - **`rtl/kv260_sdram_bridge.sv` (Fixes P0-1, P0-2, P1-10, P2-11, P2-12):** Replaced async-read `merge_hword` RMW with 8 byte-lane single-port synchronous BRAMs (`16x RAMB36E2`); packed `{valid,dirty,tag}` into `1x RAMB18E2` cleared by a 1024-cycle `S_INIT` FSM (`ready=0` during init) with pipelined lookup (2-cycle deterministic hit, zero comb tag->AXI path); gated `ready` with `&& !ack` to prevent level-held double-fire; added `flush_req`/`flush_done` dirty write-back + invalidation; added explicit `awcache`/`arcache=4'b0011`, `awprot`/`arprot=3'b000`, sticky `axi_err`, and strict `m_axi_rlast` beat-7 check. Verilator `-Wall` 0 warnings, **6/6 PASS**.
  - **`rtl/kv260_hps_io.sv` + `rtl/kv260_gamma_lut.sv` + `rtl/kv260_sys/kv260_sys_top.sv` (Fixes P0-3, P0-4, P1-6..9, P2-14):** Enforced strict ARM AXI4-Lite A3.3.1 read handshake (`s_axi_arready = !s_axi_rvalid`, `rvalid`/`tx_pop` strictly on `arvalid && arready`); dropped `sd_buff` and `gamma_lut` sync reset loops + single muxed write port for clean LUTRAM inference; added `WIDE` parameter & `ioctl_wait` AXI write stall; moved core `info_req`/`bk_dirty` set after AXI clear so set wins; added canonical 512B `sd_buff_addr_out`/`sd_buff_wr_out` streamer, full `[11:2]` decode, `wstrb` byte-enables, `rx_overrun` (`0x08C[18]`), and sticky `bk_save_ack_lat` (`0x090[17]`). Verilator `-Wall` 0 warnings, **13/13 PASS**.
  - **`rtl/kv260_ddram_axi.sv` (Fixes P0-5, P2-11, P2-12):** Added `APERTURE_MASK` (256 MB default) preventing Linux DDR4 access or 32-bit wrap, automatic AXI4 4 KB boundary burst splitting (A3.4.1), explicit `awcache`/`arcache`/`awprot`/`arprot`, sticky `axi_err`, and strict `m_axi_rlast` completion. Verilator `-Wall` 0 warnings, **6/6 PASS**.
  - **`rtl/kv260_ascal.sv` & `rtl/kv260_audio_lpf.sv` Vivado Timing & BRAM Optimization:** Converted `kv260_ascal` double-buffered framebuffer to clean reset-free Simple Dual-Port BRAM (`106x RAMB36E2`, cutting `u_ascal` from 399,758 LUTs to **885 LUTs**) with 6-stage 148.5 MHz readout pipeline; pipelined `kv260_audio_lpf` across 3 stages.
  - **Vivado 2024.1 Out-of-Context Synthesis Proof (`vivado/synth_kv260_sys_top.tcl`, `xck26-sfvc784-2LV-c`):**
    - **Utilization:** **3,846 LUTs** (3.28%), **2,227 FFs** (0.95%), **122 RAMB36E2** (84.7%), **4 RAMB18E2**, **0 URAM**, **12 DSP48E2** (0.96%).
    - **Module highlights:** `u_sdram_bridge` = 204 LUTs / 141 FFs / 16 RAMB36 + 1 RAMB18; `u_hps_io` = 759 LUTs (80 LUTRAM) / 767 FFs; `u_ddram_axi` = 153 LUTs / 186 FFs; `u_ascal` = 885 LUTs / 408 FFs / 106 RAMB36 / 6 DSPs.
    - **Timing Closure:** **WNS = +2.370 ns**, **TNS = 0.000 ns**, **0 failing endpoints** out of 14,782 (`clk_dp` 148.5 MHz: **WNS = +2.370 ns**; `clk_sys` 100.0 MHz: **WNS = +4.139 ns**).
- **Next (Sprint 4E):** Full ZynqMP BD `.bit.bin` + `.dtbo` build for `kv260_sys_top` + `mister_template_emu` and live KV260 HDMI silicon proof.

## Sprint 4E: Full ZynqMP Bitstream & Live KV260 Silicon Proof (2026-12-25)

- **Reproducible Vivado 2024.1 Full BD Build:** `vivado/build_kv260_template.tcl` + `rtl/kv260_sys/kv260_template_bd_wrapper.v` + `rtl/kv260_sys/kv260_template_bd_top.sv` + `vivado/kv260_template.xdc`
- **FPGA Bug (20K) P0/P1 Sign-Off Fixes Verified (7/7 Verilator `-Wall`, 0 warnings):**
  - Dual-clock `kv260_gamma_lut` (`s_axi_clk = clk_sys`, pixel lookup in `clk_dp`)
  - Deadlock-free registered 3-way AXI4-Lite router (W-before-AW, AW-before-W, simultaneous AW+W, `DECERR` on `0x3000..0x3FFF`)
  - Sticky `sdram_flush_done` + `flush_pending` latch in `kv260_sdram_bridge`
  - Pixel-exact 7-cycle (CRT) / 5+2-cycle (OSD) pipeline delay alignment
  - 2-FF `ASYNC_REG` CDC & reset synchronizers across `clk_sys`/`clk_dp`/`ddram_clk`/`core_clk_video`
  - Tear-free VBlank commit + `FB_W`/`FB_H` clamp in `kv260_ascal`
- **Placed & Routed Vivado 2024.1 Results (`xck26-sfvc784-2LV-c`):**
  - **Timing Closure:** **WNS = +0.881 ns**, **TNS = 0.000 ns** (0 failing / 33,908 endpoints), **WHS = +0.011 ns**, **THS = 0.000 ns**, **WPWS = +0.345 ns**
  - **Full SoC Utilization:** **7,419 LUTs** (6.33%), **7,317 FFs** (3.12%), **122 RAMB36E2** (84.72%), **4 RAMB18E2** (1.39%), **0 URAM**, **12 DSP48E2** (0.96%)
  - **DDR4 Safety:** `kv260_ddram_axi` (`0x4000_0000..0x41FF_FFFF`, 32 MB) & `kv260_sdram_bridge` (`0x4200_0000..0x43FF_FFFF`, 32 MB) strictly hardware-masked inside KV260 reserved-memory region `dirtfox_rom@40000000` (64 MB)
- **Live KV260 Silicon Verification:**
  - Loaded `mister_template_kv260.bit.bin` (7,797,692 B) via `fpgautil` in 158 ms
  - `GAMMA_STATUS (0x8000100C)` = `0x47414D00` (`"GAM"`), `ASCAL_MEAS (0x80002014)` = `0x000E0100` (**256×224**), `EMU_DIAG (0x80002018)` = `0xA55A5A0F` (**HP1 SDRAM L1 cache + HP0 DDRAM AXI4 + HPS_IO v2 status/joy0/RTC ALL PASS**), `AXI_ERR (0x8000201C)` = `0x00000001` (**0 AXI errors, SDRAM flush_done = 1**)
  - **Live 1080p60 HDMI Captures:** Normal 4:3 pillarboxed 256×224 (1440×1080) + 50% CRT scanlines AND live hardware **TATE 90° CW** rotation (810×1080 3:4 vertical pillarbox) visually verified; INA260 telemetry healthy (5.05 V, 0.74 A, 3.73 W); `dmesg` clean & `fb0` cleanly restored.

## Sprint 5A: URAM288 BRAM Liberation & Live `kv260-hps-daemon` (2026-12-25)

- **URAM288 Architecture Upgrade (Liberated 122 `RAMB36E2` Blocks!):**
  - `rtl/kv260_ascal.sv`: Added 64-deep gray-coded LUTRAM async pixel FIFO (`clk_video` → `clk_out`) + single-clock 72-bit Simple Dual-Port `URAM288` double-buffered framebuffer packing 3×24-bit RGB pixels per 72-bit word with native 9-bit byte write-enables (`FB_RAM_STYLE = "ultra"`), keeping exact 6-cycle readout latency (**13× `URAM288`** for 320×240, **0 `RAMB36E2`**).
  - `rtl/kv260_sdram_bridge.sv`: Added `DATA_RAM_STYLE = "ultra"` with unified 64-bit NO_CHANGE byte-write-enable array (**2× `URAM288`** for 64 KB L1 cache, **0 `RAMB36E2`**).
- **BEFORE vs AFTER Placed & Routed Vivado 2024.1 Utilization (`xck26-sfvc784-2LV-c`):**
  | Metric | Sprint 4E (BRAM) | Sprint 5A (URAM288) | Delta |
  |---|---|---|---|
  | **`RAMB36E2`** | 122 / 144 (84.72%) | **0 / 144 (0.00%)** | **−122 RAMB36E2 (−100%!)** |
  | **Block RAM Tiles** | 124 / 144 (86.11%) | **2 / 144 (1.39%)** | **−122 tiles (98.4% freed)** |
  | **`RAMB18E2`** | 4 / 288 (1.39%) | **4 / 288 (1.39%)** | 0 |
  | **`URAM288`** | 0 / 64 (0.00%) | **15 / 64 (23.44%)** | **+15 URAM288 (13 ascal + 2 sdram)** |
  | **CLB LUTs** | 7,419 (6.33%) | **7,235 (6.18%)** | **−184 LUTs** |
  | **CLB Registers** | 7,317 (3.12%) | **7,495 (3.20%)** | +178 FFs |
  | **DSP48E2** | 12 (0.96%) | **12 (0.96%)** | 0 |
  | **OOC Synth WNS** | +2.370 ns (TNS 0) | **+2.026 ns (TNS 0.000 ns)** | Closed |
  | **Full SoC P&R WNS** | +0.881 ns (TNS 0) | **+1.445 ns (TNS 0.000 ns)** | **+0.564 ns faster!** |
  | **Full SoC P&R WHS / WPWS** | +0.011 / +0.345 ns | **+0.012 / +0.345 ns** | 0 / 31,506 failing |
- **Standalone Linux HPS Daemon (`platform/src/kv260_hps_daemon.c`):**
  - Integrates `hps_io_host.c`, `cdrom_cue.c`, `input_map.c`, and `mister_ini.c` into one static `aarch64` service (`kv260-hps-daemon`).
  - Safe MMIO guard: checks `/sys/class/fpga_manager/fpga0/state == "operating"` and `GAMMA_STATUS (0x8000100C) == 0x47414Dxx` before touching any registers.
  - Provides 1 Hz live Linux RTC/Timestamp injection, 120 Hz `/dev/input/event*` gamepad/keyboard/mouse polling (`joy0..3`, dual-analog, `ps2_key`, `ps2_mouse`, reset combo), `boot.rom`/`boot0..3.rom` auto-loader, 4-slot `.vhd`/`.img`/`.dsk` + `.cue` CD-ROM/CDDA service, atomic SRAM autosave, and `--dry-run`/`--once` modes.
- **Verification:**
  - **7/7 Verilator `-Wall` suites** passing with **0 warnings** (`tb_sdram_bridge` 6/6, `tb_ascal` 3/3, `tb_hps_io` 13/13, `tb_ddram_axi` 6/6, `tb_audio_lpf` 4/4, `tb_crt_filter` 6/6, `tb_sys_top` 3/3).

## Sprint 6A Additions (2026-12-25)
- **Native MAME `.chd` v5 CD-ROM Reader (`platform/src/cdrom_chd.{c,h}`):** Zero-external-dependency MAME CHD v5 reader with built-in RFC 1951 raw DEFLATE inflate, uncompressed & Huffman-RLE compressed v5 hunk map decoder, `CHT2`/`CHTR`/`CHGD` TOC parser (including 4-frame MAME track padding), cooked 2048B data sector & 2352B CDDA PCM readback, and automatic `.chd`/`.cue` detection in `kv260-webui` `/api/media`. Verified by `test_cdrom_chd` + `test_webui.sh` (14/14 host C suites `-Wall -Wextra -Werror` + static `aarch64`).
- **Real-Time Hardware HDMI Controller Input Overlay + Live FPS HUD (`rtl/kv260_input_hud.sv`):** Zero-BRAM, 1-cycle-pipelined 1080p60 DP overlay drawing semi-transparent D-Pad + 6 Action Buttons + Start/Select + live 2-digit BCD Core FPS & health dot directly from `hps_io` `joystick_0` with 2-FF `ASYNC_REG` CDC. Verified by `tb_input_hud` (Verilator `-Wall` 0 warnings, 11/11 suites) and Vivado 2024.1 OOC synthesis on `xck26-sfvc784-2LV-c` (**178 LUTs [0.15%], 87 FFs, 0 BRAM, 0 URAM, 0 DSP, WNS = +4.794 ns, TNS = 0.000 ns**).
- **`kv260-menu` v4 (`platform/src/kv260_menu.c`):** Added dedicated **Video & Scaler** tab (Scaler Filter, Hardware TATE 0°/90°/180°/270°, CRT Scanlines, Shadow Mask, Input HUD toggle, HDMI mode, Aspect Ratio — persisted to `MiSTer.ini` and applied live via `POST /api/scaler`), `[ARC]`/`[PC]`/`[CON]`/`[SYS]` category badges for all cores including `mister_breakout` & `mister_template`, and live INA260 watts + `core_fps` in the menu footer. Deployed and verified live on KV260 with all 9/9 WebUI HTTP 200 JSON endpoints.

## Sprint 6B Additions (2026-12-25)
- **Generic Dual-Core Split-Screen / Picture-in-Picture (PiP) Compositor (`rtl/kv260_dual_compositor.sv` + `sim/tb_dual_compositor.{sv,cpp}`):** Zero-BRAM, 0-URAM, 1-cycle-pipelined 1080p60/4K30 hardware compositor generalizing Dirt Fox Dual so ANY two MiSTer cores share one HDMI display + split L/R 48 kHz audio (Mode 0 Core A bypass, Mode 1 Core B switch, Mode 2 Side-by-Side Split-Screen with 2 px center divider + split L/R mono audio, Mode 3 PiP 480×270 inset in 4 configurable corners with 2 px border + saturated audio mix). Verified by `tb_dual_compositor` (Verilator `-Wall` 0 warnings) and Vivado 2024.1 OOC synthesis on `xck26-sfvc784-2LV-c` (**236 LUTs [0.20%], 66 FFs [0.03%], 0 BRAM, 0 URAM, 0 DSP, WNS = +4.882 ns, TNS = 0.000 ns**).
- **Hardware Zero-Lag Input-to-Display Latency & Frame-Delta Meter (`rtl/kv260_latency_meter.sv` + `sim/tb_latency_meter.{sv,cpp}`):** Measures exact microseconds in PL hardware from any `hps_io` button rising edge to next HDMI/DP VSync (`dp_vsync` toggle-synchronized CDC), with rollover-safe 65535 µs clamp, exact running min/max/avg (0-DSP serial divider), and single-cycle `clear_stats` strobe. Verified by `tb_latency_meter` (Verilator `-Wall` 0 warnings) and Vivado 2024.1 OOC synthesis (**196 LUTs [0.17%], 242 FFs [0.10%], 0 BRAM, 0 URAM, 0 DSP, WNS = +6.307 ns, TNS = 0.000 ns**).
- **Full `kv260_sys_top` Integration & Telemetry (`0x2034`..`0x2040`):** Wired `kv260_input_hud` (`0x2034`) and `kv260_latency_meter` (`0x2038`/`0x203C`/`0x2040`) directly into `kv260_sys_top.sv`, verified in `tb_sys_top` (5/5 PASS) and Vivado 2024.1 OOC synthesis (**7,743 LUTs [6.61%], 3,732 FFs [1.59%], 0 RAMB36E2, 15× URAM288, 12 DSPs, WNS = +1.442 ns, TNS = 0.000 ns**). Exposed `latency_us` / `latency_avg_us` / `latency_max_us` / `latency_samples` in `kv260-hps-daemon` telemetry JSON and `kv260-webui` `GET /api/status` & `GET /api/scaler` (with live `0x2034` HUD toggle in `POST /api/scaler`).
- **MiSTer Downloader / `update_all` KV260 Scripts (`platform/scripts/{kv260-sync-clock,downloader.ini.kv260,update_all.ini.kv260,kv260_update_all.sh}`):** Live-verified on KV260 with 0 Cyclone V `.rbf` files touched.
- **Full Regression:** **13/13 Verilator `-Wall` suites** (0 warnings) & **14/14 host C suites** (`-Wall -Wextra -Werror`) + static `aarch64` cross-build 100% PASS.

### Sprint 6C — Live Deployment, Offline Bootable SD Image Refresh & Final Regression
- **Live KV260 Sprint 6B Deployment:** Deployed static `aarch64` `kv260-webui` (v6) and `kv260-hps-daemon` (with live `latency_us`, `latency_avg_us`, `latency_max_us`, `latency_samples`, and `input_hud` telemetry), restarted `S95kv260-webui`, and verified **12/12 WebUI GET JSON endpoints** return HTTP 200 (`/api/status`, `/api/cores`, `/api/ini`, `/api/scaler`, `/api/media`, `/api/scripts`, `/api/peers`, `/api/inputs`, `/api/recordings`, `/api/cheats`, `/api/savestate`, `/api/rewind`). Live KV260 healthy at `3.40 W` (INA260, `5.045 V` / `0.673 A`), `33.9 GB` free on `/dev/root`, `kv260-menu` v4 + `kv260-webui` + `kv260-lanlink` running.
- **Reproducible Offline Bootable SD Image (`scripts/refresh_kv260_sd_image.sh`):** Unprivileged, block-device-safe (`dd`/`resize2fs`/`debugfs`/`e2fsck`/`fsck.vfat`) refresher that expands Partition 2 (`rootfs`) to 512 MiB (`S05resize-root` auto-expands on first boot), updates Partition 1 (`boot.scr` & `boot.scr.uimg`) in-place to quiet HDMI boot (`boot_debug=0`, serial recovery preserved), and syncs all static `aarch64` binaries (`kv260-menu` v4, `kv260-webui` v6, `kv260-hps-daemon`, `kv260-lanlink`, `kv260-tone`, `kv260-mra`, `kv260-mkimage`, `kv260-core-run`, `kv260-boot-config`, `kv260-video-mode`, `kv260-sync-clock`), native downloader runtime (`curl`, `7zz`, `ca-certificates.crt`), KV260-safe scripts (`kv260_update_all.sh`, `downloader.sh`, `update_all.sh`, `downloader.ini`, `update_all.ini`), quiet `MiSTer.ini`, and all 4 verified KV260 bitstreams + `.kvcore` manifests (`dirtfox`, `z86_pc`, `mister_template`, `mister_breakout`). Verified clean with `fsck.vfat -n` (0 errors) and `e2fsck -fn` (0 errors, `4455/131072` files, `59748` free blocks / ~233 MiB free).
- **Final Platform Regression:** **13/13 Verilator `-Wall` suites** (0 warnings) & **14/14 host C suites** (`-Wall -Wextra -Werror`) 100% PASS.
