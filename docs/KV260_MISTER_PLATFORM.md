# KriSTer FPGA — Platform Architecture & Roadmap

First-principles mapping of `Main_MiSTer` core platform functionality onto the AMD Kria KV260 (Zynq UltraScale+ MPSoC: quad-core Cortex-A53 Linux PS + UltraScale+ PL).

## 1. First-Principles Comparison: DE10-Nano (`Main_MiSTer`) vs Kria KV260

| Subsystem | DE10-Nano (`Main_MiSTer`) | Kria KV260 Platform | Status |
|---|---|---|---|
| **Core Discovery** | `.rbf` files in `_Arcade/`, `_Computer/`, `_Console/`, `_Utility/` | Drop-in `.kvcore` manifests in `/media/fat/cores/` & `/media/fat/_*/` (bitstream, DTBO, launcher, ROM/VHD dir, config section) | **Phase 1 (Built & Verified)** |
| **Global & Per-Core Config** | `/media/fat/MiSTer.ini` (`[MiSTer]` + `[core]` sections) & `/media/fat/config/*.CFG` | `mister_ini` C library reading/writing `/media/fat/MiSTer.ini` + `/media/fat/config/<core>.cfg` (preserves comments & unknown keys) | **Phase 1 (Built & Verified)** |
| **Boot Menu & Core Browser** | `menu.rbf` + `Main_MiSTer` OSD | `kv260-menu` 1080p `/dev/fb0` UI (RGB565/XRGB8888), keyboard + gamepad navigation, category grouping, `bootcore` + `bootcore_timeout` auto-boot | **Phase 1 (Built & Verified)** |
| **Directory Layout** | `/media/fat/{_Arcade,_Computer,_Console,_Utility,config,games,saves,savestates,Scripts,wallpapers}` | Identical `/media/fat/` hierarchy created non-destructively by `install_mister_layout.sh` | **Phase 1 (Built & Verified)** |
| **Core Lifecycle & Recovery** | HPS resets FPGA & returns to `menu.rbf` on exit | `kv260-core-run.sh`: single-instance `flock`, NVRAM backup/restore hooks, configfs DT overlay + PS AXI width restore, guaranteed `AV_BUF` / `fb0` recovery on exit or crash | **Phase 1 (Built & Verified)** |
| **Input & Controller Mapping** | `evdev` + `/media/fat/config/inputs/input_<vid>_<pid>.map` + P1/P2 slots | `input_map` C library: USB/BT `evdev` hotplug, MiSTer-compatible `input_<vid>_<pid>.map` load/save, P1/P2 slot swap, live controller status view | **Phase 1 (Built & Verified)** |
| **Scripts Runner** | `/media/fat/Scripts/*.sh` on Linux VT/console | `kv260-menu` Scripts tab: discovers `/media/fat/Scripts/*.sh`, runs in live scrolling 1080p framebuffer terminal view, clean return on keypress | **Phase 1 (Built & Verified)** |
| **First-Party Utility Scripts** | `update_all`, `bt_pair`, `cifs_mount`, `system_info`, etc. | 6 zero-hardcoded-IP scripts: `system_info.sh`, `bt_pair.sh`, `audio_test.sh`, `network_smb.sh`, `lan_link_status.sh`, `nvram_backup.sh` | **Phase 1 (Built & Verified)** |
| **In-Core OSD Overlay** | `hps_io` SPI/BRAM OSD composited over core video (F12 / Guide) | Pre-launch Core Options screen persisted to `MiSTer.ini` / `<core>.cfg` + F12/Esc clean exit-to-menu (Phase 1); PL AXI-Lite OSD overlay compositor (Phase 2) | **Phase 1 (Pre-launch) / Phase 2 (In-Core PL Overlay)** |
| **Arcade `.mra` Auto-Packer** | `Main_MiSTer` parses `.mra` XML & streams merged ROMs from `.zip` | Planned `kv260-mra` CLI helper invoked by `kv260-core-run.sh` to build/cache ROM blobs from MAME zips on demand | **Phase 2 (Next)** |
| **Bluetooth & CIFS Kernel/Userspace** | Built into MiSTer Linux rootfs (`bluez`, `cifs-utils`) | Scripts detect dongle/BlueZ/CIFS cleanly today; add `bluez5_utils` + `CONFIG_BT_HCIBTUSB` + `CONFIG_CIFS` to Buildroot image | **Phase 2 (Next)** |
| **Savestates & Snapshots** | Core BRAM/DDR3 freeze + serialize to `/media/fat/savestates/` | Directory & manifest hooks ready; per-core DDR/BRAM state dump/restore over AXI-Lite | **Phase 3 (Future)** |
| **Core Updater / Downloader** | `downloader.sh` (`downloader.ini` + GitHub releases) | Planned `update_cores.sh` pulling signed release manifests (bitstreams + DTBOs + `.kvcore`) | **Phase 3 (Future)** |

