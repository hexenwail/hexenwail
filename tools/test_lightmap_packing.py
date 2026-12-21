#!/usr/bin/env python3
"""Compare the renderer's lightmap placement with an exhaustive skyline search."""
import os
from pathlib import Path
import random
import re
import subprocess
import tempfile

ENGINE = Path(__file__).resolve().parents[1] / 'engine'
SOURCE = (ENGINE / 'hexen2/gl_rsurf.c').read_text()
HEADER = (ENGINE / 'h2shared/glquake.h').read_text()


def function(signature):
    start = SOURCE.index(signature)
    return SOURCE[start:SOURCE.index('\n}', start) + 2]


# Compile the actual allocator without a GL context or the rest of the renderer.
DRIVER = r'''
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
typedef bool qboolean;
#define __thisfunc__ __func__
#define Sys_Error(...) do { fprintf(stderr, __VA_ARGS__); exit(1); } while (0)
static struct { const char *name; } *currentmodel;
static unsigned int last_lightmap_allocated, lightmap_pages_alloced;
static int allocated[MAX_LIGHTMAPS][BLOCK_WIDTH];
static byte *lightmaps;
'''
MAIN = r'''
int main(void)
{
    int w, h, x, y;
    while (scanf("%d%d", &w, &h) == 2) {
        unsigned page = AllocBlock(w, h, &x, &y);
        printf("%u %d %d\n", page, x, y);
    }
    free(lightmaps);
    return 0;
}
'''


def placements(rectangles, width, height, gutter):
    skyline = [0] * width
    page = 0
    for w, h in rectangles:
        w += 2 * gutter
        h += 2 * gutter
        y, x = min((max(skyline[i:i+w]), i) for i in range(width - w + 1))
        if y + h > height:
            page += 1
            skyline = [0] * width
            x = y = 0
        skyline[x:x+w] = [y + h] * w
        yield page, x + gutter, y + gutter


def main():
    names = 'BLOCK_WIDTH BLOCK_HEIGHT LM_GUTTER MAX_LIGHTMAPS LM_PAGE_BYTES'.split()
    defines = [re.search(r'^#define\s+' + name + r'\s+.*', SOURCE + HEADER, re.M)[0]
               for name in names]
    width, height, gutter = (int(line.split()[2]) for line in defines[:3])
    code = '\n'.join([*defines, DRIVER, function('static qboolean LM_EnsurePages ('),
                      function('static unsigned int AllocBlock ('), MAIN])
    # Full page, rightmost possible fit, then ties on a flat skyline.
    w, h = width - 2 * gutter, height - 2 * gutter
    rectangles = [(w, h), (w - 1 - 2 * gutter, 1), (1, 1), (1, h - 1 - 2 * gutter)]
    rng = random.Random(113)
    for limit in (17, 64):
        rectangles.extend((rng.randint(1, limit), rng.randint(1, limit)) for _ in range(1024))
    rectangles.extend([(1, h), (w, 1), (w, h)])
    with tempfile.TemporaryDirectory() as td:
        exe = Path(td) / 'packing'
        subprocess.run([os.environ.get('CC', 'cc'), '-O2', '-std=c99', '-x', 'c', '-', '-o', exe],
                       text=True, input=code, check=True)
        data = ''.join(f'{a} {b}\n' for a, b in rectangles)
        output = subprocess.check_output([exe], input=data, text=True)
    expected = placements(rectangles, width, height, gutter)
    for i, (line, want) in enumerate(zip(output.splitlines(), expected, strict=True)):
        got = tuple(map(int, line.split()))
        if got != want:
            raise AssertionError(f'surface {i} {rectangles[i]}: {got} != {want}')
    print(f'{len(rectangles)} lightmap placements matched exhaustive search')


if __name__ == '__main__':
    main()
