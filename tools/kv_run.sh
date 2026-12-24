#!/bin/sh
cd /opt/dirtfox-kv260
rm -f /tmp/dirtfox.log
nohup /opt/dirtfox-kv260/dirtfox_kv260_loader /opt/dirtfox-kv260/dirtfox.bin </dev/null >/tmp/dirtfox.stdout 2>&1 &
echo loader_pid=$!
sleep 8
echo ===STDOUT===
cat /tmp/dirtfox.stdout
echo ===LOG===
cat /tmp/dirtfox.log 2>&1
echo ===PS===
ps | grep dirtfox | grep -v grep
echo ===STATUS===
for i in 1 2 3 4 5; do printf "STATUS "; devmem 0x80000004 32; sleep 0.3; done
printf "CTRL "; devmem 0x80000000 32
echo ===PSREGS===
for a in 0xFF5E00C0 0xFF5E00C4 0xFF419000 0xFD380000 0xFD380014 0xFD390000 0xFD3A0000 0xFD3B0000 0xFD4AB070 0xFD4AB120 0xFD4AB124 0xFD4AB224 0xFD4AA00C 0xFD4AA014 0xFD4AA018 0xFD4AA01C; do printf "%s = " $a; devmem $a 32; done
echo ===DMESG===
dmesg | tail -n 8
