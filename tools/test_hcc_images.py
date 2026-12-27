#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare the two HexenC dialects with the x86_64 Linux tools before the port."""
from hashlib import sha256
from pathlib import Path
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

# #1750 C binaries: program, seven information dumps, disassembly, recovered sources.
REFERENCE = {
    ('hcc', 6): (
        'b9fac95584c6b1fca00aeebb8d4b4104978ce8a65438abfaacf4a1e23809e126',
        '0540de2da1303618c32ec2689f017fc1173757e953e45916d7f0530a90aee599',
        'cb588a768ca5a754455828b6caa1736d00c531177dfea5108149d2942808ebc8',
        '686921f92fb87add6617306ac6c7a311df064b2838e3c5cd9fbef139cc6faaf1',
    ),
    ('hcc', 7): (
        '6288f3f7fcda92366d1dd895cdb6ab58b5d04fba0eb4c451f663f054320b1547',
        '2310b224353eee0226310a8c824560f3e814e65d61e4cff79a016b3d39c7910b',
        '0b5adc37472d2faaa1d4dc4c08a8e57c210f39097fecf5200b31e8acf3dddf61',
        'f889923a7be47a9f4402bc1cc90ce1793dd5d69abba85dbb6a719c39ac89812b',
    ),
    ('dhcc', 6): (
        '225d3bc87a87f8add57d88b4354fa67d74c571ddc5d34c9d161f9a20107f1c6c',
        'a261d45f1e647c63d0c6417098062754c1b3ecda41825284346bd55d9dbf76d6',
        '3e830692e5b6a4b77ab3662fcf6f355633793e57929539f70d24c8d922a9e0c3',
        '686921f92fb87add6617306ac6c7a311df064b2838e3c5cd9fbef139cc6faaf1',
    ),
    ('dhcc', 7): (
        'bcd97e5fc9c568b91736ca85f33a91c5c4ba15572683a879b296754d0dc25a35',
        '0e197f5c1e893212a733dfe59d6cdf3f29a2071ea75010819d182c2025c5f136',
        'f5962075ce86e3e26b6df095bd01b11a4938f92bc87bdb947fdb437ecd5b28d3',
        '686921f92fb87add6617306ac6c7a311df064b2838e3c5cd9fbef139cc6faaf1',
    ),
}


def check(root, tools, compiler, version, expected):
    (root / 'progs.src').write_text('progs.dat\na.hc\nb.hc\n')
    (root / 'a.hc').write_text(A)
    (root / 'b.hc').write_text(B)
    flags = ['-os', '-oi', '-on', '-noot'] if version == 7 else []
    subprocess.run([tools / compiler, f'-v{version}', *flags], cwd=root,
                   stdout=subprocess.PIPE, check=True)
    assert (root / 'files.dat').read_bytes() == b'0\n0\n0\n'
    assert sha256((root / 'progdefs.h').read_bytes()).hexdigest() == (
        '1bb85c006ec2d19184db8d3bf646bdbb2e28b08c4a5094545cfcadbe8783cfb1')

    def compare(label, data, digest):
        got = sha256(data).hexdigest()
        if got != digest:
            sys.exit(f'{compiler} v{version}: {label} hash {got} != {digest}')

    def dcc(*opts):
        return subprocess.check_output([tools / 'dhcc', '-dcc', *opts], cwd=root)

    compare('program', (root / 'progs.dat').read_bytes(), expected[0])
    dumps = ('info', 'fields', 'functions', 'globaldefs', 'prglobals', 'statements', 'strings')
    compare('tables', b''.join(dcc('-' + flag) for flag in dumps), expected[1])
    compare('assembly', dcc('-asm', 'calc'), expected[2])
    names = ('a.hc', 'b.hc', 'progs.src')
    for name in names:
        (root / name).unlink()
    dcc()
    compare('decompiled source', b''.join((root / n).read_bytes() for n in names), expected[3])
    print(f'{compiler} v{version}: compiler and decompiler outputs match')


if __name__ == '__main__':
    for case, outputs in REFERENCE.items():
        with TemporaryDirectory() as work:
            check(Path(work), Path(sys.argv[1]).resolve(), *case, outputs)
