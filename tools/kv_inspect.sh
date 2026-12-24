#!/bin/sh
echo ===IOMEM===
grep -iE '40000000|reserved|dirtfox|cma' /proc/iomem
echo ===DMESG_RES===
dmesg | grep -iE 'reserved|40000000|cma|fpga|overlay' | head -n 40
echo ===DT_RESERVED===
ls /sys/firmware/devicetree/base/reserved-memory/
for d in /sys/firmware/devicetree/base/reserved-memory/*/; do echo "$d"; od -An -tx1 "$d/reg" 2>/dev/null | head -n 2; done
echo ===PS===
ps -o pid,ppid,tty,stat,args | head -n 60
echo ===INITTAB===
cat /etc/inittab
echo ===MD5===
md5sum /lib/firmware/dirtfox-kv260/* /opt/dirtfox-kv260/dirtfox_kv260_loader
echo ===OVERLAYS===
ls /sys/kernel/config/device-tree/overlays/ 2>&1
echo ===FPGA===
cat /sys/class/fpga_manager/fpga0/state
echo ===CLK===
grep -E 'pl0_ref|pl1_ref|dp_video' /sys/kernel/debug/clk/clk_summary
echo ===VIDEO===
ls /dev/dri /dev/fb0 2>&1; cat /sys/class/graphics/fb0/modes 2>&1
