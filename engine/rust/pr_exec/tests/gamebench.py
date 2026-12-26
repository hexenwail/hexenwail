# SPDX-License-Identifier: GPL-2.0-or-later
"""Emit a fixture for the bundled math.hc fexp, retaining original offsets."""
import struct
import sys

from tools.qcdis import Progs

p = Progs(sys.argv[1])
fn = p.funcbyname['fexp']
pc, start, count, _, _, _, argc = p.functions[fn]
end = p._end_of(pc)
widths = p.buf[p.ofs_fn + 36 * fn + 28:][:argc]
if widths != b'\x01\x01' or pc <= 0:
    sys.exit('unexpected fexp signature')
print(f'enum {{ entry = {fn} }};')
print(f'static dfunction_t functions[{p.n_fn}];')
print(f'static dstatement_t code[{end}];')
print(f'static float words[{p.n_gl} + PR_GLOBALS_TAIL_SLACK];')
print(f'progs->numglobals = {p.n_gl}; progs->numfunctions = {p.n_fn};')
print(f'progs->numstatements = {end}; is_progs_v6 = {int(p.version == 6)};')
print('pr_globals = words; pr_functions = functions; pr_statements = code;')
print('functions[entry] = (dfunction_t){ .numparms = 2, .parm_size = {1, 1},')
print(f'.first_statement = {pc}, .parm_start = {start}, .locals = {count} }};')
for name, number in [('rint', 36), ('fabs', 43)]:
    index = p.funcbyname[name]
    if p.functions[index][0] != -number:
        sys.exit(f'unexpected binding for {name}')
    print(f'functions[{index}].first_statement = -{number};')
for i in range(pc, end):
    print(f'ins({i}, %d, %d, %d, %d);' % p.statements[i])
print(f'static const unsigned initial[{p.n_gl}] = {{')
for i, (bits,) in enumerate(struct.iter_unpack('<I', p.globals)):
    if bits:
        print(f'[{i}] = {bits}u,')
print('}; memcpy(words, initial, sizeof(initial));')
