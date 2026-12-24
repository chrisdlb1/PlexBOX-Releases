#!/usr/bin/env python3
"""Prints and saves the log the app sends over the network (UDP 7371: 4-byte line number, then the line)."""
import pathlib, socket, struct, time

folder = pathlib.Path(__file__).resolve().parent.parent / "build"
folder.mkdir(exist_ok=True)
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("0.0.0.0", 7371))
print("listening on UDP 7371", flush=True)
with (folder / "net.log").open("a", encoding="utf-8") as out:
    while True:
        data, (address, _) = sock.recvfrom(2048)
        if len(data) < 4:
            continue
        number = struct.unpack(">I", data[:4])[0]
        line = f'{time.strftime("%H:%M:%S")} {address} #{number} {data[4:].decode("utf-8", "replace").rstrip()}'
        print(line, flush=True)
        out.write(line + "\n")
        out.flush()
