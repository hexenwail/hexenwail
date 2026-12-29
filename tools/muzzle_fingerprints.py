#!/usr/bin/env python3
"""cl_muzzle's retail mesh fingerprints (mz_meshes, engine/hexen2/cl_muzzle_math.h).

cl_muzzle.rs's muzzle points were read off the RETAIL view models.  A mod that
ships its own mesh under the same name (Storm over Thyrion's spllbook.mdl, a
different hand in a different place) must not get them, or your shots leave
from a point beside the gun.  cl_muzzle therefore draws from a muzzle only when
the loaded mesh matches one of these fingerprints: the .mdl header's triangle
and frame counts and its quantisation frame (scale, scale_origin), which any
edit to the geometry moves and a reskin does not.  The vertex count is left
out because Portals' RAPO copies count their verts differently from data1's
IDPO ones while the mesh is the same.

  python3 tools/muzzle_fingerprints.py                  structure only, no data
  python3 tools/muzzle_fingerprints.py --check ~/hexen2 the table against the paks
  python3 tools/muzzle_fingerprints.py --emit ~/hexen2  print the table's rows

Structure (CI, no game data): each weapon with tips has a fingerprint and
vice versa. --check also holds every row to the retail pak header it was
taken from, bit for bit, and fails on a weapon no
retail pak carries.  Standard library only.
"""
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
MUZZLE_RS = ROOT / "engine/rust/src/cl_muzzle.rs"
MATH_H = ROOT / "engine/hexen2/cl_muzzle_math.h"
PAKS = ("data1/pak0.pak", "data1/pak1.pak", "portals/pak3.pak")

MODEL = re.compile(r'b"models/(\w+)\.mdl"\s*=>')
POINT = re.compile(r'\[(-?[\d.]+),\s*(-?[\d.]+),\s*(-?[\d.]+)\],\s*//\s*(portals\s+)?(\w+\.hc)\s+(\w+)')
FLOAT = r"(-?[\d.]+(?:e-?\d+)?)f"
MESH = re.compile(r'\{"(models/\w+\.mdl)",\s*(\d+),\s*(\d+),\s*'
                  r"\{" + r",\s*".join([FLOAT] * 3) + r"\},\s*"
                  r"\{" + r",\s*".join([FLOAT] * 3) + r"\}\}")


def f32(x):
    """x rounded to the float the C literal compiles to."""
    return struct.unpack("<f", struct.pack("<f", float(x)))[0]


def table(text, start, rx):
    if start not in text:
        return []
    body = text[text.index(start):]
    body = body[:body.index("};")]
    return rx.findall(body)


def point_rows():
    model = None
    for n, line in enumerate(MUZZLE_RS.read_text().splitlines(), 1):
        if match := MODEL.search(line):
            model = match[1]
        if match := POINT.search(line):
            yield n, model, *match.groups()


def point_models():
    return {f"models/{model}.mdl" for _, model, *_ in point_rows()}


def mesh_rows():
    rows = []
    for m in table(MATH_H.read_text(), "mz_meshes[] =", MESH):
        rows.append((m[0], int(m[1]), int(m[2]),
                     tuple(f32(v) for v in m[3:6]), tuple(f32(v) for v in m[6:9])))
    return rows


def pak_headers(basedir):
    """[(pak, name, numtris, numframes, scale, scale_origin)] for every .mdl."""
    out = []
    for rel in PAKS:
        p = Path(basedir) / rel
        if not p.exists():
            continue
        d = p.read_bytes()
        ident, off, ln = struct.unpack("<4sii", d[:12])
        if ident != b"PACK":
            continue
        for i in range(ln // 64):
            name, o, size = struct.unpack("<56sii", d[off + 64 * i:off + 64 * (i + 1)])
            name = name.split(b"\0")[0].decode("latin-1").lower()
            if not name.endswith(".mdl") or d[o:o + 4] not in (b"IDPO", b"RAPO"):
                continue
            scale = struct.unpack("<3f", d[o + 8:o + 20])
            origin = struct.unpack("<3f", d[o + 20:o + 32])
            ntris, nframes = struct.unpack("<2i", d[o + 64:o + 72])
            out.append((rel, name, ntris, nframes, scale, origin))
    return out


def fmt(v):
    s = "%.9g" % v
    return (s if ("." in s or "e" in s) else s + ".0") + "f"


def main(argv):
    fail = []
    models, rows = point_models(), mesh_rows()
    if not models:
        fail.append("no weapon tips parsed from %s" % MUZZLE_RS)
    if not rows:
        fail.append("no mz_meshes rows parsed from %s" % MATH_H)
    named = {r[0] for r in rows}
    for m in sorted(models - named):
        fail.append("%s has muzzle points but no retail fingerprint" % m)
    for m in sorted(named - models):
        fail.append("%s has a fingerprint but no muzzle points" % m)

    if len(argv) == 3 and argv[1] in ("--check", "--emit"):
        hdrs = [h for h in pak_headers(argv[2]) if h[1] in models]
        if not hdrs:
            print("muzzle_fingerprints: no retail paks under %s" % argv[2], file=sys.stderr)
            return 2
        seen = []
        for _pak, name, ntris, nframes, scale, origin in hdrs:
            key = (name, ntris, nframes, scale, origin)
            if key not in seen:
                seen.append(key)
        if argv[1] == "--emit":
            for name, ntris, nframes, scale, origin in seen:
                print('\t{"%s",\t%d, %d, {%s}, {%s}},' % (
                    name, ntris, nframes, ", ".join(map(fmt, scale)), ", ".join(map(fmt, origin))))
            return 0
        for m in sorted(models - {k[0] for k in seen}):
            fail.append("%s: in no retail pak under %s" % (m, argv[2]))
        for k in seen:
            if k not in rows:
                fail.append("%s: retail header %r has no matching row" % (k[0], k[1:]))
        for r in rows:
            if r not in seen:
                fail.append("%s: row %r matches no retail header" % (r[0], r[1:]))
    elif len(argv) != 1:
        print(__doc__, file=sys.stderr)
        return 2

    for f in fail:
        print("muzzle_fingerprints: FAIL: " + f, file=sys.stderr)
    if not fail:
        print("muzzle_fingerprints: %d muzzle models, %d fingerprints, ok" % (len(models), len(rows)))
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
