#!/usr/bin/env python3
"""A small, deterministic lighter that writes BSPX lighting lumps (#1304).

For test maps only: it lights a compiled Hexen II BSP29 with the point lights
of its entity lump (linear falloff, Lambert with half ambient-cosine, hard
shadows traced through hull 0), and writes what ericw-tools' light would put
in the same lumps.  It exists because the ericw-tools in nixpkgs (0.18.1) is
built without a ray-tracing backend and refuses to light, and because a lighter
whose every number can be recomputed makes a better fixture anyway.

    bspx_light.py IN.bsp OUT.bsp [options]

  --vanilla            write the LIGHTING lump and every face's lightofs at 16
                       texture units per luxel (always done unless --novanilla)
  --rgb                write RGBLIGHTING (as -bspxlit)
  --lux                write LIGHTINGDIR (as -bspxlux), the deluxemap
  --lmshift N          also light every face at 1 << N texture units per luxel
                       and write LMSHIFT, LMOFFSET and LMSTYLE (as -lmscale);
                       the scaled samples follow the vanilla ones in the same
                       arrays, as ericw-tools 0.18 lays them out
  --decoupled U        also light every face on its own axes at U world units
                       per luxel and write DECOUPLED_LM (as -world_units_per_luxel)
  --decoupled-vanilla  write DECOUPLED_LM describing the vanilla lightmaps
                       exactly (same offsets, same luxels): a map that must
                       render as the plain one does
  --novanilla          leave the LIGHTING lump empty (as -novanilla)
  --lit FILE / --luxfile FILE   also write the samples as .lit / .lux files

Luxel layout and lux encoding follow ericw-tools 0.18.1 (light/ltface.cc):
a luxel's texture-space position is (texmins + s) * scale, texmins =
floor(min / scale); a .lux texel is the light direction in the face's
(s axis, -t axis, normal) frame, each component stored as (x + 1) * 128.
"""
import argparse
import math
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bspx_tool  # noqa: E402

SOLID = -2


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def add(a, b):
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def scale(a, k):
    return (a[0] * k, a[1] * k, a[2] * k)


def length(a):
    return math.sqrt(dot(a, a))


def normalize(a):
    n = length(a)
    return scale(a, 1.0 / n) if n > 0 else (0.0, 0.0, 0.0)


def solve3(rows, rhs):
    """Cramer's rule for a 3x3 system."""
    (a, b, c), (d, e, f), (g, h, i) = rows
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    if abs(det) < 1e-12:
        return None
    x = (rhs[0] * (e * i - f * h) - b * (rhs[1] * i - f * rhs[2]) + c * (rhs[1] * h - e * rhs[2])) / det
    y = (a * (rhs[1] * i - f * rhs[2]) - rhs[0] * (d * i - f * g) + c * (d * rhs[2] - rhs[1] * g)) / det
    z = (a * (e * rhs[2] - rhs[1] * h) - b * (d * rhs[2] - rhs[1] * g) + rhs[0] * (d * h - e * g)) / det
    return (x, y, z)


