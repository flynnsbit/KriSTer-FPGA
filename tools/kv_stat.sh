#!/bin/sh
echo ===CLK===
grep -E 'pl0_ref|pl1_ref' /sys/kernel/debug/clk/clk_summary
echo ===REGS===
for a in 0xFF5E00C0 0xFF5E00C4 0xFD4AB070 0xFD4AB120 0xFD4AB124 0xFD4AB224; do printf "%s = " $a; devmem $a 32; done
echo ===STATUS===
for i in 1 2 3 4 5 6; do printf "STATUS "; devmem 0x80000004 32; sleep 0.5; done
echo ===PS===
ps | grep -E 'dirtfox|kv260-menu' | grep -v grep
echo ===LOG===
cat /tmp/dirtfox.log
