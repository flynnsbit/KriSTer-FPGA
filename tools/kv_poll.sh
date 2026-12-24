#!/bin/sh
sleep 20
echo ===STDOUT===
cat /tmp/dirtfox.stdout
echo ===PS===
ps -o pid,stat,time,args | grep dirtfox | grep -v grep
cat /proc/$(pidof dirtfox_kv260_loader)/status 2>/dev/null | grep -E 'State'
echo ===STATUS===
for i in 1 2 3; do printf "STATUS "; devmem 0x80000004 32; printf "DL_ADDR "; devmem 0x80000008 32; sleep 1; done
