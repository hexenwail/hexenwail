#!/usr/bin/env python3
"""PNG and pixel-metric edge cases shared by the renderer comparisons."""
import math
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

import gl_gles_compare as gl


def write_png(path, rows, rgba=False):
    """Two pixels wide; each row starts with its PNG filter byte."""
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    header = struct.pack('>IIBBBBB', 2, len(rows), 8, 6 if rgba else 2, 0, 0, 0)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header)
                     + chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b''))


class ImageComparison(unittest.TestCase):
    def test_mixed_filters(self):
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / 'filtered.png'
            # One value per RGB triple. Exercise wraparound, repeated Up,
            # Average and a Paeth tie between left and upper left (left wins).
            rows = [(0, 1, 2), (1, 250, 7), (2, 8, 255), (2, 0, 0), (3, 19, 20), (4, 236, 77)]
            write_png(image, [bytes([f] + [a]*3 + [b]*3) for f, a, b in rows])
            expected = [(1, 2), (250, 1), (2, 0), (2, 0), (20, 30), (0, 77)]
            self.assertEqual(gl.png_pixels(image)[3], [bytes([a]*3 + [b]*3) for a, b in expected])

    def test_rgb_error_and_heatmap(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b, diff = (Path(tmp) / name for name in ('a.png', 'b.png', 'diff.png'))
            write_png(a, [bytes(7), bytes(7)])
            # Identical rows still contribute to the MSE denominator. Count
            # the second pixel once, even though two channels exceed five.
            changed = bytes([0, 0, 5, 0, 6, 0, 40])
            write_png(b, [bytes(7), changed])
            db, off = gl.psnr(a, b, diff)
            self.assertAlmostEqual(db, 10 * math.log10(255**2 * 12 / (5**2 + 6**2 + 40**2)))
            self.assertEqual(off, 1)
            data = diff.read_bytes()
            pixels = zlib.decompress(data[data.index(b'IDAT') + 4:])
            self.assertEqual(pixels, bytes([0, 0, 0, 0, 40, 255]))
            # RGBA on just one side: ignore alpha, not the next pixel's red.
            write_png(a, [bytes(9), bytes([0, 0, 5, 0, 255, 6, 0, 40, 128])], rgba=True)
            self.assertEqual(gl.psnr(a, b), (math.inf, 0))


if __name__ == '__main__':
    unittest.main()
