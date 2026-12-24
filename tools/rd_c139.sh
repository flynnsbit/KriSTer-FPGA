#!/bin/sh
# read-only dump of mapped KV260 Dirt Fox ctrl regs at 0x80000000
# Usage: KV_HOST=<kv260-ip> tools/rd_c139.sh   (or run the python block directly on the KV260)
: "${KV_HOST:?set KV_HOST to the KV260 IP address}"
ssh -o BatchMode=yes "root@${KV_HOST}" 'python3 - <<"PY"
import mmap,os,struct
f=os.open("/dev/mem",os.O_RDONLY|os.O_SYNC)
m=mmap.mmap(f,4096,mmap.MAP_SHARED,mmap.PROT_READ,offset=0x80000000)
for o in (0x00,0x30,0x34,0x44):
    v=struct.unpack_from("<I",m,o)[0]
    print(hex(o),hex(v))
PY'
