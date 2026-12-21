#!/usr/bin/env python3
"""Check software particle pixels through R_DrawParticles and D_ViewChanged."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <assert.h>
#include "quakedef.h"
#include "d_local.h"

extern particle_t *active_particles;
static particle_t particle;
static byte palette[65536];
byte *transTable = palette, *d_viewbuffer, *host_basepal;
short *d_pzbuffer;
viddef_t vid;
refdef_t r_refdef;
qboolean r_dowarp;
int screenwidth, d_zwidth, d_zrowbytes;
float pixelAspect, xcenter, ycenter, xscale, yscale, scale_for_mip;
float xscaleshrink = 1, yscaleshrink = 1;
vec3_t r_origin, vright = {1,0,0}, vup = {0,1,0}, vpn = {0,0,1};
void CON_Printf (unsigned int flags, const char *fmt, ...) { abort(); }

/* Check the visible intersection of the original particle and the viewport,
 * including padding, different depth and color strides, and an occluder.
 * A second blend of the same pixel would yield zero. */
static void check (int width, float aspect, int distance, int size, int height,
                   int style, int trans, int offset)
{
    int margin = offset > 0 && width < MAXWIDTH ? 2 : 0;
    r_refdef.vrect.x = r_refdef.vrect.y = margin;
    r_refdef.vrect.width = width;
    r_refdef.vrect.height = 36;
    r_refdef.vrectright = width + margin;
    r_refdef.vrectbottom = 36 + margin;
    width += 2 * margin;
    vid.width = width;
    vid.height = 36 + 2 * margin;
    vid.rowbytes = screenwidth = width + 3;
    d_viewbuffer = malloc(screenwidth * vid.height);
    d_pzbuffer = calloc(width * vid.height, sizeof(short));
    memset(d_viewbuffer, 7, screenwidth * vid.height);
    pixelAspect = aspect;
    D_ViewChanged();
    xcenter = offset < 0 ? offset : r_refdef.vrectright - size + offset;
    ycenter = offset < 0 ? offset : r_refdef.vrectbottom - height + offset;
    particle.org[2] = distance;
    particle.color = trans ? -251 : 5; /* wraps to 261: blend index 5 */
    palette[5 * 256 + 7] = 42;
    gl_particles.integer = style == 1;
    r_drawparticles.integer = style != 0;
    int cover = ((int)ycenter + height / 2) * width + (int)xcenter + size / 2;
    if (size >= 3 && !offset)
        d_pzbuffer[cover] = 8192;
    R_DrawParticles();
    for (int y = 0; y < vid.height; y++) {
        for (int x = 0; x < screenwidth; x++) {
            int u = x - (int)xcenter, v = y - (int)ycenter;
            int covered = size >= 3 && !offset && y * width + x == cover;
            int hit = style && !covered && distance >= 8 &&
                      x >= margin && x < r_refdef.vrectright &&
                      y >= margin && y < r_refdef.vrectbottom &&
                      u >= 0 && u < size && v >= 0 && v < height;
            if (hit && style == 1 && size >= 3 && height >= 3) {
                double dx = (2*u + 1.0) / size - 1;
                double dy = (2*v + 1.0) / height - 1;
                hit = size == 3 && height == 3 ? (u == 1 || v == 1)
                                               : dx*dx + dy*dy <= 1;
            }
            assert(d_viewbuffer[y * screenwidth + x] == (hit ? (trans ? 42 : 5) : 7));
            if (x < width)
                assert(d_pzbuffer[y * width + x] == (covered ? 8192 : hit ? 32768 / distance : 0));
        }
    }
    free(d_viewbuffer);
    free(d_pzbuffer);
}

int main (void)
{
    active_particles = &particle;
    for (int style = 0; style <= 2; style++) {
        for (int t = 0; t <= 1; t++) {
            check(320, 1, 512, 1, 1, style, t, 0);
            check(320, 1, 512, 1, 1, style, t, -1);
            check(320, 1, 512, 1, 1, style, t, 1);
            check(320, 2, 512, 1, 2, style, t, 0);
            check(320, 1, 128, 2, 2, style, t, 0);
            check(320, 1, 80, 3, 3, style, t, 0);
            check(320, 1, 64, 4, 4, style, t, 0);
            check(320, 1, 7, 4, 4, style, t, 0);
            check(640, 1, 96, 5, 5, style, t, 0);
            check(640, 0.5, 64, 8, 4, style, t, 0);
            /* Same width, changing pixel aspect and clipping on different rows. */
            check(640, 2, 64, 8, 16, style, t, -3);
            check(640, 1, 64, 8, 8, style, t, 0);
            check(640, 0.5, 64, 8, 4, style, t, 1);
            check(1280, 2, 8, 16, 32, style, t, 0);
            check(1280, 2, 8, 16, 32, style, t, 1);
            check(240, 0.25, 512, 1, 1, style, t, 0);
            check(320, 1, 64, 4, 4, style, t, -1);
            check(320, 1, 64, 4, 4, style, t, -4);
            check(320, 1, 64, 4, 4, style, t, 4);
            check(640, 0.5, 64, 8, 4, style, t, 2);
            check(1280, 2, 8, 16, 32, style, t, -9);
        }
    }
    puts("PASS: software particles (off, round, square; opaque and translucent)");
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'particles'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu11', '-DWEBSOFT',
                        '-DWEBQUAKE', '-DNO_SPLASHES', '-Iengine/hexen2',
                        '-Iengine/h2shared', '-Icommon', '-ffunction-sections',
                        '-fdata-sections', '-Wl,--gc-sections',
                        *shlex.split(os.environ.get('CFLAGS', '')),
                        '-x', 'c', '-', 'engine/hexen2/r_part.c', 'engine/hexen2/r_soft_web.c',
                        'engine/hexen2/r_partscript.c',
                        'engine/h2shared/d_part.c', 'engine/h2shared/d_modech.c',
                        '-o', exe, '-lm'], input=HARNESS, text=True, check=True, cwd=ROOT)
        subprocess.run([exe], check=True)


if __name__ == '__main__':
    main()
