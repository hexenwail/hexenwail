#!/usr/bin/env python3
"""Read and write the BSPX lumps of a Hexen II BSP (#1304 L4).

BSPX (FTEQW specs/bspx.txt) is a directory of named lumps after a BSP's own:
"BSPX", a uint32 count, then per lump a 24-byte zero-padded name and the
uint32 offset and length of its data, all from the start of the file, at the
first 4-aligned offset past every standard lump.

    bspx_tool.py list MAP.bsp
    bspx_tool.py add MAP.bsp OUT.bsp NAME=FILE [NAME=FILE ...]
    bspx_tool.py add-lit MAP.bsp MAP.lit OUT.bsp      # .lit -> RGBLIGHTING
    bspx_tool.py add-lux MAP.bsp MAP.lux OUT.bsp      # .lux -> LIGHTINGDIR
    bspx_tool.py strip-lighting MAP.bsp OUT.bsp       # drop the white lump,
                                                      # as light -novanilla does
    bspx_tool.py drop MAP.bsp OUT.bsp NAME [NAME ...]

A FILE of "-" in add means an empty lump.  Writing rebuilds the file: the
header, the standard lumps in their own order, each 4-aligned, then the BSPX
directory, then each BSPX lump, 4-aligned (the layout ericw-tools writes).
Nothing about the map changes but what was asked for.
"""
import struct
import sys

HEADER_LUMPS = 15
LUMP_LIGHTING = 8
NAMELEN = 24


class Bsp:
    def __init__(self, version, lumps, bspx):
        self.version = version   # int, as stored
        self.lumps = lumps       # HEADER_LUMPS bytes objects, in lump order
        self.bspx = bspx         # list of (name, bytes), in directory order

    @classmethod
    def parse(cls, data):
        if len(data) < 4 + 8 * HEADER_LUMPS:
            raise ValueError("too small to be a BSP")
        version = struct.unpack_from("<i", data, 0)[0]
        table = [struct.unpack_from("<ii", data, 4 + 8 * i) for i in range(HEADER_LUMPS)]
        end = 4 + 8 * HEADER_LUMPS
        lumps = []
        for ofs, ln in table:
            if ln <= 0:
                lumps.append(b"")
                continue
            if ofs < 0 or ofs + ln > len(data):
                raise ValueError("lump %d+%d runs past the file" % (ofs, ln))
            lumps.append(data[ofs:ofs + ln])
            end = max(end, ofs + ln)
        end = (end + 3) & ~3
        bspx = []
        if end + 8 <= len(data) and data[end:end + 4] == b"BSPX":
            n = struct.unpack_from("<I", data, end + 4)[0]
            if end + 8 + 32 * n > len(data):
                raise ValueError("BSPX directory runs past the file")
            for i in range(n):
                e = end + 8 + 32 * i
                name = data[e:e + NAMELEN].split(b"\0")[0].decode("latin-1")
                ofs, ln = struct.unpack_from("<II", data, e + NAMELEN)
                if ofs + ln > len(data):
                    raise ValueError("BSPX lump %s runs past the file" % name)
                bspx.append((name, data[ofs:ofs + ln]))
        return cls(version, lumps, bspx)

    def find(self, name):
        for n, d in self.bspx:
            if n == name:
                return d
        return None

    def set(self, name, payload):
        """Replace the first lump of that name, or append it."""
        for i, (n, _) in enumerate(self.bspx):
            if n == name:
                self.bspx[i] = (name, payload)
                return
        self.bspx.append((name, payload))

    def drop(self, name):
        self.bspx = [(n, d) for n, d in self.bspx if n != name]

    def write(self):
        out = bytearray(4 + 8 * HEADER_LUMPS)
        table = []
        for lump in self.lumps:
            while len(out) % 4:
                out.append(0)
            table.append((len(out) if lump else 0, len(lump)))
            out += lump
        struct.pack_into("<i", out, 0, self.version)
        for i, (ofs, ln) in enumerate(table):
            struct.pack_into("<ii", out, 4 + 8 * i, ofs, ln)
        if self.bspx:
            while len(out) % 4:
                out.append(0)
            dirofs = len(out)
            out += b"BSPX" + struct.pack("<I", len(self.bspx))
            out += bytes(32 * len(self.bspx))
            for i, (name, payload) in enumerate(self.bspx):
                if len(name.encode()) >= NAMELEN:
                    raise ValueError("BSPX lump name %r is too long" % name)
                while len(out) % 4:
                    out.append(0)
                e = dirofs + 8 + 32 * i
                out[e:e + NAMELEN] = name.encode().ljust(NAMELEN, b"\0")
                struct.pack_into("<II", out, e + NAMELEN, len(out) if payload else 0, len(payload))
                out += payload
        return bytes(out)


def sidecar_payload(path, magic=b"QLIT"):
    """A .lit or .lux without its 8-byte header (version 1 only)."""
    data = open(path, "rb").read()
    if len(data) < 8 or data[:4] != magic or struct.unpack_from("<i", data, 4)[0] != 1:
        raise ValueError("%s is not a version 1 %s file" % (path, magic.decode()))
    return data[8:]


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    cmd = argv[1]
    if cmd == "list":
        bsp = Bsp.parse(open(argv[2], "rb").read())
        print("version %d, LIGHTING %d bytes" % (bsp.version, len(bsp.lumps[LUMP_LIGHTING])))
        for name, payload in bsp.bspx:
            print("  %-24s %d" % (name, len(payload)))
        return
    bsp = Bsp.parse(open(argv[2], "rb").read())
    if cmd == "add":
        out = argv[3]
        for spec in argv[4:]:
            name, _, path = spec.partition("=")
            bsp.set(name, b"" if path == "-" else open(path, "rb").read())
    elif cmd == "add-lit":
        bsp.set("RGBLIGHTING", sidecar_payload(argv[3]))
        out = argv[4]
    elif cmd == "add-lux":
        # ericw-tools writes .lux with the .lit header (light.cc WriteLuxFile)
        bsp.set("LIGHTINGDIR", sidecar_payload(argv[3]))
        out = argv[4]
    elif cmd == "strip-lighting":
        bsp.lumps[LUMP_LIGHTING] = b""
        out = argv[3]
    elif cmd == "drop":
        out = argv[3]
        for name in argv[4:]:
            bsp.drop(name)
    else:
        sys.exit(__doc__)
    open(out, "wb").write(bsp.write())


if __name__ == "__main__":
    main(sys.argv)
