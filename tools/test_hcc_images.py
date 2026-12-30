#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Replay the x86_64-linux HexenC compiler and decompiler outputs: test_hcc_images.py UTILS_BIN."""
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory


A = """float time;
entity self;
void end_sys_globals;
.float health;
.vector origin;
void end_sys_fields;
void(string msg) log = #1;
float(float x) twice = { return x * 2; };
"""
B = """string label = "hello";
float(float x) calc = {
    local float total;
    total = 1;
    while (x > 0) {
        total = total + twice(x);
        x = x - 1;
    }
    log(label);
    return total;
};
"""

# Reference: .#utils at a3f4abf0b93d82ce025a570d5eddef86707fc878 (#1750),
# the last C compilers before #1751. Run this script against that package
# to reproduce the fixtures, not against the candidate to regenerate them.
# Hashes in order: image, seven table dumps, decompiler assembly, sources,
# compiler listing, annotated decompiler assembly, -fix sources.
REFERENCE = {
    ('hcc', 6): (
        'b9fac95584c6b1fca00aeebb8d4b4104978ce8a65438abfaacf4a1e23809e126',
        '0540de2da1303618c32ec2689f017fc1173757e953e45916d7f0530a90aee599',
        'cb588a768ca5a754455828b6caa1736d00c531177dfea5108149d2942808ebc8',
        '686921f92fb87add6617306ac6c7a311df064b2838e3c5cd9fbef139cc6faaf1',
        'cfb84cd4621a4f8873445be444d09283a1b9775adae27de572cdd93240c69566',
        'a53b9cf6b5679f3924e7a841aa77e77c88e3ab696180172c6af0c33d9ee60af4',
        'ef4e2a2e1026e1f72f701aa7bc25bb0ee076b66364bbc8bd0dcb4bcb534373ed',
    ),
    ('hcc', 7): (
        '6288f3f7fcda92366d1dd895cdb6ab58b5d04fba0eb4c451f663f054320b1547',
        '2310b224353eee0226310a8c824560f3e814e65d61e4cff79a016b3d39c7910b',
        '0b5adc37472d2faaa1d4dc4c08a8e57c210f39097fecf5200b31e8acf3dddf61',
        'f889923a7be47a9f4402bc1cc90ce1793dd5d69abba85dbb6a719c39ac89812b',
        '8b47110b63c77175d060d1d1b6378c33d5587ee39043a84945147d3d86b2f494',
        'a604c88a0ea0d2cee5f53a164d074ffbd231a00554e0e4148d79899850e446f5',
        'a7c8585357ffd6ff7780f5059f994008072f11928e281054b02cdfff6769675b',
    ),
    ('dhcc', 6): (
        '225d3bc87a87f8add57d88b4354fa67d74c571ddc5d34c9d161f9a20107f1c6c',
        'a261d45f1e647c63d0c6417098062754c1b3ecda41825284346bd55d9dbf76d6',
        '3e830692e5b6a4b77ab3662fcf6f355633793e57929539f70d24c8d922a9e0c3',
        '686921f92fb87add6617306ac6c7a311df064b2838e3c5cd9fbef139cc6faaf1',
        'ca181ab25066121e2fcb98c58357a828e0cb8b2a0ac4870505267afd7ab69177',
        'e0688ceb971f26e9ae262f985207b9316c9de3aa5c3e25411c07f890840d9622',
        'ef4e2a2e1026e1f72f701aa7bc25bb0ee076b66364bbc8bd0dcb4bcb534373ed',
    ),
    ('dhcc', 7): (
        'bcd97e5fc9c568b91736ca85f33a91c5c4ba15572683a879b296754d0dc25a35',
        '0e197f5c1e893212a733dfe59d6cdf3f29a2071ea75010819d182c2025c5f136',
        'f5962075ce86e3e26b6df095bd01b11a4938f92bc87bdb947fdb437ecd5b28d3',
        '686921f92fb87add6617306ac6c7a311df064b2838e3c5cd9fbef139cc6faaf1',
        '7881c99e8fea096ce0ba343453ce2084ac28609041eb95b7b59bb7489d889b46',
        '1ef5009c03570a5a433a302ee2e53d75811096c566e63b7e257babeea78f8dfb',
        'ef4e2a2e1026e1f72f701aa7bc25bb0ee076b66364bbc8bd0dcb4bcb534373ed',
    ),
}

