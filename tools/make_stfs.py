"""Packs the app into an STFS container for the stock dashboard's game list (a homebrew application package, as XeXMenu is).

    python tools/make_stfs.py [--magic LIVE|CON|PIRS] [--out build/stfs] [--xex build/PlexBOX.xex]

Writes <out>/<TITLEID>/00080000/<name> ready to copy to Hdd1:\\Content\\0000000000000000\\ (or let deploy_stfs.py put
it there). The package is not signed (the signature block is zeros): it is for a console that does not check it.
Format: Free60's STFS description. Read-only layout, one block per hash table.
"""
import argparse, hashlib, io, pathlib, struct, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
BLOCK = 0x1000
PER_TABLE = 0xAA          # data blocks under one level-0 hash table
PER_L1 = 0x70E4           # ... under one level-1 table
HEADER = 0xAD0E           # metadata version 2, as the homebrew apps on the console have
FIRST_TABLE = (HEADER + 0xFFF) & 0xF000   # 0xB000
CONTENT_TYPE = 0x00080000  # listed with the applications


def xex_info(path):
    """Execution info of a XEX2: media id, version, base version, title id, platform, type, disc."""
    d = pathlib.Path(path).read_bytes()
    if d[:4] != b"XEX2":
        sys.exit("not a XEX2 file")
    count = struct.unpack(">I", d[0x14:0x18])[0]
    for i in range(count):
        key, value = struct.unpack(">II", d[0x18 + i * 8:0x20 + i * 8])
        if key == 0x00040006:
            return struct.unpack(">IIII4B", d[value:value + 20])
    sys.exit("no execution info in the XEX")


