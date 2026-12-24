# KV260 CRT Direct Video & PMOD Hardware Guide

## 1. Can KV260 Output Direct Video (240p) on One Port and 1080p on the Other Simultaneously?
**No — DisplayPort and HDMI on the KV260 Carrier Card are hardware-cloned from a single ZynqMP DisplayPort TX (`zynqmp-dpsub`).**
- The ZynqMP PS has **one** DisplayPort controller (2-lane HBR2) feeding an **STDP4320** DP-to-DP+HDMI splitter/converter.
- Both physical connectors always carry the **exact same video timing and resolution**.
- If simultaneous CRT + 1080p capture is needed, split the output externally with a distribution amp + external scaler (e.g., RetroTINK / OSSC).

## 2. MiSTer Direct Video (15 kHz 240p / 480i) Setup on KV260
Because KV260 has only **1x 12-pin PMOD** (8 signal I/Os — not enough for 18/24-bit analog RGB + sync), **MiSTer Direct Video over DP-to-VGA or HDMI-to-VGA** is the zero-lag 24-bit RGB CRT path.

### Recommended Hardware Chain
1. **KV260 DP or HDMI** -> **Active zero-framebuffer DP-to-VGA or HDMI-to-VGA DAC** (e.g., StarTech DP2VGA2 / Tendak / Delock).
2. **VGA (RGBHV 15 kHz)** -> **PVM/BVM** (VGA-to-BNC / sync combiner) or **Consumer CRT TV** (RGB-to-Component/S-Video/Composite transcoder).

### Supported Direct Video Super-Resolutions (`MiSTer.ini`)
```ini
[MiSTer]
direct_video=1
direct_video_mode=1920x240p60   ; or 2560x240p60, 1440x480i60, 640x480p60
vscale_mode=1
vga_scaler=0
```
- `1920x240p60` / `2560x240p60`: 15.7 kHz super-resolution keeping DP/HDMI pixel clock >= 37-50 MHz while scanning native 240p on a 15 kHz CRT.
- `1440x480i60`: 15.7 kHz interlaced for 480i titles.
- `640x480p60`: 31 kHz progressive for VGA PC CRT monitors.
- **EDID Safety Guard:** `kv260-video-mode --direct-video <mode>` refuses to force 15 kHz onto a 1080p-only capture card unless `--force` is passed (always test with `--dry-run` first).

## 3. KV260 Single 12-Pin PMOD (J2) — SNAC / UART Pinout
KV260 carrier provides one Digilent 12-pin PMOD (**J2**): 8 PL GPIO pins (`HDA11`..`HDA18`, 3.3V CMOS), 2x GND, 2x 3.3V.

| PMOD Pin | KV260 Net | Suggested SNAC Function | Suggested UART/Debug |
|---|---|---|---|
| 1 | PMOD_D0 | SNAC IO0 (Clock) | TXD |
| 2 | PMOD_D1 | SNAC IO1 (Latch) | RXD |
| 3 | PMOD_D2 | SNAC IO2 (Data P1) | RTS |
| 4 | PMOD_D3 | SNAC IO3 (Data P2) | CTS |
| 5 | GND | GND | GND |
| 6 | 3V3 | 3.3V (max 200 mA) | 3.3V |
| 7 | PMOD_D4 | SNAC IO4 (Data P3) | GPIO4 |
| 8 | PMOD_D5 | SNAC IO5 (Data P4) | GPIO5 |
| 9 | PMOD_D6 | SNAC IO6 (Lightgun/Aux) | GPIO6 |
| 10 | PMOD_D7 | SNAC USER_IO | GPIO7 |
| 11 | GND | GND | GND |
| 12 | 3V3 | 3.3V | 3.3V |

> **Note:** Always use a 3.3V<->5V level-shifter SNAC adapter for 5V controllers (NES/SNES/Genesis/PSX).
