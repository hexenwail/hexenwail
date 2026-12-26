# SPDX-License-Identifier: GPL-2.0-or-later
"""Link a scripted SDL input client against the shipping Rust port, offline."""
from pathlib import Path
import os
import subprocess


def compile_input(work, source, name='input', root=Path(__file__).resolve().parents[1]):
    work = Path(work)
    target = work / 'rust'
    subprocess.run(['cargo', 'build', '--quiet', '--release', '--offline',
                    '--manifest-path', 'engine/rust/Cargo.toml', '--target-dir', target,
                    '--features', 'platform_input'], cwd=root, check=True)
    em = work / 'emscripten'
    em.mkdir(exist_ok=True)
    (em / 'emscripten.h').write_text('#define EMSCRIPTEN_KEEPALIVE\n')
    c = work / (name + '.c')
    c.write_text(source)
    exe = work / name
    subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall', '-Werror',
                    '-Wno-unused-function', '-DWEBSOFT', '-DWEBQUAKE', '-DSDLQUAKE',
                    '-DNO_SPLASHES', '-Iengine/rust/platform_input/tests',
                    '-Iengine/hexen2', '-Iengine/h2shared', '-Icommon',
                    '-Ioslibs/windows/SDL3/include', '-I' + str(work),
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    '-o', exe, c, target / 'release/libengine_rs.a', '-lm'], cwd=root, check=True)
    return exe
