#!/usr/bin/env python3
"""
cd_server.py - Read-only TCP CD-ROM & CD-DA Redbook image server for z86-run IDE1 ATAPI (--cd-server).

Serves .cue/.bin/.img/.iso CD images from a root directory (e.g. /data/misterplex/z486-vhd/cd/)
without modifying any files. Supports:
  - Dynamic mounting from guest IMGSET.EXE (ATA cmd 0xFA), including automatic .chd -> .cue/.iso/.img fallback
  - Full CUE sheet parsing (single-file & multi-file, MODE1/2048, MODE1/2352, MODE2/2352, AUDIO,
    PREGAP virtual silence, INDEX 00/01, FLAGS PRE/DCP/4CH)
  - Raw .iso / .bin / .img auto-detection (2048 vs 2352 byte sectors)
  - Cooked 2048-byte sector reads (ATAPI READ(10)/READ(12)) and raw 2352-byte sector reads (ATAPI READ CD 0xBE)
  - Dedicated CD-DA Redbook audio sector streaming (OP_READ_AUDIO) with contiguous os.pread(),
    automatic muting of non-audio/PREGAP sectors, and mount_gen coherency checks
  - Complete TOC & extended TOC metadata for XCDROM.SYS / SHSUCDX / MSCDEX audio & data tracks

Binary TCP protocol (little-endian):
  Request:  struct('<4sIII', b'ZCD1', op, arg0, arg1) [+ payload for OP_MOUNT]
  Response: struct('<4sIIII', b'ZCD1', status, total_sectors, count, payload_len) [+ payload]
    op=1 OP_MOUNT:      arg0=path_len; payload=UTF-8/ASCII path -> returns TOC entries (count * 8B: <BBHI)
    op=2 OP_READ2048:   arg0=lba, arg1=n_sectors -> returns n_sectors * 2048 bytes
    op=3 OP_READ2352:   arg0=lba, arg1=n_sectors -> returns n_sectors * 2352 bytes
    op=4 OP_EJECT:      unmounts current disc
    op=5 OP_INFO:       returns current disc total_sectors + TOC entries (count * 8B: <BBHI)
    op=6 OP_READ_AUDIO: arg0=lba, arg1=(expected_gen<<16)|n_sectors (n<=75) ->
                        returns n_sectors * 2352 bytes of 44.1kHz 16-bit LE stereo PCM
                        (status=3 if expected_gen!=0 and disc generation changed; non-AUDIO/PREGAP muted to 0)
    op=7 OP_INFO_EX:    returns current disc total_sectors + mount_gen (4B) + extended TOC (count * 16B: <BBHIII)
"""
import argparse
import os
import re
import socket
import struct
import sys
import threading

MAGIC = b"ZCD1"
OP_MOUNT = 1
OP_READ2048 = 2
OP_READ2352 = 3
OP_EJECT = 4
OP_INFO = 5
OP_READ_AUDIO = 6
OP_INFO_EX = 7

STATUS_OK = 0
STATUS_BAD_OP = 1
STATUS_NO_DISC = 2
STATUS_STALE_GEN = 3

MODE_AUDIO = 0
MODE_1_2048 = 1
MODE_1_2352 = 2
MODE_2_2352 = 3

MAX_DATA_SECTORS = 64
MAX_AUDIO_SECTORS = 75  # 1.0 second of CD-DA (176,400 bytes)

SYNC_HDR = b"\x00\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\x00"
ZERO_2048 = b"\x00" * 2048
ZERO_2352 = b"\x00" * 2352


def msf_to_lba(m: int, s: int, f: int) -> int:
    return (m * 60 + s) * 75 + f


