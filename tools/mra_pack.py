#!/usr/bin/env python3
"""Build a flat 16-bit MiSTer MRA ROM image from an .mra XML and zip files, verifying CRC32s."""
import sys, os, zipfile, zlib, xml.etree.ElementTree as ET

def load_from_zips(zip_paths, name, expected_crc):
    for zp in zip_paths:
        if not os.path.exists(zp):
            continue
        with zipfile.ZipFile(zp, "r") as zf:
            for info in zf.infolist():
                if os.path.basename(info.filename).lower() == name.lower():
                    data = zf.read(info.filename)
                    crc = f"{zlib.crc32(data) & 0xffffffff:08x}"
                    if expected_crc and crc != expected_crc.lower():
                        print(f"  WARN: {name} CRC {crc} != expected {expected_crc.lower()} (ok for patched ROM)")
                    return data
    raise FileNotFoundError(f"ROM part {name} (crc={expected_crc}) not found in {zip_paths}")

def parse_part(elem, zip_paths):
    if "repeat" in elem.attrib:
        rep = int(elem.attrib["repeat"], 0)
        hex_bytes = bytes.fromhex((elem.text or "00").strip())
        return hex_bytes * rep
    if "name" in elem.attrib:
        data = load_from_zips(zip_paths, elem.attrib["name"], elem.attrib.get("crc"))
        offset = int(elem.attrib.get("offset", "0"), 0)
        length = int(elem.attrib.get("length", str(len(data) - offset)), 0)
        chunk = data[offset:offset+length]
        if len(chunk) < length:
            chunk += b"\x00" * (length - len(chunk))
        return chunk
    # Raw hex part
    text = (elem.text or "").strip()
    return bytes.fromhex(text) if text else b""

def parse_interleave(elem, zip_paths):
    out_bits = int(elem.attrib["output"], 0)
    out_bytes = out_bits // 8
    parts = []
    max_len = 0
    for child in elem:
        if child.tag != "part":
            continue
        data = parse_part(child, zip_paths)
        m = child.attrib["map"]
        # MiSTer MRA map: MSB-first string like "01" (lane 0 = low byte) or "10" (lane 1 = high byte)
        # In MRA spec, rightmost char is lowest output byte (offset 0).
        lanes = []
        for idx, ch in enumerate(reversed(m)):
            if ch != "0":
                lanes.append((idx, int(ch) - 1))
        parts.append((data, lanes, len(lanes)))
        max_len = max(max_len, len(data) // max(1, len(lanes)))
    out = bytearray(max_len * out_bytes)
    for data, lanes, stride in parts:
        for i in range(max_len):
            for out_lane, in_off in lanes:
                src_i = i * stride + in_off
                if src_i < len(data):
                    out[i * out_bytes + out_lane] = data[src_i]
    return bytes(out)

def main():
    if len(sys.argv) < 4:
        print("Usage: mra_pack.py <mra_file> <out_bin> <zip1> [zip2 ...]")
        sys.exit(1)
    mra_path, out_path = sys.argv[1], sys.argv[2]
    zip_paths = sys.argv[3:]
    tree = ET.parse(mra_path)
    root = tree.getroot()
    rom0 = None
    for rom in root.findall("rom"):
        if rom.attrib.get("index", "0") == "0":
            rom0 = rom
            break
    if rom0 is None:
        raise RuntimeError("No <rom index='0'> found")
    out = bytearray()
    for child in rom0:
        if child.tag == "part":
            out.extend(parse_part(child, zip_paths))
        elif child.tag == "interleave":
            out.extend(parse_interleave(child, zip_paths))
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(out)
    import hashlib
    md5 = hashlib.md5(out).hexdigest()
    cfg = out[0x00D6000:0x00D6030]
    print(f"Wrote {out_path}: {len(out)} bytes (0x{len(out):x}), MD5={md5}, cfg_magic={cfg[:2]!r}")

if __name__ == "__main__":
    main()
