# KriSTer FPGA

Open-source **MiSTer-compatible FPGA platform & drop-in core kit** for the **AMD Kria KV260** (ZynqMP UltraScale+ — 4× Cortex-A53, 4 GB DDR4, 256K LUTs, URAM, DisplayPort 1.4 / HDMI, VCU, INA260 power telemetry).

Repository: <https://github.com/flynnsbit/KriSTer-FPGA>

## Highlights

* **Drop-In `kv260_sys_top` Core Kit (`rtl/kv260_sys/`):** Run MiSTer `emu.sv` cores on Kria KV260 with `0 RAMB36E2`, `15× URAM288`, `WNS = +1.442 ns` in Vivado 2024.1.
* **Video & Audio Pipeline:**
  * `kv260_ascal` — Sharp-Bilinear / Bilinear / Nearest scaler, dynamic `VIDEO_ARX/ARY`, and hardware TATE 90°/180°/270° rotation
  * `kv260_ddr_fb` — DDR4 triple-buffer framebuffer + 480i bob/weave deinterlacer
  * `kv260_dual_compositor` — Generic Dual-Core Split-Screen & 4-corner PiP compositor with L/R split & saturating audio mix
  * `kv260_input_hud` & `kv260_latency_meter` — Zero-BRAM hardware HDMI Controller Input + FPS HUD and sub-µs Input-to-Display latency meter
  * `kv260_audio_fifo` + `kv260-audio-bridge` — 48 kHz URAM PCM FIFO + ALSA DPDMA audio bridge
* **Linux Control Plane (`platform/`):**
  * `kv260-menu` v4 — 1080p framebuffer menu with `_Arcade/_Console/_Computer/_Utility` browsing, Favorites/Recents, live Video & Scaler tab, INA260 wattage & FPS bar
  * `kv260-webui` v6 — Zero-dependency C HTTP/1.1 companion WebUI (live view/record, scaler/TATE/CRT, cheats, save states, rewind, scripts console, LAN peers, telemetry)
  * `kv260-hps-daemon` — AXI4-Lite HPS I/O daemon with native MAME `.chd` v5 & `.cue/.bin` CD-ROM reader
  * Official MiSTer `downloader.sh` / `update_all.sh` KV260 integration (`kv260-mra` CRC assembly, zero Cyclone V `.rbf` pollution)
* **Included Cores:**
  * **Dirt Fox Dual** (Namco System 2, 1989) — side-by-side dual-cabinet (`NUM_CABS=2`) with in-FPGA Namco C139 serial link & `dirtfox-kv260-netd` 3+ player MiSTer LAN ring
  * **`z86_pc`** — x86 PC core on KV260
  * **`mister_breakout`** & **`mister_template`** — Reference cores built on `kv260_sys_top`

> **ROMs and BIOS files are not included.** Supply your own legally owned ROMs/BIOS files (or use the KV260 `downloader.sh` / `tools/mra_pack.py` helpers).

## Repository layout

| Path | Contents |
| --- | --- |
| `rtl/` | KV260 platform & Dirt Fox Dual RTL: `kv260_ascal`, `kv260_ddr_fb`, `kv260_dual_compositor`, `kv260_input_hud`, `kv260_latency_meter`, `kv260_hps_io`, `kv260_sdram_bridge`, `kv260_ddram_axi` |
| `rtl/kv260_sys/` | Drop-in MiSTer `Template_MiSTer/sys` replacement (`kv260_sys_top.sv`, `kv260_video_mixer.sv`, `kv260_arcade_video.sv`, `kv260_scandoubler.sv`, `kv260_hq2x.sv`) |
| `platform/` | Linux userspace platform (`kv260-menu`, `kv260-webui`, `kv260-hps-daemon`, `cdrom_chd`, `cdrom_cue`, `mister_ini`, manifests, host & integration test suites) |
| `ns2_rtl/` | Namco System 2 core RTL (from MiSTer), including the C139 link (`ns2_c139.sv`) |
| `vivado/` | Vivado 2024.1 build & OOC synthesis scripts (`build_kv260.tcl`, `build_kv260_template.tcl`, `build_kv260_breakout.tcl`, constraints) |
| `linux/` | `dirtfox_kv260_loader.c`, `dirtfox-kv260-netd.c` (UDP C139 bridge), `pl.dtsi`, `shell.json` |
| `sim/` | Verilator `-Wall` testbenches for platform IP, `kv260_sys_top`, and Dirt Fox C139 LAN |
| `docs/` | [MiSTer Parity Matrix](docs/MISTER_PARITY_MATRIX.md), [Porting Guide](docs/PORTING_MISTER_CORES_TO_KV260.md), [Platform Architecture](docs/KV260_MISTER_PLATFORM.md) |
| `tools/` | ROM packing (`mra_pack.py`), input helpers, debug scripts |
| `sd/` | `build_kv260_sdcard.sh` to assemble a bootable offline KV260 SD image |
| `z86/menu/` | `z86-kv260-launch` wrapper and legacy boot menu |

## Build the platform userspace & run tests

```sh
cd platform
make test          # Run all host C & integration test suites (-Wall -Wextra -Werror)
make aarch64       # Cross-compile static aarch64 binaries for KV260
```

## Build bitstreams (Vivado 2024.1)

From the repository root:

```sh
# Dirt Fox Dual (default NUM_CABS=2) or single cabinet:
vivado -mode batch -source vivado/build_kv260.tcl -tclargs 2
vivado -mode batch -source vivado/build_kv260.tcl -tclargs 1

# Reference kv260_sys_top core kit bitstreams:
vivado -mode batch -source vivado/build_kv260_template.tcl
vivado -mode batch -source vivado/build_kv260_breakout.tcl
```

Convert the generated `.bit` to `.bit.bin` for `xmutil`/`fpgautil` (with `bootgen -image` and a `bitstream` BIF) and compile device-tree overlays with:

```sh
dtc -@ -I dts -O dtb -o dirtfox-kv260.dtbo linux/pl.dtsi
```

## Build & run Dirt Fox Dual on KV260

```sh
aarch64-linux-gnu-gcc -O2 -static linux/dirtfox_kv260_loader.c -o dirtfox_kv260_loader
aarch64-linux-gnu-gcc -O2 -static linux/dirtfox-kv260-netd.c -o dirtfox-kv260-netd
```

On the KV260:

```sh
xmutil unloadapp; xmutil loadapp dirtfox-kv260
# Local dual-cabinet linked play (loader starts netd in local mode):
/opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin
# 3+ player LAN with a MiSTer peer:
/opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin --peer <mister-ip>:15103
```

## Documentation

* [KriSTer FPGA — Authoritative MiSTer Feature Parity Matrix](docs/MISTER_PARITY_MATRIX.md)
* [KriSTer FPGA — Porting MiSTer FPGA Cores to AMD Kria KV260](docs/PORTING_MISTER_CORES_TO_KV260.md)
* [KriSTer FPGA — Platform Architecture & Roadmap](docs/KV260_MISTER_PLATFORM.md)

## License

GPL-3.0 (matching upstream MiSTer FPGA & Namco System 2 core components).