def lba_to_msf_bcd(lba: int) -> bytes:
    lba += 150
    m = lba // (60 * 75)
    rem = lba % (60 * 75)
    s = rem // 75
    f = rem % 75
    return bytes([((m // 10) << 4) | (m % 10),
                  ((s // 10) << 4) | (s % 10),
                  ((f // 10) << 4) | (f % 10)])


def pread_exact(fd: int, length: int, offset: int) -> bytes:
    if length <= 0:
        return b""
    chunks = []
    rem = length
    pos = offset
    while rem > 0:
        data = os.pread(fd, rem, pos)
        if not data:
            chunks.append(b"\x00" * rem)
            break
        chunks.append(data)
        got = len(data)
        rem -= got
        pos += got
    return chunks[0] if len(chunks) == 1 else b"".join(chunks)


def resolve_ci(root: str, rel_parts: list[str]) -> str | None:
    cur = root
    for part in rel_parts:
        if not part or part == ".":
            continue
        if part == "..":
            return None
        cand = os.path.join(cur, part)
        if os.path.exists(cand):
            cur = cand
            continue
        try:
            entries = os.listdir(cur)
        except OSError:
            return None
        low = part.lower()
        found = None
        for e in entries:
            if e.lower() == low:
                found = e
                break
        if found is None:
            return None
        cur = os.path.join(cur, found)
    return cur


def resolve_cd_path(cd_root: str, req_path: str) -> str | None:
    p = req_path.strip().strip('"').strip("'").replace("\\", "/")
    while p.startswith("/"):
        p = p[1:]
    low = p.lower()
    if low.startswith("cd/"):
        p = p[3:]
    elif low == "cd":
        return None
    parts = [x for x in p.split("/") if x]
    if not parts or any(x == ".." for x in parts):
        return None

    exact = resolve_ci(cd_root, parts)
    if exact and os.path.isfile(exact):
        return exact

    # Automatic .chd -> .cue / .iso / .img / .bin fallback (matches MiSTer IMGTRY.BAT behavior)
    stem, ext = os.path.splitext(parts[-1])
    if ext.lower() == ".chd":
        for alt_ext in (".cue", ".iso", ".img", ".bin"):
            alt = resolve_ci(cd_root, parts[:-1] + [stem + alt_ext])
            if alt and os.path.isfile(alt):
                return alt
    return None


class Track:
    def __init__(self, track_no: int, mode: int, sec_size: int, data_off: int,
                 file_path: str, file_offset: int, start_lba: int, length: int = 0,
                 idx0_lba: int | None = None, pregap: int = 0, flags_ctrl: int = 0):
        self.track_no = track_no
        self.mode = mode
        self.sec_size = sec_size
        self.data_off = data_off
        self.file_path = file_path
        self.file_offset = file_offset  # byte offset in file_path corresponding to start_lba (INDEX 01)
        self.start_lba = start_lba      # logical disc LBA of INDEX 01
        self.idx0_lba = start_lba if idx0_lba is None else idx0_lba
        self.pregap = pregap            # virtual PREGAP silence sectors before start_lba (not stored in file)
        self.length = length            # sectors stored in backing file from start_lba onward
        self.flags_ctrl = flags_ctrl    # low nibble control bits from CUE FLAGS (PRE=1, DCP=2, 4CH=8)

    @property
    def ctrl_adr(self) -> int:
        # ADR=1 (current position), CTRL: bit2=data (4), plus audio flags (PRE/DCP/4CH)
        if self.mode != MODE_AUDIO:
            return 0x14
        return 0x10 | (self.flags_ctrl & 0x0B)


class CDImage:
    def __init__(self, source_path: str):
        self.source_path = source_path
        self.tracks: list[Track] = []
        self.total_sectors: int = 0
        self.fds: dict[str, int] = {}
        self._refcount = 1
        self._ref_lock = threading.Lock()
        self._closed = False
        try:
            self._load(source_path)
        except Exception:
            self._close_fds()
            raise

    def acquire(self) -> bool:
        with self._ref_lock:
            if self._closed:
                return False
            self._refcount += 1
            return True

    def release(self):
        close_now = False
        with self._ref_lock:
            self._refcount -= 1
            if self._refcount <= 0 and not self._closed:
                self._closed = True
                close_now = True
        if close_now:
            self._close_fds()

    def close(self):
        self.release()

    def _close_fds(self):
        for fd in self.fds.values():
            try:
                os.close(fd)
            except OSError:
                pass
        self.fds.clear()

    def _open_fd(self, path: str) -> int:
        if path not in self.fds:
            self.fds[path] = os.open(path, os.O_RDONLY)
        return self.fds[path]

    def _load(self, path: str):
        ext = os.path.splitext(path)[1].lower()
        if ext == ".cue":
            self._load_cue(path)
        else:
            self._load_raw(path)

    def _load_raw(self, path: str):
        fsize = os.path.getsize(path)
        fd = self._open_fd(path)
        head = pread_exact(fd, 32, 0)
        sec_size = 2048
        data_off = 0
        mode = MODE_1_2048
        if len(head) >= 16 and head[:12] == SYNC_HDR:
            sec_size = 2352
            if head[15] == 2:
                mode = MODE_2_2352
                data_off = 24
            else:
                mode = MODE_1_2352
                data_off = 16
        elif fsize % 2352 == 0 and fsize % 2048 != 0:
            sec_size = 2352
            mode = MODE_1_2352
            data_off = 16
        n_sec = fsize // sec_size
        self.tracks = [Track(1, mode, sec_size, data_off, path, 0, 0, n_sec, idx0_lba=0, pregap=0)]
        self.total_sectors = n_sec

    def _load_cue(self, cue_path: str):
        cue_dir = os.path.dirname(os.path.abspath(cue_path))
        with open(cue_path, "r", encoding="latin-1", errors="replace") as f:
            lines = f.readlines()

        # First pass: collect file -> tracks
        file_entries = []  # list of (bin_path, file_size, file_type, list of track dicts)
        cur_file = None
        cur_tracks = None
        cur_tr = None

        file_re = re.compile(r'^\s*FILE\s+(?:"([^"]+)"|(\S+))\s+(\S+)', re.I)
        track_re = re.compile(r'^\s*TRACK\s+(\d+)\s+(\S+)', re.I)
        index_re = re.compile(r'^\s*INDEX\s+(\d+)\s+(\d+):(\d+):(\d+)', re.I)
        pregap_re = re.compile(r'^\s*PREGAP\s+(\d+):(\d+):(\d+)', re.I)
        flags_re = re.compile(r'^\s*FLAGS\s+(.+)$', re.I)

        for raw in lines:
            line = raw.strip()
            if not line or line.upper().startswith("REM"):
                continue
            m = file_re.match(line)
            if m:
                fname = m.group(1) or m.group(2)
                ftype = m.group(3).upper()
                bname = os.path.basename(fname.replace("\\", "/"))
                bin_path = resolve_ci(cue_dir, [bname])
                if not bin_path or not os.path.isfile(bin_path):
                    raise FileNotFoundError(f"CUE backing file not found: {fname} in {cue_dir}")
                cur_file = bin_path
                cur_tracks = []
                file_entries.append((cur_file, os.path.getsize(cur_file), ftype, cur_tracks))
                cur_tr = None
                continue
            m = track_re.match(line)
            if m and cur_tracks is not None:
                tno = int(m.group(1))
                tmode_s = m.group(2).upper()
                if tmode_s == "MODE1/2048":
                    mode, sec_size, data_off = MODE_1_2048, 2048, 0
                elif tmode_s == "MODE1/2352":
                    mode, sec_size, data_off = MODE_1_2352, 2352, 16
                elif tmode_s in ("MODE2/2352", "MODE2/2336"):
                    mode, sec_size, data_off = MODE_2_2352, 2352 if "2352" in tmode_s else 2336, 24 if "2352" in tmode_s else 8
                elif tmode_s == "AUDIO":
                    mode, sec_size, data_off = MODE_AUDIO, 2352, 0
                else:
                    mode, sec_size, data_off = MODE_1_2352, 2352, 16
                cur_tr = {
                    "no": tno, "mode": mode, "sec_size": sec_size, "data_off": data_off,
                    "idx0": None, "idx1": 0, "pregap": 0, "flags_ctrl": 0
                }
                cur_tracks.append(cur_tr)
                continue
            m = flags_re.match(line)
            if m and cur_tr is not None:
                for tok in m.group(1).upper().split():
                    if tok == "PRE":
                        cur_tr["flags_ctrl"] |= 0x01
                    elif tok == "DCP":
                        cur_tr["flags_ctrl"] |= 0x02
                    elif tok == "4CH":
                        cur_tr["flags_ctrl"] |= 0x08
                continue
            m = pregap_re.match(line)
            if m and cur_tr is not None:
                cur_tr["pregap"] = msf_to_lba(int(m.group(1)), int(m.group(2)), int(m.group(3)))
                continue
            m = index_re.match(line)
            if m and cur_tr is not None:
                ino = int(m.group(1))
                pos = msf_to_lba(int(m.group(2)), int(m.group(3)), int(m.group(4)))
                if ino == 0:
                    cur_tr["idx0"] = pos
                elif ino == 1:
                    cur_tr["idx1"] = pos
                continue

        if not file_entries:
            raise ValueError(f"Empty or invalid CUE sheet: {cue_path}")

        disc_lba = 0
        all_tracks: list[Track] = []
        for bin_path, fsize, ftype, tlist in file_entries:
            fd = self._open_fd(bin_path)
            base_byte_off = 0
            if ftype == "WAVE":
                # Skip RIFF/WAVE header to 'data' chunk payload
                hdr = pread_exact(fd, 64, 0)
                if len(hdr) >= 44 and hdr[:4] == b"RIFF" and hdr[8:12] == b"WAVE":
                    p = 12
                    while p + 8 <= len(hdr):
                        cid = hdr[p:p + 4]
                        csz = struct.unpack_from("<I", hdr, p + 4)[0]
                        if cid == b"data":
                            base_byte_off = p + 8
                            break
                        p += 8 + csz + (csz & 1)

            file_lba_base = disc_lba
            file_pregap_sum = 0
            file_byte_pos = base_byte_off
            prev_idx_lba = 0
            for i, td in enumerate(tlist):
                sec_size = td["sec_size"]
                file_pregap_sum += td["pregap"]
                if i == 0:
                    start_lba = file_lba_base + file_pregap_sum + td["idx1"]
                    file_off = base_byte_off + td["idx1"] * sec_size
                    prev_idx_lba = td["idx1"]
                    file_byte_pos = file_off
                else:
                    prev_tr = tlist[i - 1]
                    delta_sectors = td["idx1"] - prev_idx_lba
                    if delta_sectors < 0:
                        delta_sectors = 0
                    file_byte_pos += delta_sectors * prev_tr["sec_size"]
                    start_lba = file_lba_base + file_pregap_sum + td["idx1"]
                    file_off = file_byte_pos
                    prev_idx_lba = td["idx1"]

                if td["pregap"] > 0:
                    # Virtual pregap silence immediately precedes INDEX 01
                    idx0_lba = start_lba - td["pregap"]
                elif td["idx0"] is not None:
                    # Stored INDEX 00 pregap inside backing file
                    idx0_lba = file_lba_base + file_pregap_sum + td["idx0"]
                else:
                    idx0_lba = start_lba

                tr = Track(td["no"], td["mode"], sec_size, td["data_off"],
                           bin_path, file_off, start_lba, 0,
                           idx0_lba=idx0_lba, pregap=td["pregap"],
                           flags_ctrl=td["flags_ctrl"])
                all_tracks.append(tr)

            # Determine exact backing-file sector lengths for tracks in this file.
            # Subtract next track's virtual PREGAP so track[i] never extends over
            # virtual silence sectors that are not stored in the backing file.
            if tlist:
                last_td = tlist[-1]
                rem_bytes = max(0, fsize - file_byte_pos)
                last_len = rem_bytes // last_td["sec_size"]
                base_idx = len(all_tracks) - len(tlist)
                for i in range(len(tlist) - 1):
                    cur_t = all_tracks[base_idx + i]
                    nxt_t = all_tracks[base_idx + i + 1]
                    span = nxt_t.start_lba - cur_t.start_lba - nxt_t.pregap
                    cur_t.length = max(0, span)
                all_tracks[-1].length = last_len
                disc_lba = all_tracks[-1].start_lba + last_len

        self.tracks = all_tracks
        self.total_sectors = disc_lba

    def _find_track(self, lba: int) -> Track | None:
        chosen = None
        for tr in self.tracks:
            if tr.start_lba <= lba:
                chosen = tr
            else:
                break
        if chosen and lba < chosen.start_lba + chosen.length:
            return chosen
        return None

    def read_sector_2048(self, lba: int) -> bytes:
        tr = self._find_track(lba)
        if not tr or tr.mode == MODE_AUDIO:
            return ZERO_2048
        fd = self.fds[tr.file_path]
        off = tr.file_offset + (lba - tr.start_lba) * tr.sec_size + tr.data_off
        return pread_exact(fd, 2048, off)

    def read_sector_2352(self, lba: int) -> bytes:
        tr = self._find_track(lba)
        if not tr:
            return ZERO_2352
        fd = self.fds[tr.file_path]
        if tr.sec_size == 2352:
            off = tr.file_offset + (lba - tr.start_lba) * 2352
            return pread_exact(fd, 2352, off)
        # Synthesize Mode 1/2352 from 2048-byte ISO
        user = self.read_sector_2048(lba)
        return SYNC_HDR + lba_to_msf_bcd(lba) + b"\x01" + user + (b"\x00" * 288)

    def read_audio_sectors(self, lba: int, count: int) -> bytes:
        """Read `count` consecutive 2352-byte CD-DA PCM sectors starting at `lba`.

        Non-AUDIO tracks, virtual PREGAP silence zones, and out-of-range sectors
        return pure zero PCM so Mode-1/Mode-2 data bytes are never played as noise.
        Contiguous runs within an AUDIO track are fetched in a single os.pread().
        """
        if count <= 0:
            return b""
        out = bytearray()
        cur = lba
        rem = count
        while rem > 0:
            tr = self._find_track(cur)
            if tr is None or tr.mode != MODE_AUDIO:
                out.extend(ZERO_2352)
                cur += 1
                rem -= 1
                continue
            avail = (tr.start_lba + tr.length) - cur
            run = min(rem, avail)
            fd = self.fds[tr.file_path]
            off = tr.file_offset + (cur - tr.start_lba) * 2352
            out.extend(pread_exact(fd, run * 2352, off))
            cur += run
            rem -= run
        return bytes(out)

    def toc_bytes(self) -> bytes:
        out = bytearray()
        for tr in self.tracks:
            out += struct.pack("<BBHI", tr.track_no, tr.ctrl_adr, tr.mode, tr.start_lba)
        return bytes(out)

    def toc_ex_bytes(self, mount_gen: int) -> bytes:
        out = bytearray(struct.pack("<I", mount_gen))
        for tr in self.tracks:
            out += struct.pack("<BBHIII", tr.track_no, tr.ctrl_adr, tr.mode,
                               tr.start_lba, tr.idx0_lba, tr.length)
        return bytes(out)


def recvn(sock: socket.socket, n: int) -> bytes | None:
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            return None
        buf.extend(chunk)
    return bytes(buf)


class CDServerState:
    def __init__(self, cd_root: str, initial_cd: str | None = None, verbose: bool = False):
        self.cd_root = os.path.abspath(cd_root)
        self.verbose = verbose
        self.lock = threading.Lock()
        self.image: CDImage | None = None
        self.mount_gen: int = 0
        if initial_cd:
            ok, msg = self.mount(initial_cd)
            if not ok:
                print(f"cd_server: initial mount failed ({initial_cd}): {msg}", file=sys.stderr, flush=True)

    def get_image(self) -> tuple[CDImage | None, int]:
        with self.lock:
            img = self.image
            gen = self.mount_gen
            if img is not None and img.acquire():
                return img, gen
            return None, gen

    def mount(self, req_path: str) -> tuple[bool, str]:
        if os.path.isfile(req_path):
            resolved = req_path
        else:
            resolved = resolve_cd_path(self.cd_root, req_path)
        if not resolved:
            old = None
            with self.lock:
                old = self.image
                self.image = None
                self.mount_gen = (self.mount_gen + 1) & 0xFFFF
                if self.mount_gen == 0:
                    self.mount_gen = 1
            if old is not None:
                old.release()
            return False, f"not found: {req_path}"
        try:
            img = CDImage(resolved)
        except Exception as exc:
            return False, str(exc)
        with self.lock:
            old = self.image
            self.image = img
            self.mount_gen = (self.mount_gen + 1) & 0xFFFF
            if self.mount_gen == 0:
                self.mount_gen = 1
            gen = self.mount_gen
        if old is not None:
            old.release()
        n_audio = sum(1 for t in img.tracks if t.mode == MODE_AUDIO)
        print(f"cd_server: mounted '{req_path}' -> {resolved} "
              f"(sectors={img.total_sectors}, tracks={len(img.tracks)}, audio={n_audio}, gen={gen})",
              flush=True)
        return True, resolved

    def eject(self):
        with self.lock:
            old = self.image
            self.image = None
            self.mount_gen = (self.mount_gen + 1) & 0xFFFF
            if self.mount_gen == 0:
                self.mount_gen = 1
        if old is not None:
            old.release()
        print("cd_server: ejected", flush=True)


def handle_client(conn: socket.socket, addr, state: CDServerState):
    print(f"cd_server: client connected {addr}", flush=True)
    try:
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    except OSError:
        pass
    try:
        while True:
            hdr = recvn(conn, 16)
            if hdr is None:
                return
            magic, op, arg0, arg1 = struct.unpack("<4sIII", hdr)
            if magic != MAGIC:
                print(f"cd_server: bad magic {magic!r}", flush=True)
                return
            if op == OP_MOUNT:
                if arg0 > 4096:
                    return
                raw_path = recvn(conn, arg0) if arg0 else b""
                if raw_path is None:
                    return
                req_path = raw_path.split(b"\x00", 1)[0].decode("latin-1", "replace")
                ok, msg = state.mount(req_path)
                if ok:
                    img, _gen = state.get_image()
                    if img is not None:
                        try:
                            toc = img.toc_bytes()
                            resp = struct.pack("<4sIIII", MAGIC, STATUS_OK,
                                               img.total_sectors, len(img.tracks), len(toc)) + toc
                        finally:
                            img.release()
                    else:
                        resp = struct.pack("<4sIIII", MAGIC, STATUS_NO_DISC, 0, 0, 0)
                else:
                    print(f"cd_server: mount miss '{req_path}': {msg}", flush=True)
                    resp = struct.pack("<4sIIII", MAGIC, STATUS_NO_DISC, 0, 0, 0)
                conn.sendall(resp)
            elif op == OP_INFO:
                img, _gen = state.get_image()
                if img is not None:
                    try:
                        toc = img.toc_bytes()
                        resp = struct.pack("<4sIIII", MAGIC, STATUS_OK,
                                           img.total_sectors, len(img.tracks), len(toc)) + toc
                    finally:
                        img.release()
                else:
                    resp = struct.pack("<4sIIII", MAGIC, STATUS_NO_DISC, 0, 0, 0)
                conn.sendall(resp)
            elif op == OP_INFO_EX:
                img, gen = state.get_image()
                if img is not None:
                    try:
                        toc_ex = img.toc_ex_bytes(gen)
                        resp = struct.pack("<4sIIII", MAGIC, STATUS_OK,
                                           img.total_sectors, len(img.tracks), len(toc_ex)) + toc_ex
                    finally:
                        img.release()
                else:
                    resp = struct.pack("<4sIIII", MAGIC, STATUS_NO_DISC, 0, 0, 0)
                conn.sendall(resp)
            elif op == OP_EJECT:
                state.eject()
                conn.sendall(struct.pack("<4sIIII", MAGIC, STATUS_OK, 0, 0, 0))
            elif op in (OP_READ2048, OP_READ2352):
                lba = arg0
                count = min(arg1, MAX_DATA_SECTORS)
                img, _gen = state.get_image()
                if img is None:
                    conn.sendall(struct.pack("<4sIIII", MAGIC, STATUS_NO_DISC, 0, 0, 0))
                    continue
                try:
                    buf = bytearray()
                    for i in range(count):
                        if op == OP_READ2048:
                            buf.extend(img.read_sector_2048(lba + i))
                        else:
                            buf.extend(img.read_sector_2352(lba + i))
                    if state.verbose:
                        print(f"cd_server: read{'2048' if op == OP_READ2048 else '2352'} lba={lba} n={count}",
                              flush=True)
                    resp = struct.pack("<4sIIII", MAGIC, STATUS_OK, img.total_sectors, count, len(buf))
                finally:
                    img.release()
                conn.sendall(resp + buf)
            elif op == OP_READ_AUDIO:
                lba = arg0
                expect_gen = (arg1 >> 16) & 0xFFFF
                count = min(arg1 & 0xFFFF, MAX_AUDIO_SECTORS)
                img, gen = state.get_image()
                if img is None:
                    conn.sendall(struct.pack("<4sIIII", MAGIC, STATUS_NO_DISC, 0, 0, 0))
                    continue
                try:
                    if expect_gen != 0 and expect_gen != gen:
                        conn.sendall(struct.pack("<4sIIII", MAGIC, STATUS_STALE_GEN, img.total_sectors, 0, 0))
                        continue
                    pcm = img.read_audio_sectors(lba, count)
                    if state.verbose:
                        print(f"cd_server: read_audio lba={lba} n={count} gen={gen}", flush=True)
                    resp = struct.pack("<4sIIII", MAGIC, STATUS_OK, img.total_sectors, count, len(pcm))
                finally:
                    img.release()
                conn.sendall(resp + pcm)
            else:
                conn.sendall(struct.pack("<4sIIII", MAGIC, STATUS_BAD_OP, 0, 0, 0))
    except OSError:
        pass
    finally:
        conn.close()
        print(f"cd_server: client disconnected {addr}", flush=True)


def self_test(cd_root: str) -> int:
    ok_cnt = 0
    fail_cnt = 0
    audio_discs = 0
    for dirpath, _dirs, files in sorted(os.walk(cd_root)):
        for fn in sorted(files):
            ext = os.path.splitext(fn)[1].lower()
            if ext not in (".cue", ".iso"):
                continue
            full = os.path.join(dirpath, fn)
            rel = "/cd/" + os.path.relpath(full, cd_root).replace(os.sep, "/")
            try:
                img = CDImage(full)
                pvd = img.read_sector_2048(16)
                has_iso = (pvd[1:6] == b"CD001")
                vol = pvd[40:72].decode("ascii", "replace").strip() if has_iso else "(non-ISO9660)"
                # Verify .chd -> .cue/.iso auto-fallback
                chd_req = os.path.splitext(rel)[0] + ".chd"
                chd_res = resolve_cd_path(cd_root, chd_req)
                assert chd_res is not None, f"chd fallback failed for {chd_req}"
                # Verify Track 1 data is muted to zero by read_audio_sectors
                if img.tracks and img.tracks[0].mode != MODE_AUDIO:
                    muted = img.read_audio_sectors(16, 1)
                    assert muted == ZERO_2352, f"data sector 16 not muted in read_audio_sectors for {rel}"
                # Verify PREGAP virtual silence zones return pure zeros
                for tr in img.tracks:
                    if tr.pregap > 0:
                        pg = img.read_audio_sectors(tr.idx0_lba, min(4, tr.pregap))
                        assert pg == ZERO_2352 * min(4, tr.pregap), f"PREGAP not muted for {rel} T{tr.track_no}"
                # Verify audio tracks decode cleanly
                audio_tracks = [t for t in img.tracks if t.mode == MODE_AUDIO]
                nonzero_audio = 0
                if audio_tracks:
                    audio_discs += 1
                    t = audio_tracks[0]
                    probe = t.start_lba + min(300, max(0, t.length // 2))
                    pcm = img.read_audio_sectors(probe, min(4, max(1, t.length)))
                    assert len(pcm) == 2352 * min(4, max(1, t.length))
                    if any(b != 0 for b in pcm):
                        nonzero_audio = 1
                print(f"OK   {rel:40s} tracks={len(img.tracks):2d} (aud={len(audio_tracks):2d}) "
                      f"sectors={img.total_sectors:6d} iso={str(has_iso):5s} pcm={nonzero_audio} vol='{vol}'")
                img.close()
                ok_cnt += 1
            except Exception as exc:
                print(f"FAIL {rel:40s} err={exc}")
                fail_cnt += 1
    print(f"Self-test summary: {ok_cnt} OK ({audio_discs} with CD-DA audio tracks), {fail_cnt} FAILED")
    return 0 if fail_cnt == 0 else 1


def main():
    ap = argparse.ArgumentParser(description="Read-only ATAPI CD-ROM & CD-DA image server for z86-run")
    ap.add_argument("cd_root", help="Root directory containing CD images (e.g. /data/misterplex/z486-vhd/cd)")
    ap.add_argument("--port", type=int, default=10810, help="TCP listen port (default: 10810)")
    ap.add_argument("--bind", default="192.168.1.13", help="Bind IP address (default: 192.168.1.13)")
    ap.add_argument("--initial-cd", default=None, help="Optional initial CD path to pre-mount")
    ap.add_argument("--verbose", action="store_true", help="Log every sector read")
    ap.add_argument("--self-test", action="store_true", help="Parse and verify every CUE/ISO under cd_root and exit")
    args = ap.parse_args()

    if args.self_test:
        sys.exit(self_test(args.cd_root))

    state = CDServerState(args.cd_root, args.initial_cd, args.verbose)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.bind, args.port))
    srv.listen(8)
    print(f"cd_server listening on {args.bind}:{args.port} root={state.cd_root}", flush=True)
    while True:
        conn, addr = srv.accept()
        threading.Thread(target=handle_client, args=(conn, addr, state), daemon=True).start()


if __name__ == "__main__":
    main()
