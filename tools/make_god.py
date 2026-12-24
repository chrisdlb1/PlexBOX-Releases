"""Packs the app as a Games on Demand package (content type 7000), the form the stock dashboard lists as an app.

    python tools/make_god.py [--xex build/PlexBOX.xex]

Output: build/god/<TITLEID>/00007000/<NAME> and <NAME>.data/Data0000. The header starts from a real app's header
(god_header_template.bin: type, flags and layout copied; names, ids, sizes, hashes and picture replaced); the
signature is left empty. The data file is a GDF disc image cut in 4 KB blocks with SHA-1 hash tables:
 file = master table (4 KB) + groups of [level-0 table (4 KB) + up to 204 blocks]; master entry = SHA-1 of a level-0
 table, level-0 entry = SHA-1 of a block; the header's root hash = SHA-1 of the master table.
"""
import argparse, hashlib, pathlib, struct, sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import make_stfs

ROOT = pathlib.Path(__file__).resolve().parent.parent
SECTOR = 2048
IMAGE_START = 0x10000          # the data file begins at disc sector 32, where the volume descriptor is
BLOCK = 0x1000
PER_GROUP = 204


def table(entries, first_sector):
    """A GDF directory table: entries (name, sector, size, is_dir), sorted, chained through the right pointers."""
    entries = sorted(entries, key=lambda e: e[0].lower())
    out = bytearray()
    offsets = []
    for name, sector, size, is_dir in entries:
        offsets.append(len(out))
        raw = name.encode("ascii")
        e = struct.pack("<HHIIBB", 0, 0, sector, size, 0x10 if is_dir else 0x20, len(raw)) + raw
        e += b"\xff" * (-len(e) % 4)
        out += e
    for i in range(len(entries) - 1):
        struct.pack_into("<H", out, offsets[i] + 2, offsets[i + 1] // 4)
    return bytes(out)


def build_image(files):
    """files: [(path 'a/b', bytes)]. Returns the image from sector 32 on (volume descriptor first)."""
    dirs = sorted({p.split("/")[0] for p, _ in files if "/" in p})
    # sector plan: 32 descriptor, 33 root table, then each directory table, then the files in order
    sector = 33
    root_sector = sector
    plan_dirs = {}
    sector += 1
    for d in dirs:
        plan_dirs[d] = sector
        sector += 1
    placed = {}
    for path, content in files:
        placed[path] = sector
        sector += max(1, -(-len(content) // SECTOR)) if content else 0
    total_sectors = sector

    def entries_for(prefix):
        out = []
        for path, content in files:
            if prefix is None and "/" not in path:
                out.append((path, placed[path], len(content), False))
            elif prefix is not None and path.startswith(prefix + "/"):
                out.append((path[len(prefix) + 1:], placed[path], len(content), False))
        return out

    root_entries = entries_for(None)
    sub_tables = {}
    for d in dirs:
        sub_tables[d] = table(entries_for(d), plan_dirs[d])
        root_entries.append((d, plan_dirs[d], len(sub_tables[d]), True))
    root_table = table(root_entries, root_sector)
    for t in [root_table] + list(sub_tables.values()):
        if len(t) > SECTOR:
            sys.exit("a directory has too many files for one sector")

    img = bytearray((total_sectors - 32) * SECTOR)
    vd = bytearray(SECTOR)
    vd[0:20] = b"MICROSOFT*XBOX*MEDIA"
    struct.pack_into("<II", vd, 0x14, root_sector, len(root_table))
    struct.pack_into("<Q", vd, 0x1C, 0x01D051DA776B52E7)   # a file time
    vd[0x7EC:0x800] = b"MICROSOFT*XBOX*MEDIA"
    img[0:SECTOR] = vd

    def put(sector_no, data, pad=b"\xff"):
        o = (sector_no - 32) * SECTOR
        img[o:o + len(data)] = data
        if pad == b"\xff":
            n = -len(data) % SECTOR
            img[o + len(data):o + len(data) + n] = b"\xff" * n
    put(root_sector, root_table)
    for d in dirs:
        put(plan_dirs[d], sub_tables[d])
    for path, content in files:
        if content:
            put(placed[path], content, pad=b"")
    img += b"\0" * (-len(img) % BLOCK)
    return bytes(img)


def build_data(image):
    blocks = [image[i:i + BLOCK] for i in range(0, len(image), BLOCK)]
    groups = [blocks[i:i + PER_GROUP] for i in range(0, len(blocks), PER_GROUP)]
    if len(groups) > PER_GROUP:
        sys.exit("too large for one data file")
    body = []
    master = b""
    for g in groups:
        t = b"".join(hashlib.sha1(b).digest() for b in g).ljust(BLOCK, b"\0")
        master += hashlib.sha1(t).digest()
        body.append(t)
        body.extend(g)
    master = master.ljust(BLOCK, b"\0")
    return master + b"".join(body), hashlib.sha1(master).digest(), len(blocks)


def utf16(text, size):
    return text.encode("utf-16-be")[:size].ljust(size, b"\0")


def header(template, xex, title, root_hash, block_count, data_size, thumb):
    media_id, version, base_version, title_id, platform, exe_type, disc, discs = make_stfs.xex_info(xex)
    h = bytearray(template)
    h[0x004:0x22C] = b"\0" * (0x22C - 4)                        # no signature
    if not media_id:
        media_id = int.from_bytes(hashlib.sha1(title.encode()).digest()[:4], "big")
    struct.pack_into(">I", h, 0x354, media_id)
    struct.pack_into(">I", h, 0x360, title_id)
    vd = bytearray(h[0x379:0x379 + 0x24])
    vd[4:24] = root_hash
    vd[0x19:0x1C] = block_count.to_bytes(3, "big")
    h[0x379:0x379 + 0x24] = vd
    struct.pack_into(">I", h, 0x39D, 1)                         # one data file
    struct.pack_into(">Q", h, 0x3A1, data_size)
    for i in range(9):                                          # display name, every language
        h[0x411 + i * 0x100:0x411 + (i + 1) * 0x100] = utf16(title, 0x100)
        h[0xD11 + i * 0x100:0xD11 + (i + 1) * 0x100] = b"\0" * 0x100
    h[0x1611:0x1691] = b"\0" * 0x80
    h[0x1691:0x1711] = utf16(title, 0x80)
    struct.pack_into(">II", h, 0x1712, len(thumb), len(thumb))
    h[0x171A:0x971A] = (thumb + b"\0" * 0x4000)[:0x4000] + (thumb + b"\0" * 0x4000)[:0x4000]
    h[0x32C:0x340] = hashlib.sha1(bytes(h[0x344:make_stfs.FIRST_TABLE])).digest()
    return bytes(h), title_id


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--xex", default=str(ROOT / "build" / "PlexBOX.xex"))
    ap.add_argument("--out", default=str(ROOT / "build" / "god"))
    a = ap.parse_args()
    files = [("default.xex", pathlib.Path(a.xex).read_bytes()),
             ("cacert.pem", (ROOT / "assets" / "cacert.pem").read_bytes())]
    for f in sorted((ROOT / "assets" / "fonts").glob("*.fnt")):
        files.append(("fonts/" + f.name, f.read_bytes()))
    for f in sorted((ROOT / "assets" / "logo").glob("*.png")):
        files.append(("logo/" + f.name, f.read_bytes()))
    image = build_image(files)
    data, root_hash, blocks = build_data(image)
    template = (ROOT / "tools" / "god_header_template.bin").read_bytes()
    head, title_id = header(template, a.xex, "PlexBOX", root_hash, blocks, len(data), make_stfs.icon())
    # the old name stays as the seed: a new file name would list the app twice on the console
    name = hashlib.sha1(b"PlexBOX" + title_id.to_bytes(4, "big")).hexdigest().upper()[:34]
    out = pathlib.Path(a.out) / f"{title_id:08X}" / "00007000"
    out.mkdir(parents=True, exist_ok=True)
    (out / name).write_bytes(head)
    (out / (name + ".data")).mkdir(exist_ok=True)
    (out / (name + ".data") / "Data0000").write_bytes(data)
    print(f"{out / name}  title {title_id:08X}, {blocks} blocks, data {len(data)} bytes")


main()
