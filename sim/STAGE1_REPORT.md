# Stage 1 Report: Dirt Fox KV260 single cabinet

ROM: `../roms/dirtfoxj.bin`  
Frames run: 968  
clk_sys cycles: 913563708  
clk_dp cycles: 7334826  

## CEA-861 1080p60 timing

| Metric | Measured | Expected | Result |
|---|---:|---:|---|
| H_TOTAL | 2200 | 2200 | PASS |
| V_TOTAL | 1125 | 1125 | PASS |
| H_ACTIVE | 1920 | 1920 | PASS |
| V_ACTIVE | 1080 | 1080 | PASS |
| HSYNC width | 44 | 44 | PASS |
| VSYNC width | 5 | 5 | PASS |

## AXI4

Protocol errors: 0 (PASS)

## Graphics (DisplayPort pins only)

- Viewport [624..1295, 108..971] non-black pixels: 558261 / 580608 (96.15%) — PASS
- Distinct RGB colours in viewport: 166 — PASS
- Non-black pixels outside viewport: 0 — PASS

## Overall: PASS
