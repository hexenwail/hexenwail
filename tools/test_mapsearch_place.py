#!/usr/bin/env python3
"""Where mapsearch reports a brush entity (utils/mapsearch/ms_map.c).

A brush entity has no origin key.  The original MapSearch reports the first
point of the first plane of its first brush, which only defines a plane and
can lie far from the brush.  ms_map.c now places it at the centre of the
bounding box of its brushes' corners.  These cases write .map files whose
plane points sit deliberately far from the brushes, so the old answer and the
new one cannot agree by accident.

Usage: tools/test_mapsearch_place.py [path/to/mapsearch]
       (default: build it with `nix build .#utils`)
"""
import os
import re
import subprocess
import sys
import tempfile
import unittest

FAR = 4096.0      # how far from the brush the plane-defining points are put


def tangent(n):
    """A unit vector perpendicular to n."""
    a = (1.0, 0.0, 0.0) if abs(n[0]) < 0.9 else (0.0, 1.0, 0.0)
    u = cross(a, n)
    ln = sum(x * x for x in u) ** 0.5
    return tuple(x / ln for x in u)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def plane_points(n, d, reverse=False):
    """Three points on the plane n.x = d whose qbsp winding gives normal n:
    (p0 - p1) x (p2 - p1) = n.  All three sit FAR from the origin."""
    ln = sum(x * x for x in n) ** 0.5
    n = tuple(x / ln for x in n)
    d = d / ln
    u = tangent(n)
    v = cross(n, u)                     # u x v = n
    base = tuple(n[i] * d + (u[i] + v[i]) * FAR for i in range(3))
    p1 = base
    p0 = tuple(p1[i] + u[i] * 64 for i in range(3))
    p2 = tuple(p1[i] + v[i] * 64 for i in range(3))
    return (p2, p1, p0) if reverse else (p0, p1, p2)


def fmt(p):
    return "( %s )" % " ".join("%.6f" % x for x in p)


def brush(planes, valve=False, reverse=False):
    """planes: [(normal, dist)] for the half-spaces normal.x <= dist."""
    lines = []
    for n, d in planes:
        pts = plane_points(n, d, reverse)
        tex = " [ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1" if valve else " 0 0 0 1 1"
        lines.append(" ".join(fmt(p) for p in pts) + " rtex001" + tex)
    return "{\n" + "\n".join(lines) + "\n}\n"


def box(lo, hi, **kw):
    return brush([((1, 0, 0), hi[0]), ((-1, 0, 0), -lo[0]),
                  ((0, 1, 0), hi[1]), ((0, -1, 0), -lo[1]),
                  ((0, 0, 1), hi[2]), ((0, 0, -1), -lo[2])], **kw)


def entity(props, brushes=""):
    kv = "".join('"%s" "%s"\n' % kv for kv in props)
    return "{\n" + kv + brushes + "}\n"


class Place(unittest.TestCase):
    exe = None

    def run_on(self, text):
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "t.map"), "w") as f:
                f.write(text)
            out = subprocess.run([self.exe, "func_door|info_null", "targetname"], cwd=d,
                                 capture_output=True, text=True, timeout=30)
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        got = {}
        for m in re.finditer(r"\((\w+)\)\s+(\w+)\.targetname\s+== \w+\s+at\s+(\S+) (\S+) (\S+)(  \[brush\])?",
                             out.stdout):
            got[m.group(2)] = (tuple(float(x) for x in m.group(3, 4, 5)), bool(m.group(6)))
        return got, out.stdout

    def assertAt(self, got, name, want, brushy=True):
        self.assertIn(name, got)
        pos, isbrush = got[name]
        for a, b in zip(pos, want):
            self.assertAlmostEqual(a, b, places=2, msg="%s at %s, want %s" % (name, pos, want))
        self.assertEqual(isbrush, brushy)

    def test_box_far_plane_points(self):
        got, _ = self.run_on(entity([("classname", "func_door"), ("targetname", "a")],
                                    box((-64, 0, 32), (64, 256, 160))))
        self.assertAt(got, "a", (0, 128, 96))

    def test_valve220_format(self):
        got, _ = self.run_on(entity([("classname", "func_door"), ("targetname", "v")],
                                    box((100, 100, 0), (200, 300, 64), valve=True)))
        self.assertAt(got, "v", (150, 200, 32))

    def test_origin_key_wins(self):
        got, _ = self.run_on(entity([("classname", "info_null"), ("targetname", "o"),
                                     ("origin", "10 -20 30")]))
        self.assertAt(got, "o", (10, -20, 30), brushy=False)

    def test_two_brushes_span_both(self):
        got, _ = self.run_on(entity([("classname", "func_door"), ("targetname", "two")],
                                    box((0, 0, 0), (64, 64, 64)) + box((192, 0, 0), (256, 64, 128))))
        self.assertAt(got, "two", (128, 32, 64))

    def test_wedge(self):
        # x in [0,128], y in [0,128], z >= 0, and the slope x + z <= 128
        planes = [((1, 0, 0), 128), ((-1, 0, 0), 0), ((0, 1, 0), 128), ((0, -1, 0), 0),
                  ((0, 0, -1), 0), ((1, 0, 1), 128)]
        got, _ = self.run_on(entity([("classname", "func_door"), ("targetname", "w")], brush(planes)))
        self.assertAt(got, "w", (64, 64, 64))

    def test_opposite_winding(self):
        got, _ = self.run_on(entity([("classname", "func_door"), ("targetname", "r")],
                                    box((-32, -32, -32), (32, 32, 96), reverse=True)))
        self.assertAt(got, "r", (0, 0, 32))

    def test_degenerate_falls_back_to_first_point(self):
        planes = [((1, 0, 0), 64), ((0, 1, 0), 64), ((0, 0, 1), 64)]   # three planes: no corners
        got, _ = self.run_on(entity([("classname", "func_door"), ("targetname", "deg")], brush(planes)))
        first = plane_points((1, 0, 0), 64)[0]
        self.assertAt(got, "deg", first)


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else None
    if exe is None:
        here = os.path.dirname(os.path.abspath(__file__))
        out = subprocess.run(["nix", "build", here + "/..#utils", "--no-link", "--print-out-paths"],
                             capture_output=True, text=True, check=True)
        exe = out.stdout.strip().splitlines()[-1] + "/bin/mapsearch"
    Place.exe = os.path.abspath(exe)
    unittest.main(argv=[sys.argv[0]], verbosity=1)


if __name__ == "__main__":
    main()
