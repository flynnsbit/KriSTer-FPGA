#!/bin/sh
echo ===MENU===
ps -o pid,tty,stat,args | grep -E 'kv260-menu|dirtfox' | grep -v grep
MPID=$(pidof kv260-menu)
echo menu_pid=$MPID
[ -n "$MPID" ] && kill -STOP $MPID
echo ===UNLOAD_Z86===
/usr/bin/z86-run --unload 2>&1 | tail -n 5
echo ===OVERLAY===
D=/sys/kernel/config/device-tree/overlays/dirtfox-kv260
rmdir $D 2>/dev/null
mkdir -p $D
cat /lib/firmware/dirtfox-kv260/dirtfox-kv260.dtbo > $D/dtbo 2>&1
echo dtbo_rc=$?
cat $D/status 2>&1
dmesg | tail -n 15
echo ===FPGA===
cat /sys/class/fpga_manager/fpga0/state
echo ===CLK===
grep -E 'pl0_ref |pl1_ref ' /sys/kernel/debug/clk/clk_summary
grep -E '^ +pl[01]_ref ' /sys/kernel/debug/clk/clk_summary
echo ===RESETS_DT===
ls /proc/device-tree/fpga-region/ 2>&1
echo ===PSREGS===
for a in 0xFF5E00C0 0xFF5E00C4 0xFFD80060 0xFF419000 0xFD380000 0xFD380014 0xFD390000 0xFD3A0000 0xFD3B0000; do printf "%s = " $a; devmem $a 32; done
echo ===CTRL_PRE===
printf "0x80000000 = "; devmem 0x80000000 32
printf "0x80000004 = "; devmem 0x80000004 32
