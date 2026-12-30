#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Replay the #1744 x86_64-linux utility outputs: test_map_toolchain.py UTILS_BIN."""
from hashlib import sha256
from pathlib import Path
import runpy
import sys
from tempfile import TemporaryDirectory


# SHA-256 of complete files in build order: QBSP, VIS, light, jsh2colour.
# Do not regenerate from the candidate. Use the pinned Nix tools from #1744
# and the same relative paths (the worldspawn stores the WAD name).
REFERENCE = {
    ('bsp29', 'map1'): (
        'a713d1f09abf9364733dca754f1473798ed88ecabd2c656b072b4feafb18583a',
        'f0508c579825cbdc9dbd8d349a8879755a8518e9c7c41eb7f441b46c700d2f22',
        '758bbe4baac64422a365d414570d859162fa4b865f4c40efe43093ee43b9d04d',
        '9de2ffc497fe03d94006184c47886f5ec6135f760ebc485bd9db6546b4c75149'),
    ('bsp29', 'map2'): (
        'd15fb4ca088fe3e2febb3c21168a93257784b46c0b0a5c8a0e74dd58885d1bc0',
        'fd1d8932c2daa22b018fb3b120b4ec59f18623aec0a726e8e1ab040febcf8aa3',
        'ef1a05b9f7e1f83161a81fd6de053a95c1bc52fbd9b13cce477fa0e0fa682e2c',
        '783814d4e9454462e30086cff0baa4409c5895cf916267a57c3c120abb44b604'),
    ('bsp2', 'map1'): (
        '20ea385008bc0132d69dacb015d4e7362b62f9f96f01c135706f4216df780db1',
        '35a452340fd090b60dfb13457e6266ce82dd0b7b900de890ca26f4c8cabfc15c',
        'daab70c8d25b3e16bf1aa77180569f3b28d15ceb47eca510fc989297239f0fbc',
        '9de2ffc497fe03d94006184c47886f5ec6135f760ebc485bd9db6546b4c75149'),
    ('bsp2', 'map2'): (
        'df477fc65e406d18d51f6b653d76925913d5eb00c2307932b4dcf4421d1c7d8c',
        '9b4a161b3e79e4cad4b47cbc37a6a1e89e21f811ec8027cb5c993f4ddfa66c27',
        'e83aedd5142a6bc7f0c385accf0ef3058c2883d189961c031e75d1b3cad6733a',
        '783814d4e9454462e30086cff0baa4409c5895cf916267a57c3c120abb44b604'),
}
# Collision and portal files are identical for the two BSP layouts.
SIDECARS = {
    'map1': '28866b35a3993cc4b7c2a058250c14d9fdfc18783645be55f370e4716bbda5e7',
    'map2': '73048bbe1a1f6a03ef038e0895267c3c6aa8e2ad34b9e04281baa43b6cc106df',
}
INFO = {
    ('bsp29', 'map1'): '76ad66f20f902586cc219b64847ce90fe1a85528dfaf21d0cf676ac90e21fecd',
    ('bsp29', 'map2'): '68fdc6f585237900eee891a0d390bbde7154ebe4d076d0bffd591f987db64356',
    ('bsp2', 'map1'): '8f5b5bde27edaaf93c5e133eb93749a573b0c9de534811757d76a2ff7f94c1d9',
    ('bsp2', 'map2'): '34e8984f3c7a51716f3741ab1bea69105a68a2e8cb38df909ce5256f2d85b836',
}


# #1744 WriteFrame left the two unused bbox lightnormalindex bytes
# uninitialized (common/genmodel.h). In the C reference only, zero bytes
# 7 and 11 from each single frame's type tag. Hash Rust output as written.
MODELS = {
    'IDPO': '8ac390640025093a998a04cada7a0a6d9dec57ccc6fd95f3db448a51166b3ab9',
    'RAPO': 'eedfa223b7f730d17980a141fcb6d07b914da5116e73d6d30670520cdfa12efd',
}


def check_models(bindir, synth):
    source = synth['mdl']()
    with TemporaryDirectory() as tmp:
        root = Path(tmp) / 'h2mp' / 'data1'
        root.mkdir(parents=True)
        for layout, expected in MODELS.items():
            model = root / f'{layout}.mdl'
            model.write_bytes(source)
            args = ['-opt'] if layout == 'RAPO' else []
            synth['run']([bindir / 'genmodel', *args, model.name], root)
            if model.with_suffix('.bak').read_bytes() != source:
                sys.exit(f'{layout}: genmodel did not preserve the original model')
            actual = sha256(model.read_bytes()).hexdigest()
            if actual != expected:
                sys.exit(f'{layout}: genmodel {actual} != {expected}')
            print(f'{layout}: both model frames and original backup match')


def main(bindir):
    synth = runpy.run_path(str(Path(__file__).with_name('mk-synth-testgame.py')))
    check_models(bindir, synth)
    textures = sorted(synth['TEXTURES'].items())
    wad = synth['wad2']([(n, 'D', synth['miptex'](n, c)) for n, c in textures])
    colours = ''.join(f'{n} 200 100 60\n' for n, _ in textures if n.isalpha())
    for (variant, scene), hashes in REFERENCE.items():
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'synth.wad').write_bytes(wad)
            (root / 'room.map').write_text(synth[scene]('synth.wad'))
            (root / 'room.def').write_text(colours)
            args = ['-bsp2'] if variant == 'bsp2' else []
            steps = [('qbsp', *args, 'room.map'),
                     ('vis', '-threads', '1', 'room.bsp'),
                     ('light', '-threads', '1', 'room.bsp'),
                     ('jsh2colour', '-threads', '1', '-external', 'room.def', 'room.bsp')]
            for (tool, *flags), expected in zip(steps, hashes, strict=True):
                synth['run']([bindir / tool, *flags], root)
                output = root / ('room.lit' if tool == 'jsh2colour' else 'room.bsp')
                actual = sha256(output.read_bytes()).hexdigest()
                if actual != expected:
                    sys.exit(f'{variant} {scene} {tool}: {output.name} {actual} != {expected}')
            sidecars = sha256()
            for suffix in ('h1', 'h2', 'h3', 'h4', 'h5', 'prt'):
                sidecars.update((root / f'room.{suffix}').read_bytes())
            if sidecars.hexdigest() != SIDECARS[scene]:
                sys.exit(f'{variant} {scene}: hull or portal output differs: {sidecars.hexdigest()}')
            info = synth['run']([bindir / 'bspinfo', 'room'], root)
            if sha256(info.encode()).hexdigest() != INFO[variant, scene]:
                sys.exit(f'{variant} {scene}: bspinfo output differs:\n{info}')
            print(f'{variant} {scene}: BSP, hulls, portals, VIS, light, colour and bspinfo match')


if __name__ == '__main__':
    main(Path(sys.argv[1]).resolve())
