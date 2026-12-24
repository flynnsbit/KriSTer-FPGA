#!/bin/sh
echo ===PLL===
for a in 0xFF5E0020 0xFF5E0030 0xFD1A002C; do printf "%s = " $a; devmem $a 32; done
echo ===PLLCLK===
grep -E 'iopll |rpll |dpll |vpll | apll ' /sys/kernel/debug/clk/clk_summary
