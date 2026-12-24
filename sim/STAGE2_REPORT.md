# Stage 2 Report: Dirt Fox KV260 dual cabinets (side-by-side 1080p)

ROM: `../roms/dirtfoxj.bin`  
Frames run: 970  
clk_sys cycles: 915185727  
clk_dp cycles: 7334826  
C139 PL ring enabled: yes (CTRL=0x08)  

## CEA-861 1080p60 timing

| Metric | Measured | Expected | Result |
|---|---:|---:|---|
| H_TOTAL | 2200 | 2200 | PASS |
| V_TOTAL | 1125 | 1125 | PASS |
| H_ACTIVE | 1920 | 1920 | PASS |
| V_ACTIVE | 1080 | 1080 | PASS |
| HSYNC width | 44 | 44 | PASS |
| VSYNC width | 5 | 5 | PASS |

## AXI4 (8 ports: m0..m3 cab0, m4..m7 cab1)

Protocol errors: 0 (PASS)

## Graphics (DisplayPort pins only)

- Cab 0 viewport [272..943, 108..971] non-black: 558261 / 580608 (96.15%), colors: 166 — PASS
- Cab 1 viewport [976..1647, 108..971] non-black: 558261 / 580608 (96.15%), colors: 166 — PASS
- Non-black pixels outside both viewports (incl. 32px gap): 0 — PASS

## Overall: PASS