# A repeated sound keeps its first block. HCC -old retains precache_file
# calls in the image and saves STR_ globals, without changing either list.
ASSETS = """void end_sys_globals;
void end_sys_fields;
void(string path) precache_sound = #1;
void(string path) precache_sound2 = #2;
void(string path) precache_model3 = #3;
void(string path) precache_file = #4;
float gain = 0.1;
vector offset = '1 2 3';
string STR_title;
vector() load = {
    precache_model3("models/key.mdl");
    precache_sound2("door.wav");
    precache_file("gfx/key.lmp");
    precache_sound("door.wav");
    precache_sound("key.wav");
    return '1 2 3' * 0.1;
};
"""
ASSET_IMAGES = {
    ('hcc', ()): '7f0a982f9df0c1cf23432a44a32d96818b72bd18e5fed2bb6113c5f9861259a2',
    ('hcc', ('-old',)): '31d8a76188c091c8cdc8e58f1f8962918829b17692de10e7797105502dad8d70',
    ('dhcc', ()): '0e22c7182c20ba460f691610aabf20f549b1967e36dfa7ef10bc65dd9f547677',
}
FILES = b'2\n2 door.wav\n1 key.wav\n1\n3 models/key.mdl\n1\n1 gfx/key.lmp\n'
ALIASES = (b'# file\tline\tofs\ttype\tname\tvalue\n'
           b'assets.hc\t16\t35\tvector\toffset\t1 2 3\n'
           b'assets.hc\t16\t34\tfloat\tgain\t0.100000001\n')


def compare(case, label, data, expected):
    got = data if isinstance(expected, bytes) else sha256(data).hexdigest()
    if got != expected:
        sys.exit(f'{case}: {label} {got!r} != {expected!r}')


def check_assets(root, tools, compiler, options, image):
    case = ' '.join((compiler, *options, 'assets'))
    (root / 'progs.src').write_text('progs.dat\nassets.hc\n')
    (root / 'assets.hc').write_text(ASSETS)
    flags = ['-oi', '-os', '-on', '-dumpaliases', 'aliases.tsv'] if compiler == 'hcc' else []
    subprocess.run([tools / compiler, *flags, *options], cwd=root,
                   stdout=subprocess.DEVNULL, check=True)
    compare(case, 'progs.dat', (root / 'progs.dat').read_bytes(), image)
    compare(case, 'files.dat', (root / 'files.dat').read_bytes(), FILES)
    if compiler == 'hcc':
        compare(case, 'aliases.tsv', (root / 'aliases.tsv').read_bytes(), ALIASES)
    print(f'{case}: image and file lists match')


def check(root, tools, compiler, version, expected):
    case = f'{compiler} v{version}'
    image, tables, assembly, sources, listing, annotated, fixed = expected
    (root / 'progs.src').write_text('progs.dat\na.hc\nb.hc\n')
    (root / 'a.hc').write_text(A)
    (root / 'b.hc').write_text(B)
    flags = ['-os', '-oi', '-on', '-noot'] if version == 7 else []
    log = subprocess.check_output([tools / compiler, f'-v{version}', *flags, '-asm', 'calc'],
                                  cwd=root)
    # Only the elapsed time varies between runs.
    compare(case, 'compiler -asm', re.sub(rb'\n[0-9]+ seconds elapsed\.\n\Z', b'', log), listing)
    compare(case, 'files.dat', (root / 'files.dat').read_bytes(), b'0\n0\n0\n')
    compare(case, 'progdefs.h', (root / 'progdefs.h').read_bytes(),
            '1bb85c006ec2d19184db8d3bf646bdbb2e28b08c4a5094545cfcadbe8783cfb1')

    def dcc(*opts):
        return subprocess.check_output([tools / 'dhcc', '-dcc', *opts], cwd=root)

    compare(case, 'progs.dat', (root / 'progs.dat').read_bytes(), image)
    dumps = ('info', 'fields', 'functions', 'globaldefs', 'prglobals', 'statements', 'strings')
    compare(case, 'tables', b''.join(dcc('-' + flag) for flag in dumps), tables)
    compare(case, 'decompiler -asm', dcc('-asm', 'calc'), assembly)
    compare(case, 'decompiler -dump -asm', dcc('-dump', '-asm', 'calc'), annotated)
    names = ('a.hc', 'b.hc', 'progs.src')
    for opts, outputs, digest in [((), names, sources), (('-fix',), ('1.hc', '16.hc', 'progs.src'), fixed)]:
        for name in names:
            (root / name).unlink()
        dcc(*opts)
        compare(case, ' '.join(('decompiled source', *opts)),
                b''.join((root / n).read_bytes() for n in outputs), digest)
    print(f'{case}: compiler and decompiler outputs match')


if __name__ == '__main__':
    tools = Path(sys.argv[1]).resolve()
    for case, outputs in REFERENCE.items():
        with TemporaryDirectory() as work:
            check(Path(work), tools, *case, outputs)
    for case, image in ASSET_IMAGES.items():
        with TemporaryDirectory() as work:
            check_assets(Path(work), tools, *case, image)