class Map:
    def __init__(self, data):
        self.bsp = bspx_tool.Bsp.parse(data)
        if self.bsp.version != 29:
            raise SystemExit("bspx_light: BSP29 only")
        L = self.bsp.lumps

        def arr(i, fmt):
            s = struct.calcsize(fmt)
            return [struct.unpack_from(fmt, L[i], k * s) for k in range(len(L[i]) // s)]
        self.planes = arr(1, "<4fi")
        self.verts = arr(3, "<3f")
        self.nodes = arr(5, "<ihh6hHH")
        self.texinfo = arr(6, "<8fii")
        self.faces = arr(7, "<hhihh4Bi")
        self.leafs = arr(10, "<ii6hHH4B")
        self.edges = arr(12, "<HH")
        self.surfedges = [x[0] for x in arr(13, "<i")]
        self.models = arr(14, "<9f8iiii")
        self.lights = []
        for ent in L[0].decode("latin-1").split("{")[1:]:
            kv = dict(re.findall(r'"([^"]*)"\s+"([^"]*)"', ent))
            if not kv.get("classname", "").startswith("light"):
                continue
            o = tuple(float(x) for x in kv.get("origin", "0 0 0").split())
            c = tuple(float(x) for x in kv.get("_color", "255 255 255").split())
            if max(c) <= 1.0:
                c = tuple(x * 255 for x in c)
            self.lights.append((o, float(kv.get("light", "300")), tuple(x / 255.0 for x in c)))

    def contents(self, p, node=0):
        while node >= 0:
            pn, c0, c1 = self.nodes[node][:3]
            pl = self.planes[pn]
            node = c0 if dot(p, pl[:3]) - pl[3] >= 0 else c1
        return self.leafs[-1 - node][0]

    def blocked(self, p1, p2, node=0):
        """True when the segment p1-p2 crosses solid in hull 0."""
        if node < 0:
            return self.leafs[-1 - node][0] == SOLID
        pn, c0, c1 = self.nodes[node][:3]
        pl = self.planes[pn]
        d1 = dot(p1, pl[:3]) - pl[3]
        d2 = dot(p2, pl[:3]) - pl[3]
        if d1 >= 0 and d2 >= 0:
            return self.blocked(p1, p2, c0)
        if d1 < 0 and d2 < 0:
            return self.blocked(p1, p2, c1)
        f = d1 / (d1 - d2)
        mid = add(p1, scale(sub(p2, p1), f))
        near, far = (c0, c1) if d1 >= 0 else (c1, c0)
        return self.blocked(p1, mid, near) or self.blocked(mid, p2, far)

    def face_points(self, f):
        fe, ne = f[2], f[3]
        pts = []
        for k in range(ne):
            e = self.surfedges[fe + k]
            ed = self.edges[abs(e)]
            pts.append(self.verts[ed[1] if e < 0 else ed[0]])
        return pts

    def face_normal(self, f):
        pl = self.planes[f[0]]
        n, d = pl[:3], pl[3]
        return (scale(n, -1), -d) if f[1] else (n, d)


def tex_extents(m, f, unit):
    """ericw's CalcFaceExtents: texmins and sizes in luxels at `unit` texture units each."""
    t = m.texinfo[f[4]]
    v = t[:8]
    mins, maxs = [1e30, 1e30], [-1e30, -1e30]
    for p in m.face_points(f):
        for j in range(2):
            val = p[0] * v[4 * j] + p[1] * v[4 * j + 1] + p[2] * v[4 * j + 2] + v[4 * j + 3]
            mins[j] = min(mins[j], val)
            maxs[j] = max(maxs[j], val)
    tmin = [math.floor(mins[j] / unit) for j in range(2)]
    size = [math.ceil(maxs[j] / unit) - tmin[j] + 1 for j in range(2)]
    return tmin, size


def inside_face(pts, n, p):
    k = len(pts)
    for i in range(k):
        a, b = pts[i], pts[(i + 1) % k]
        edge_n = (
            (b[1] - a[1]) * n[2] - (b[2] - a[2]) * n[1],
            (b[2] - a[2]) * n[0] - (b[0] - a[0]) * n[2],
            (b[0] - a[0]) * n[1] - (b[1] - a[1]) * n[0],
        )
        if dot(sub(p, a), edge_n) < -0.01:
            return False
    return True


def pull_inside(pts, n, centre, p):
    """A luxel off the face is lit as the nearest point of the face toward its
    centre would be, so the walls around it do not shadow the edge luxels."""
    if inside_face(pts, n, p):
        return p
    lo, hi = 0.0, 1.0
    for _ in range(12):
        mid = (lo + hi) / 2
        if inside_face(pts, n, add(centre, scale(sub(p, centre), mid))):
            lo = mid
        else:
            hi = mid
    return add(centre, scale(sub(p, centre), lo))


def light_point(m, p, n):
    """RGB (0..255+) and the summed direction toward the lights, weighted."""
    rgb = [0.0, 0.0, 0.0]
    dirsum = (0.0, 0.0, 0.0)
    origin = add(p, scale(n, 1.0))
    for lo, lv, lc in m.lights:
        d = sub(lo, origin)
        dist = length(d)
        if dist < 1e-3 or dist >= lv:
            continue
        ld = scale(d, 1.0 / dist)
        cosang = dot(ld, n)
        if cosang <= 0:
            continue
        if m.blocked(origin, lo):
            continue
        add_ = (lv - dist) * (0.5 + 0.5 * cosang)
        for c in range(3):
            rgb[c] += add_ * lc[c]
        w = add_ * max(lc)
        dirsum = add(dirsum, scale(ld, w))
    return rgb, dirsum


def lux_texel(dirsum, sn, tn, n):
    if dirsum == (0.0, 0.0, 0.0):
        tmp = (0.0, 0.0, 1.0)
    else:
        tmp = normalize((dot(dirsum, sn), dot(dirsum, tn), dot(dirsum, n)))
    return bytes(min(255, max(0, int((x + 1) * 128))) for x in tmp)


def light_face(m, f, pos_of, w, h, frame):
    """Lights a w x h grid; pos_of(s, t) is a luxel's world position on the plane."""
    pts = m.face_points(f)
    n, _ = m.face_normal(f)
    centre = scale(tuple(sum(p[i] for p in pts) for i in range(3)), 1.0 / len(pts))
    mono, rgb, lux = bytearray(), bytearray(), bytearray()
    for t in range(h):
        for s in range(w):
            p = pull_inside(pts, n, centre, pos_of(s, t))
            c, d = light_point(m, p, n)
            c = [min(255, max(0, int(x))) for x in c]
            rgb += bytes(c)
            mono.append(max(c))
            lux += lux_texel(d, *frame, n)
    return mono, rgb, lux


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("inp")
    ap.add_argument("out")
    ap.add_argument("--rgb", action="store_true")
    ap.add_argument("--lux", action="store_true")
    ap.add_argument("--lmshift", type=int)
    ap.add_argument("--decoupled", type=float)
    ap.add_argument("--decoupled-vanilla", action="store_true")
    ap.add_argument("--novanilla", action="store_true")
    ap.add_argument("--lit")
    ap.add_argument("--luxfile")
    a = ap.parse_args()

    m = Map(open(a.inp, "rb").read())
    mono, rgb, lux = bytearray(), bytearray(), bytearray()
    faces_out = []
    shifts, offsets, dlm = [], [], []
    for f in m.faces:
        t = m.texinfo[f[4]]
        name_special = t[9] & 1
        vec_s, vec_t = t[0:3], t[4:7]
        sn, tn = normalize(vec_s), normalize(scale(vec_t, -1))
        n, dist = m.face_normal(f)

        def tex_to_world(u, v, vs=vec_s, vt=vec_t, ss=t[3], ts=t[7], n=n, dist=dist):
            return solve3((vs, vt, n), (u - ss, v - ts, dist))

        ofs, styles = -1, (255, 255, 255, 255)
        if not name_special:
            tmin, (w, h) = tex_extents(m, f, 16)
            ofs = len(mono)
            mo, rg, lx = light_face(m, f, lambda s, tt: tex_to_world((tmin[0] + s) * 16, (tmin[1] + tt) * 16),
                                    w, h, (sn, tn))
            mono += mo
            rgb += rg
            lux += lx
            styles = (0, 255, 255, 255)
        faces_out.append((ofs, styles))

        if a.lmshift is not None:
            sofs = -1
            if not name_special:
                unit = 1 << a.lmshift
                smin, (sw, sh) = tex_extents(m, f, unit)
                sofs = len(mono)
                mo, rg, lx = light_face(m, f, lambda s, tt: tex_to_world((smin[0] + s) * unit,
                                                                        (smin[1] + tt) * unit),
                                        sw, sh, (sn, tn))
                mono += mo
                rgb += rg
                lux += lx
            shifts.append(a.lmshift)
            offsets.append(sofs)

        if a.decoupled_vanilla:
            if name_special:
                dlm.append(struct.pack("<HHI8f", 0, 0, 0xFFFFFFFF, *([0.0] * 8)))
            else:
                tmin, (w, h) = tex_extents(m, f, 16)
                vecs = []
                for j in range(2):
                    vecs += [t[4 * j] / 16, t[4 * j + 1] / 16, t[4 * j + 2] / 16, t[4 * j + 3] / 16 - tmin[j]]
                dlm.append(struct.pack("<HHI8f", w, h, faces_out[-1][0], *vecs))
        elif a.decoupled is not None:
            if name_special:
                dlm.append(struct.pack("<HHI8f", 0, 0, 0xFFFFFFFF, *([0.0] * 8)))
            else:
                # the face's own axes: s along its longest edge, t across it
                pts = m.face_points(f)
                longest = max(range(len(pts)), key=lambda i: length(sub(pts[(i + 1) % len(pts)], pts[i])))
                ax = normalize(sub(pts[(longest + 1) % len(pts)], pts[longest]))
                ay = normalize((n[1] * ax[2] - n[2] * ax[1], n[2] * ax[0] - n[0] * ax[2], n[0] * ax[1] - n[1] * ax[0]))
                us = [dot(p, ax) / a.decoupled for p in pts]
                vs = [dot(p, ay) / a.decoupled for p in pts]
                u0, v0 = math.floor(min(us)) - 0.5, math.floor(min(vs)) - 0.5
                w = int(math.ceil(max(us) - u0 + 0.5))
                h = int(math.ceil(max(vs) - v0 + 0.5))
                lv = [ax[0] / a.decoupled, ax[1] / a.decoupled, ax[2] / a.decoupled, -u0 - 0.5,
                      ay[0] / a.decoupled, ay[1] / a.decoupled, ay[2] / a.decoupled, -v0 - 0.5]

                def dec_to_world(s, tt, lv=lv, n=n, dist=dist):
                    return solve3((lv[0:3], lv[4:7], n), (s - lv[3], tt - lv[7], dist))
                dofs = len(mono)
                # lux keeps the texture frame (s, -t, n), as ericw-tools does
                mo, rg, lx = light_face(m, f, dec_to_world, w, h, (sn, tn))
                mono += mo
                rgb += rg
                lux += lx
                dlm.append(struct.pack("<HHI8f", w, h, dofs, *lv))

    # rewrite every face's vanilla lightofs and styles
    faces = bytearray(m.bsp.lumps[7])
    for i, (ofs, styles) in enumerate(faces_out):
        struct.pack_into("<4Bi", faces, i * 20 + 12, *styles, ofs)
    m.bsp.lumps[7] = bytes(faces)
    m.bsp.lumps[8] = b"" if a.novanilla else bytes(mono)
    m.bsp.bspx = []
    if a.rgb or a.novanilla:
        m.bsp.set("RGBLIGHTING", bytes(rgb))
    if a.lux:
        m.bsp.set("LIGHTINGDIR", bytes(lux))
    if a.lmshift is not None:
        m.bsp.set("LMSHIFT", bytes(shifts))
        m.bsp.set("LMOFFSET", struct.pack("<%di" % len(offsets), *offsets))
        m.bsp.set("LMSTYLE", b"".join(bytes(s) for _, s in faces_out))
    if dlm:
        m.bsp.set("DECOUPLED_LM", b"".join(dlm))
    open(a.out, "wb").write(m.bsp.write())
    if a.lit:
        open(a.lit, "wb").write(b"QLIT" + struct.pack("<i", 1) + bytes(rgb))
    if a.luxfile:
        open(a.luxfile, "wb").write(b"QLIT" + struct.pack("<i", 1) + bytes(lux))
    print("bspx_light: %d faces, %d samples, %d lights, lumps %s"
          % (len(m.faces), len(mono), len(m.lights), [n for n, _ in m.bsp.bspx]))


if __name__ == "__main__":
    main()