def fat_time(t=None):
    t = time.localtime(t)
    return (((t.tm_year - 1980) << 9 | t.tm_mon << 5 | t.tm_mday) << 16) | (t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec // 2)


def phys(n):
    """Position (in blocks after the header) of data block n."""
    p = n + n // PER_TABLE + 1
    if n >= PER_TABLE:
        p += 1  # the level-1 table, after the first 0xAA blocks
    return p


def table_pos(k):
    return 0 if k == 0 else k * (PER_TABLE + 1) + 1


def u16(text, size):
    raw = text.encode("utf-16-be")
    return raw[:size].ljust(size, b"\0")


def entry(name, is_dir, blocks, start, parent, size):
    flags = len(name) | (0x80 if is_dir else 0x40)
    e = name.encode("ascii").ljust(0x28, b"\0")
    e += bytes([flags]) + blocks.to_bytes(3, "little") * 2 + start.to_bytes(3, "little")
    e += struct.pack(">HIII", parent, size, fat_time(), fat_time())
    assert len(e) == 0x40
    return e


def build(xex, files, title, magic, thumb, out_path):
    media_id, version, base_version, title_id, platform, exe_type, disc, discs = xex_info(xex)
    # the file table: directories first, then files; blocks: 0 = table, then each file in turn
    dirs = sorted({str(pathlib.PurePosixPath(n).parent) for n, _ in files if "/" in n})
    entries, index = [], {}
    for d in dirs:
        index[d] = len(entries)
        entries.append(("dir", d, 0, 0, 0xFFFF))
    data_blocks = [None]  # block 0 reserved for the file table
    for name, content in files:
        parent = index[str(pathlib.PurePosixPath(name).parent)] if "/" in name else 0xFFFF
        count = max(1, -(-len(content) // BLOCK)) if content else 0
        entries.append(("file", pathlib.PurePosixPath(name).name, len(data_blocks) if count else 0, count, parent, len(content)))
        for i in range(count):
            data_blocks.append(content[i * BLOCK:(i + 1) * BLOCK].ljust(BLOCK, b"\0"))
    rows = b""
    for e in entries:
        if e[0] == "dir":
            rows += entry(e[1], True, 0, 0, e[4], 0)
        else:
            rows += entry(e[1], False, e[3], e[2], e[4], e[5])
    table_blocks = -(-len(rows) // BLOCK)
    # the file table may need more than one block: shift the files after it
    if table_blocks > 1:
        sys.exit("more files than one file-table block holds")
    data_blocks[0] = rows.ljust(BLOCK, b"\0")
    n = len(data_blocks)

    # hash tables
    l0 = []
    for k in range(-(-n // PER_TABLE)):
        t = b""
        for j in range(PER_TABLE):
            b = k * PER_TABLE + j
            if b < n:
                nxt = 0xFFFFFF if b == n - 1 else b + 1
                t += hashlib.sha1(data_blocks[b]).digest() + bytes([0x80]) + nxt.to_bytes(3, "big")
            else:
                t += b"\0" * 24
        l0.append(t.ljust(BLOCK, b"\0"))
    if n > PER_L1:
        sys.exit("package too large for this writer")
    if len(l0) > 1:
        t = b"".join(hashlib.sha1(x).digest() + b"\0" * 4 for x in l0)
        l1 = t.ljust(BLOCK, b"\0")
        top = hashlib.sha1(l1).digest()
    else:
        l1 = None
        top = hashlib.sha1(l0[0]).digest()

    total = phys(n - 1) + 1
    body = [b"\0" * BLOCK] * total
    for k, t in enumerate(l0):
        body[table_pos(k)] = t
    if l1:
        body[PER_TABLE + 1] = l1
    for b, blk in enumerate(data_blocks):
        body[phys(b)] = blk

    h = bytearray(FIRST_TABLE)
    h[0:4] = magic.encode()
    h[0x22C:0x22C + 16] = b"\xff" * 8 + struct.pack(">II", 0, 0)   # licence: everyone
    struct.pack_into(">I", h, 0x340, HEADER)
    struct.pack_into(">I", h, 0x344, CONTENT_TYPE)
    struct.pack_into(">I", h, 0x348, 2)                            # metadata version
    struct.pack_into(">Q", h, 0x34C, total * BLOCK)
    struct.pack_into(">III", h, 0x354, media_id, version, base_version)
    struct.pack_into(">I", h, 0x360, title_id)
    h[0x364:0x368] = bytes([platform, exe_type, disc, discs])
    vd = bytearray(0x24)
    vd[0] = 0x24
    vd[2] = 1                                                      # read-only layout: one block per hash table
    vd[3:5] = (1).to_bytes(2, "little")                            # file table: 1 block, at block 0
    vd[5:8] = (0).to_bytes(3, "little")
    vd[8:28] = top
    struct.pack_into(">II", vd, 0x1C, n, 0)
    h[0x379:0x379 + 0x24] = vd
    h[0x411:0x411 + 0x100] = u16(title, 0x100)                     # display name, default language
    h[0xD11:0xD11 + 0x100] = u16(title, 0x100)                     # description
    h[0x1611:0x1611 + 0x80] = u16("PlexBOX", 0x80)          # publisher
    h[0x1691:0x1691 + 0x80] = u16(title, 0x80)                     # title name
    h[0x1711] = 0xC0                                               # transfer flags, as XeXMenu
    struct.pack_into(">II", h, 0x1712, len(thumb), len(thumb))
    h[0x171A:0x171A + len(thumb)] = thumb
    h[0x571A:0x571A + len(thumb)] = thumb
    h[0x32C:0x340] = hashlib.sha1(bytes(h[0x344:FIRST_TABLE])).digest()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(h) + b"".join(body))
    return title_id, n, total


def icon():
    data = (ROOT / "cover" / "tile_PlexBOX_64.png").read_bytes()   # made by cover/make_covers.py
    assert len(data) <= 0x4000
    return data


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--magic", default="LIVE", choices=["LIVE", "CON ", "PIRS", "CON"])
    ap.add_argument("--out", default=str(ROOT / "build" / "stfs"))
    ap.add_argument("--xex", default=str(ROOT / "build" / "PlexBOX.xex"))
    a = ap.parse_args()
    magic = "CON " if a.magic == "CON" else a.magic
    files = [("default.xex", pathlib.Path(a.xex).read_bytes()),
             ("cacert.pem", (ROOT / "assets" / "cacert.pem").read_bytes())]
    for f in sorted((ROOT / "assets" / "fonts").glob("*.fnt")):
        files.append(("fonts/" + f.name, f.read_bytes()))
    for f in sorted((ROOT / "assets" / "logo").glob("*.png")):
        files.append(("logo/" + f.name, f.read_bytes()))
    title_id = xex_info(a.xex)[3]
    out = pathlib.Path(a.out) / f"{title_id:08X}" / f"{CONTENT_TYPE:08X}" / f"{title_id:08X}{magic.strip()}"
    tid, n, total = build(a.xex, files, "PlexBOX", magic, icon(), out)
    print(f"{out}  title {tid:08X}, {n} blocks, {out.stat().st_size} bytes")


if __name__ == "__main__":
    main()
