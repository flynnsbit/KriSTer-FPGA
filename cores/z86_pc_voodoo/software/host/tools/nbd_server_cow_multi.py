#!/usr/bin/env python3
import socket, struct, sys, os, threading, signal, re

path = sys.argv[1]; port = int(sys.argv[2]); bind = sys.argv[3] if len(sys.argv) > 3 else '192.168.1.13'
dump_out = sys.argv[4] if len(sys.argv) > 4 else '/tmp/cow_text.txt'
size = os.path.getsize(path)
f = open(path, 'rb')
PS = 4096
dirty = {}
lock = threading.Lock()
stats = {'r': 0, 'w': 0, 'rb': 0, 'wb': 0}

def dump_cow(*_args):
    try:
        with open(dump_out, 'w', errors='replace') as out:
            # Directly extract C:\SCR.BIN from FAT32 root dir via in-RAM COW rd()
            try:
                bpb = rd(0x100000, 512)
                bps = struct.unpack('<H', bpb[11:13])[0]; spc = bpb[13]; rsvd = struct.unpack('<H', bpb[14:16])[0]
                nfats = bpb[16]; spf = struct.unpack('<I', bpb[36:40])[0]; root_cl = struct.unpack('<I', bpb[44:48])[0]
                fat_off = 0x100000 + rsvd * bps; data_off = fat_off + nfats * spf * bps; cl_sz = bps * spc
                cl = root_cl
                while 2 <= cl < 0x0FFFFFF8:
                    rawdir = rd(data_off + (cl - 2) * cl_sz, cl_sz)
                    for i in range(0, len(rawdir), 32):
                        e = rawdir[i:i+32]
                        if e[0] == 0: cl = 0x0FFFFFF8; break
                        if e[0:11] == b'SCR     BIN':
                            c = (struct.unpack('<H', e[20:22])[0] << 16) | struct.unpack('<H', e[26:28])[0]
                            sz = struct.unpack('<I', e[28:32])[0]
                            scr = rd(data_off + (c - 2) * cl_sz, min(sz, 4000))
                            out.write(f'\n=== EXACT C:\\SCR.BIN (cluster={c} size={sz}) ===\n')
                            for r in range(25):
                                row = ''.join(chr(scr[r*160 + col*2]) if 32 <= scr[r*160 + col*2] < 127 else ' ' for col in range(80) if r*160+col*2 < len(scr)).rstrip()
                                if row: out.write(f'{r:02d}: {row}\n')
                            cl = 0x0FFFFFF8; break
                    if cl < 0x0FFFFFF8: cl = struct.unpack('<I', rd(fat_off + cl * 4, 4))[0] & 0x0FFFFFFF
            except Exception as ex:
                out.write(f'SCR.BIN extract err: {ex}\n')
            out.write(f"dirty_pages={len(dirty)} stats={stats}\n")
            for p in sorted(dirty.keys()):
                raw = bytes(dirty[p])
                # extract printable ASCII runs >= 12 chars
                runs = re.findall(rb'[\x20-\x7e\r\n\t]{12,}', raw)
                if runs:
                    text = b'\n---\n'.join(runs).decode('ascii', 'replace')
                    if any(k in text.lower() for k in ['frame', 'fps', 'error', 'quake', 'demo', 'voodoo', 'glide', 'dpmi', 'sig', 'except', 'hunk', 'zone', 'cache', 'mem', 'sound', 'console', 'exit', 'quit', 'bad', 'fault', 'c:\\', 'shut', 'abort', 'stack', 'timedemo', 'seconds', 'td']):
                        out.write(f"\n=== PAGE {p} (off 0x{p*PS:x}) ===\n{text}\n")
    except Exception as e:
        print("dump_cow err:", e, flush=True)
    os._exit(0)

signal.signal(signal.SIGTERM, dump_cow)
signal.signal(signal.SIGINT, dump_cow)

if len(sys.argv) >= 7:
    _pairs = sys.argv[5:]
    if len(_pairs) % 2:
        raise SystemExit('preload args must be offset file pairs')
    for _i in range(0, len(_pairs), 2):
      _poff = int(_pairs[_i], 0)
      _pdata = open(_pairs[_i+1], 'rb').read()
      _p0 = _poff // PS; _p1 = (_poff + len(_pdata) - 1) // PS
      for _p in range(_p0, _p1 + 1):
        f.seek(_p * PS); _b = f.read(PS)
        if len(_b) < PS: _b += b'\0' * (PS - len(_b))
        dirty[_p] = bytearray(_b)
        _base = _p * PS
        _s = max(_poff, _base); _e = min(_poff + len(_pdata), _base + PS)
        dirty[_p][_s - _base:_e - _base] = _pdata[_s - _poff:_e - _poff]
    print(f"nbd_server_dump: preloaded in-RAM COW patch {len(_pdata)}B at 0x{_poff:x}", flush=True)

def rd(off, ln):
    f.seek(off); data = bytearray(f.read(ln))
    if len(data) < ln: data += b'\0' * (ln - len(data))
    p0 = off // PS; p1 = (off + ln - 1) // PS if ln else p0
    for p in range(p0, p1 + 1):
        if p in dirty:
            base = p * PS
            s = max(off, base); e = min(off + ln, base + PS)
            data[s - off:e - off] = dirty[p][s - base:e - base]
    return bytes(data)

def wr(off, payload):
    ln = len(payload)
    p0 = off // PS; p1 = (off + ln - 1) // PS if ln else p0
    for p in range(p0, p1 + 1):
        if p not in dirty:
            f.seek(p * PS); b = f.read(PS)
            if len(b) < PS: b += b'\0' * (PS - len(b))
            dirty[p] = bytearray(b)
        base = p * PS
        s = max(off, base); e = min(off + ln, base + PS)
        dirty[p][s - base:e - base] = payload[s - off:e - off]

def recvn(c, n):
    buf = b''
    while len(buf) < n:
        d = c.recv(n - len(buf))
        if not d: return None
        buf += d
    return buf

def handle(c, addr):
    print('client', addr, flush=True)
    try:
        c.sendall(struct.pack('>QQQ', 0x4e42444d41474943, 0x00420281861253, size) + struct.pack('>I', 1) + b'\0'*124)
        while True:
            hdr = recvn(c, 28)
            if hdr is None: return
            magic, cmd, h, off, ln = struct.unpack('>IIQQI', hdr)
            if magic != 0x25609513: print('bad magic', hex(magic), flush=True); return
            t = cmd & 0xffff
            if t == 2:
                print('disconnect stats', stats, 'dirty_pages', len(dirty), flush=True); return
            if ln > 64 * 1024 * 1024 or off + ln > size + PS:
                if t == 1: recvn(c, ln)
                c.sendall(struct.pack('>IIQ', 0x67446698, 22, h)); continue
            if t == 0:
                with lock:
                    d = rd(off, ln); stats['r'] += 1; stats['rb'] += ln
                c.sendall(struct.pack('>IIQ', 0x67446698, 0, h) + d)
            elif t == 1:
                payload = recvn(c, ln)
                if payload is None: return
                with lock:
                    wr(off, payload); stats['w'] += 1; stats['wb'] += ln
                c.sendall(struct.pack('>IIQ', 0x67446698, 0, h))
            else:
                c.sendall(struct.pack('>IIQ', 0x67446698, 0, h))
    finally:
        c.close()

s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind((bind, port))
s.listen(4)
print(f'nbd_server_dump listening {bind}:{port} size={size}', flush=True)
while True:
    c, addr = s.accept()
    threading.Thread(target=handle, args=(c, addr), daemon=True).start()
