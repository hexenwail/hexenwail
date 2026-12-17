#!/usr/bin/env python3
"""Exercise the actual submerged frustum and diamond working dimensions."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <assert.h>
#include "gl_display_math.h"

static void projection(double time, double amount, double fov, double aspect,
                       double expected_fov, double expected_aspect)
{
    const double to_radians = acos(-1.0) / 360;
    double y = 4 * tan(fov * to_radians), x = y * aspect;
    JS_DeformProjection(time, amount, fov, 4, &x, &y);
    assert(fabs(y - 4 * tan(expected_fov * to_radians)) < 1e-8);
    assert(fabs(x / y - expected_aspect) < 1e-8);
}

static void size(float req, int w, int h, int expected_w, int expected_h)
{
    int x, y;
    JS_BloomSize(req, 800, 600, w, h, &x, &y);
    assert(x == expected_w && y == expected_h);
}

int main(void)
{
    /* Neutral, mid-cycle, vertical peak, horizontal peak, zoom in portrait. */
    projection(0, 0, 73.74, 1.5, 73.74, 1.5);
    projection(0, 2, 73.74, 1.5, 71.74, 1.4);
    projection(0.5 / 0.27, 2, 60, 1.5, 56, 1.5);
    projection(1.5 / 0.27, 2, 60, 1.5, 60, 1.3);
    projection(0, 100, 4, 0.2, 0.4, 0.02);
    size(256, 800, 600, 256, 192);
    size(129, 800, 450, 256, 144);
    size(127, 300, 600, 64, 128);
    size(-1, 800, 1, 32, 1);
    size(1e20f, 800, 600, 1024, 768);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as work:
    exe = Path(work) / 'display'
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-I', ROOT / 'engine/h2shared', '-x', 'c', '-', '-lm', '-o', exe],
                   input=HARNESS, text=True, check=True)
    subprocess.run([exe], check=True)
print('PASS: jsHexen2 projection phases, zoom, portrait and diamond sample sizes')
