#!/usr/bin/env python3
"""The XEX's title info (an XDBF file): the name and 64x64 icon dashboards read from the program itself.
    python tools/make_spa.py OUTFILE [VERSION]
"""
import pathlib, struct, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TITLE_ID, NAME, ENGLISH = 0x504C4258, b"PlexBOX", 1


def block(magic, body):
    return struct.pack(">4sII", magic, 1, len(body)) + body


def main(out, version="0.0.0"):
    major, minor, build = (int(n) for n in version.split("."))
    icon = (ROOT / "assets" / "icon.png").read_bytes()
    entries = [  # namespace, id, data
        (1, 0x58535443, block(b"XSTC", struct.pack(">I", ENGLISH))),                      # default language
        (1, 0x58544844, block(b"XTHD", struct.pack(">IIHHHH16x", TITLE_ID, 1, major, minor, build, 0))),  # a full title
        (2, 0x8000, icon),
        (3, ENGLISH, block(b"XSTR", struct.pack(">HHH", 1, 0x8000, len(NAME)) + NAME)),
    ]
    table, data = b"", b""
    for space, ident, body in entries:
        table += struct.pack(">HQII", space, ident, len(data), len(body))
        data += body
    head = struct.pack(">4sIIIII", b"XDBF", 0x10000, len(entries), len(entries), 1, 0)
    pathlib.Path(out).write_bytes(head + table + bytes(8) + data)


main(*sys.argv[1:])
