# KV260 MiSTer Platform Architecture & Roadmap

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