---

## 2. Core Contracts & File Formats

### 2.1 `/media/fat/` Standardized Layout
```text
/media/fat/
  _Arcade/           # Arcade .kvcore manifests (or symlinks)
  _Computer/         # Computer .kvcore manifests (e.g., z86_pc)
  _Console/          # Console .kvcore manifests
  _Utility/          # Utility .kvcore manifests
  cores/             # Shared .kvcore manifests scanned alongside _*/
  config/
    <core>.cfg       # Per-core runtime options (key=value)
    inputs/
      input_<vid>_<pid>.map   # MiSTer-compatible evdev controller maps
    nvram/
      <core>/        # Auto-backed-up NVRAM / CMOS / SRAM snapshots
    smb.conf         # Optional SMB/CIFS share config (template only in repo)
  games/             # Per-core ROMs / disk images
  saves/             # Battery-backed saves / HDD overlays
  savestates/        # Future savestate snapshots
  Scripts/           # User & first-party executable *.sh scripts
  wallpapers/        # Optional 1080p menu backgrounds
  MiSTer.ini         # Global [MiSTer] + per-core [<core>] settings
```

### 2.2 Drop-In Core Manifest (`.kvcore`)
Adding a new KV260 core requires dropping a single `.kvcore` file into `/media/fat/cores/` or `/media/fat/_<Category>/` — **zero changes to `kv260-menu`**.

```ini
id=dirtfox
name=Dirt Fox (Dual Cabinet)
category=Arcade
description=Namco System 2 Dual 1080p60 + Split L/R Audio
bitstream=/lib/firmware/dirtfox-kv260/dirtfox-kv260.bit.bin
dtbo=/lib/firmware/dirtfox-kv260/dirtfox-kv260.dtbo
overlay=dirtfox-kv260
launcher=/opt/dirtfox-kv260/dirtfox_kv260_loader
rom=/opt/dirtfox-kv260/dirtfox.bin
config_section=dirtfox
nvram_dir=/media/fat/config/nvram/dirtfox
enabled=1
```

For disk-based computer cores (`z86_pc`), setting `vhd_dir=/root/z86-pc` and `auto_vhd_scan=1` causes `kv260-menu` to automatically expand every `*.vhd` image into selectable entries with size and VHD footer type (fixed/dynamic/differencing).

### 2.3 `MiSTer.ini` & Per-Core Config Precedence
1. `[MiSTer]` global defaults in `/media/fat/MiSTer.ini` (`bootcore`, `bootcore_timeout`, `audio_mode`, `video_mode`, `menu_theme`, `smb_enabled`).
2. `[<core>]` section overrides in `/media/fat/MiSTer.ini`.
3. `/media/fat/config/<core>.cfg` per-core overrides (written by the Core Options screen).

### 2.4 Crash-Safe Core Lifecycle (`kv260-core-run.sh`)
1. Acquires exclusive `flock` on `/run/lock/kv260-core.lock` (prevents overlapping FPGA overlays).
2. Unloads any conflicting FPGA overlay (`z86-run --unload` or `rmdir /sys/kernel/config/device-tree/overlays/<prev>`).
3. Runs NVRAM pre-launch restore hook if present.
4. Resolves `MiSTer.ini` + `/media/fat/config/<core>.cfg` into exact CLI flags for the core launcher.
5. On `EXIT` / `INT` / `TERM` (even after a core crash):
   - Runs NVRAM post-exit backup hook.
   - Restores PS AXI port widths (`0xFF419000 = 0x200`, `AFIFM2..5 RDCTRL/WRCTRL = 0x3b0`).
   - Restores DisplayPort `AV_BUF` to PS `fb0` if left in PL live-video mode and unblanks `/sys/class/graphics/fb0/blank`.
   - Returns control cleanly to `kv260-menu`.

### 2.5 Shift-Left Verification Strategy
Every C module (`mister_ini`, `core_manifest`, `input_map`, `fb_ui`, `kv260_menu`) and shell tool (`kv260-core-run.sh`, `install_mister_layout.sh`, and all 6 `Scripts/*.sh`) is compiled and tested natively on the x86_64 host first using `platform/Makefile` (`make test`), including headless offscreen 1920x1080 framebuffer rendering checks, before cross-compiling (`aarch64-linux-gnu-gcc -static`) and deploying to the KV260.

## Phase 2 & Phase 3 — Completed Features

