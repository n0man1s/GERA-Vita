#!/usr/bin/env python3
"""List or extract EA .viv archives (BIGF and C0FB variants) from the user's own game files.

  viv.py list    <archive>
  viv.py extract <archive> <outdir>
"""
import os, struct, sys

def read_entries(b):
    magic = b[:4]
    if magic in (b"BIGF", b"BIG4"):
        # BIGF: u32 archive size (BE), u32 count (BE), u32 header size (BE),
        # then {u32 offset BE, u32 size BE, char name[]} per file.
        count = struct.unpack_from(">I", b, 8)[0]
        o = 16
        for _ in range(count):
            off, size = struct.unpack_from(">II", b, o)
            e = b.index(b"\0", o + 8)
            yield b[o + 8:e].decode("latin-1"), off, size
            o = e + 1
    elif b[:2] == b"\xC0\xFB":
        # C0FB: u16 header size (BE), u16 count (BE),
        # then {u24 offset BE, u24 size BE, char name[]} per file.
        count = struct.unpack_from(">H", b, 4)[0]
        o = 6
        for _ in range(count):
            off = int.from_bytes(b[o:o + 3], "big")
            size = int.from_bytes(b[o + 3:o + 6], "big")
            e = b.index(b"\0", o + 6)
            yield b[o + 6:e].decode("latin-1"), off, size
            o = e + 1
    else:
        raise ValueError(f"unknown archive magic {b[:4].hex()}")

def main():
    cmd, path = sys.argv[1], sys.argv[2]
    b = open(path, "rb").read()
    for name, off, size in read_entries(b):
        assert off + size <= len(b), f"{name} runs past end of file"
        if cmd == "list":
            print(f"{off:#10x} {size:10} {b[off:off+4].hex()}  {name}")
        elif cmd == "extract":
            dst = os.path.join(sys.argv[3], name.replace("\\", "/"))
            os.makedirs(os.path.dirname(dst) or ".", exist_ok=True)
            open(dst, "wb").write(b[off:off + size])

if __name__ == "__main__":
    main()
