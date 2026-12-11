#!/usr/bin/env python3
"""test_soft_cvar_blocks.py -- r_soft_web.c's two cvar blocks say what they do.

engine/hexen2/r_soft_web.c defines the renderer-policy cvars for the web
software build in two blocks:

  "--- read by the software build"   every cvar is read by some translation
                                     unit of that build
  "--- GPU-only knobs"               none is: they exist so shared code links
  (up to "--- end of the GPU-only knobs")

That split used to be a comment and nothing else, and it drifted: three
cvars sat in the GPU-only block although r_part.c and screen.c read them
(backlog uhexen2-ibnq.4).  This holds both directions, so a cvar that starts
or stops being read in the software build fails until it is moved.

"Read" is tools/menu_soft_parity.py's definition: a .integer/.value/.string
access or the cvar passed by address, in the sources CMake compiles into the
software build, registration not counting.  menu.c is left out there, as it
reads most knobs only to draw their (hidden) rows; r_soft_web.c is left out
here, since it only defines them.

Exit status 1 on any violation, silent on success.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import menu_soft_parity as parity  # noqa: E402

SRC = os.path.join(parity.REPO, 'engine', 'hexen2', 'r_soft_web.c')
READ = '/* --- read by the software build'
GPU = '/* --- GPU-only knobs'
END = '/* --- end of the GPU-only knobs'


def blocks(text):
    """(read-block cvars, GPU-only-block cvars) by console name."""
    for marker in (READ, GPU):
        if marker not in text:
            sys.exit('test_soft_cvar_blocks: no "%s" block in r_soft_web.c' % marker[3:])
    a, b = text.index(READ), text.index(GPU)
    if a > b:
        sys.exit('test_soft_cvar_blocks: the read block must come first')
    if END not in text[b:]:
        sys.exit('test_soft_cvar_blocks: no "%s" marker after the GPU-only block' % END[3:])
    gpu = text[b:b + text[b:].index(END)]
    decl = re.compile(r'cvar_t\s+\w+\s*=\s*\{\s*"([^"]+)"')
    return decl.findall(text[a:b]), decl.findall(gpu)


def main():
    with open(SRC, encoding='utf-8') as fh:
        text = fh.read()
    read, gpu = blocks(text)
    units = [u for u in parity.software_translation_units()
             if os.path.abspath(u) != os.path.abspath(SRC)]
    errors = list(parity.errors)
    if not read or not gpu:
        errors.append('a block is empty (read %d, GPU-only %d): the parse has '
                      'lost track of r_soft_web.c' % (len(read), len(gpu)))
    for cvar in read:
        if not parity.cvar_has_software_reader(cvar, units):
            errors.append('%s is in the "read by the software build" block, '
                          'but nothing in that build reads it: move it to the '
                          'GPU-only block' % cvar)
    for cvar in gpu:
        if parity.cvar_has_software_reader(cvar, units):
            errors.append('%s is in the GPU-only block, but the software build '
                          'reads it: move it to the "read by the software '
                          'build" block' % cvar)
    for e in errors:
        print('test_soft_cvar_blocks: ' + e)
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
