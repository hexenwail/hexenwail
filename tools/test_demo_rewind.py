#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise both implementations of the demo API with the protocol #904 corpus.

The harness checks recorded bytes, every truncated prefix on real FILE and
inflated handles, timedemo and live input, keyframe thinning and exact seeks.
The parser's side-effect guards are checked by its own differential gate.
"""
import os
from pathlib import Path
import subprocess
import tempfile

from test_protocol19 import PROTOCOLS, demo

ROOT = Path(__file__).resolve().parents[1]


def run(*command):
    subprocess.run(command, cwd=ROOT, check=True, timeout=60)


def main():
    with tempfile.TemporaryDirectory() as work:
        tmp = Path(work)
        fixtures = []
        for name, data in [(str(p), demo(p)) for p in PROTOCOLS] + [
            ('js19', demo(19, True, True)), ('js19deadline', demo(19, True, True, True))
        ]:
            file = tmp / (name + '.dem')
            file.write_bytes(data)
            fixtures.append(file)
        run('cargo', 'build', '--quiet', '--offline', '--release', '--manifest-path',
            'engine/rust/Cargo.toml', '--target-dir', tmp,
            '--features', 'cl_demo,quakefs,strlcpy,strlcat')
        for renderer, client in (('GLQUAKE', 'H2W_INTEGRATED'), ('WEBSOFT', 'WEBQUAKE')):
            exe = tmp / renderer
            run(os.environ.get('CC', 'cc'), '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
                '-D_GNU_SOURCE', '-D' + client, '-D' + renderer, '-ffunction-sections',
                '-fdata-sections', '-Iengine/hexen2', '-Iengine/h2shared', '-Icommon',
                'engine/rust/cl_demo/tests/diff_harness.c', 'engine/rust/cl_demo_target.c',
                'engine/h2shared/common.c', 'common/qsnprint.c', tmp / 'release/libengine_rs.a',
                '-Wl,--gc-sections,--wrap=FS_OpenFileHandle,--wrap=FS_MakePath_BUF', '-lm', '-o', exe)
            run(exe, *fixtures)


if __name__ == '__main__':
    main()