### Phase 2A — Reusable In-Core PL AXI-Lite OSD Overlay
- **RTL:** `rtl/kv260_osd_overlay.sv` (40x16 character-cell BRAM + built-in 8x8 font ROM scaled 3x centered over 1080p60 live PL video, cyan MiSTer border, alpha-dimmed backdrop, highlight bar, bit-exact passthrough when disabled).
- **AXI-Lite registers (`rtl/kv260_ctrl_regs.sv`):**
  - `0x60 OSD_CTRL`: `[0]=enable`, `[4:1]=highlight_row`, `[5]=highlight_en`, `[7:6]=alpha`
  - `0x64 OSD_ADDR`: `[9:0]=row*40+col`
  - `0x68 OSD_DATA`: `[7:0]=ASCII`, `[15:8]=attr` (auto-increments `OSD_ADDR` on write)
- **Verification:** `sim/tb_osd_overlay.sv` + `.cpp` (5/5 Verilator tests PASS) + Vivado 2024.1 `vivado_build_c2_osd`.
- **In-Core C Driver & Loader (`platform/src/core_osd.c/.h`, `linux/dirtfox_kv260_loader.c`):**
  - Toggle live without interrupting gameplay via `F12`, `o`, gamepad `SELECT+START`, `SIGUSR1`, or `/tmp/dirtfox_osd_cmd`.
  - Live controls: Audio Mode (`Split` / `Blend` / `Mute`), Cab 0/1 Mute, Audio Test Tones, Savestate Slot `0..3`, Save/Load State, Reset Cabinets, Return to MiSTer Menu.

### Phase 2B — Video Modes (`video_mode`) & Quiet Boot (`boot_debug`)
- **Resolution options (`video_mode`):** `720p60`, `1080p60`, `1440p60`, `4k30` (3840x2160p30 — KV260 DP 2-lane HBR2 / STDP4320 HDMI 1.4 limit) + `aspect_ratio` (`auto`/`4:3`/`16:9`/`integer`) in `MiSTer.ini` and `kv260-menu` Core Options & System tabs.
- **EDID helper (`platform/kv260-video-mode.sh`):** Queries `/sys/class/drm/card*-*/modes` and falls back safely to `1080p60` when a requested mode is not advertised by the connected display. PL FPGA cores scan out native 1080p60 (3x integer scale for 288x224 arcade).
- **Quiet boot (`boot_debug=0` default):** `platform/kv260-boot-config.sh` + `platform/src/kv260_mkimage.c` atomically regenerate `/dev/mmcblk1p1/boot.scr` & `boot.scr.uimg` (preserving `boot.scr.orig` backups, serial `console=${z86_console}`, `cma=800M`, and `uio_pdrv_genirq.of_id=generic-uio`) and suppress `/etc/init.d/rcS` noise on `tty1` (logging to `/var/log/kv260-boot.log`). Toggleable in `kv260-menu` System & Core Options tabs.

### Phase 2C — `.mra` ROM Packer & Bluetooth / CIFS Rootfs Status
- **`.mra` Auto-Packer (`platform/src/kv260_mra.c`):** Zero-dependency C CLI (`kv260-mra`) supporting `<part>`, `crc`, `repeat`, `offset`, `length`, `pattern`, and `<interleave output="16|32">` from loose folders or `.zip` archives with IEEE CRC32 verification.
- **Bluetooth & CIFS Status (`platform/buildroot/kv260_mister_bt_cifs.fragment`):** Inspected `/proc/config.gz` on the current KV260 `6.18.0-z86` kernel; `CONFIG_BT`, `CONFIG_BT_HCIBTUSB`, and `CONFIG_CIFS` are currently unset in the stock SD image. Provided the tested kernel/Buildroot config fragment and build instructions in `platform/buildroot/` for enabling `btusb`/BlueZ and `mount.cifs` on the next rootfs refresh.

### Phase 3 — Savestates Manager & Core Updater
- **Savestates (`platform/src/savestate.c/.h`):** Versioned `.kss` binary container (`/media/fat/savestates/<core>/slot<0..3>.kss`) with `"KSS1"` magic, core ID check, timestamp, IEEE CRC32 integrity verification, and atomic `.tmp` + `rename`. Wired into `dirtfox_kv260_loader` OSD Slots 0–3 for Dirt Fox core/audio/DSW state snapshots (full M68K/M6809 CPU/RAM freeze hooks in `ns2_rtl/savestate/` remain a future PL extension).
- **Core Updater (`/media/fat/Scripts/update_cores.sh`):** MiSTer `update_all`-style updater supporting `--dry-run`, `--check`, `--apply`, SHA256 verification, atomic backups, and rollback, configured via `/media/fat/config/updater.conf`.
