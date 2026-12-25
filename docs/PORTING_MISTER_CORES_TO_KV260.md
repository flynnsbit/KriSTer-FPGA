# KriSTer FPGA — Porting MiSTer FPGA Cores to AMD Kria KV260

This guide explains how to drop any upstream GitHub MiSTer FPGA core (`emu.sv`) onto the KV260 `Template_MiSTer/sys` Drop-In Core Kit (`rtl/kv260_sys/kv260_sys_top.sv`).

## 1. Architecture Mapping (DE10-Nano -> Kria KV260)

| MiSTer `Template_MiSTer/sys` Block | KV260 Drop-In Replacement | Bus / Interface |
|---|---|---|
| `sys_top.v` | `rtl/kv260_sys/kv260_sys_top.sv` | ZynqMP PS AXI4-Lite (16 KB) + HP0/HP1 64-bit AXI4 |
| `hps_io.sv` | `rtl/kv260_hps_io.sv` (v2) | AXI4-Lite `0x0000..0x0FFF` (status, 4x joy, analog, spinner, lightgun, rumble, RTC, 4-slot SD + 512B buffer, UART, ioctl, autosave) |
| `ddram.sv` (Avalon-MM) | `rtl/kv260_ddram_axi.sv` | HP0 64-bit AXI4 Master (`DDRAM_*` burst 1..64, partial `BE`) |
| `sdram.sv` (DE10 physical chip) | `rtl/kv260_sdram_bridge.sv` | HP1 64-bit AXI4 Master with 64 KB 1-cycle write-back L1 cache |
| `ascal.vhd` | `rtl/kv260_ascal.sv` | `CLK_VIDEO`/`CE_PIXEL` CDC, auto `src_w x src_h`, dynamic `VIDEO_ARX/ARY` pillarbox/letterbox, hardware TATE 90°/180°/270° |
| `video_mixer.sv` | `rtl/kv260_sys/kv260_video_mixer.sv` | Drop-in wrapper over `kv260_scandoubler` + `kv260_hq2x` |
| `arcade_video.v` | `rtl/kv260_sys/kv260_arcade_video.sv` | Drop-in arcade RGB unpack + FX + `ascal_rotate` |
| `scandoubler.v` / `hq2x.sv` | `rtl/kv260_sys/kv260_scandoubler.sv`, `kv260_hq2x.sv` | 2x line-doubler + scanlines + 3x3 edge-preserving HQ2x |
| `gamma_corr.sv` | `rtl/kv260_gamma_lut.sv` | AXI4-Lite `0x1000..0x10FF` (256x8 RGB LUTs) |
| CRT / Shadow Mask | `rtl/kv260_crt_filter.sv` | AXI4-Lite `0x2000` (scanlines, aperture grille, slot mask) |
| OSD | `rtl/kv260_osd_overlay.sv` | AXI4-Lite `0x2004..0x2008` (40x16 hardware text OSD) |
| `audio_out.v` / LPF | `rtl/kv260_audio_lpf.sv` | AXI4-Lite `0x200C` (48 kHz 2-pole IIR LPF + Q1.15 gain/mono/mute) |

## 2. Step-by-Step Core Porting Checklist

1. **Drop in `emu.sv`:** Place the upstream MiSTer `emu` module in your core RTL list (see `rtl/examples/mister_template_emu.sv` for the reference port contract).
2. **Swap Altera/Intel Primitives:**
   - Replace `altsyncram` / `altdpram` with inferred SystemVerilog BRAM/URAM (`(* ram_style = "block" *)` or `"ultra"`).
   - Replace `altera_pll` with Xilinx `MMCME4_BASE` / `clk_wiz` generating `CLK_50M` and the core's `clk_sys` / `CLK_VIDEO`.
3. **Connect Video:** Keep `video_mixer` or `arcade_video` by aliasing to `kv260_video_mixer` / `kv260_arcade_video`. Set `VIDEO_ARX`, `VIDEO_ARY`, and `VIDEO_ROTATE` (`00` normal, `01` TATE 90° CW, `10` 180°, `11` TATE 270° CCW) — `kv260_ascal` auto-measures active resolution and centers the viewport automatically.
4. **Connect Memory:**
   - Wire `DDRAM_*` directly to `kv260_sys_top` (`kv260_ddram_axi` on HP0).
   - Wire 16-bit `SDRAM_*` directly to `kv260_sys_top` (`kv260_sdram_bridge` on HP1 — 1-cycle L1 cache hits backed by KV260 DDR4).
5. **Host Integration (`hps_io_host` & `kv260-webui` v4):**
   - Place BIOS / ROMs in `/media/fat/games/<core>/boot.rom` (or `boot0.rom..boot3.rom`) for automatic IOCTL streaming via `hps_io_autoload_boot_roms()`.
   - Mount virtual disks (`.vhd`/`.img`/`.dsk`) or CD-ROM `.cue`/`.bin` images via `POST /api/media`.
   - Backup RAM / SRAM auto-persists atomically to `/media/fat/saves/<core>/<game>.sav` and is inspectable via `GET /api/saves`.

## 3. Shift-Left Verification Gate

Before running Vivado synthesis, verify every ported core in Verilator with `-Wall` (0 warnings):
```bash
cd sim
verilator -Wall --cc --exe --build -j 4 --Mdir obj_dir_sys_top --top-module tb_sys_top \
  ../rtl/kv260_hps_io.sv ../rtl/kv260_ddram_axi.sv ../rtl/kv260_sdram_bridge.sv \
  ../rtl/kv260_ascal.sv ../rtl/kv260_gamma_lut.sv ../rtl/kv260_crt_filter.sv \
  ../rtl/kv260_osd_overlay.sv ../rtl/kv260_audio_lpf.sv \
  ../rtl/kv260_sys/kv260_scandoubler.sv ../rtl/kv260_sys/kv260_hq2x.sv \
  ../rtl/kv260_sys/kv260_video_mixer.sv ../rtl/kv260_sys/kv260_arcade_video.sv \
  ../rtl/kv260_sys/kv260_sys_top.sv ../rtl/examples/mister_template_emu.sv \
  tb_sys_top.sv tb_sys_top.cpp && ./obj_dir_sys_top/Vtb_sys_top
```
