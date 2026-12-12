#!/usr/bin/env python3
"""No literal may read a global that anything writes (GitHub #746).

Under -oi, hcc gives a float or vector literal the global of any named
global initialised to the same value (CO_ParseImmediate), so every "1" in
portals, hw and siege reads TRUE's global, every '0 0 0' reads
VEC_ORIGIN's.  Nothing writes those globals today.  If something did, say
"float skill_level = 1;" and later "skill_level = 2;", every literal 1 in
the image would read 2 from then on, and the compiler would not say so.

-on strips the names of those globals, so the image alone cannot tell a
named constant from an immediate.  hcc -dumpaliases FILE lists every
literal it resolved to a named global, with the global's final offset,
type, name and value; this reads that list beside the image compiled with
it and fails if:

  - a statement writes any word of an aliased global, with each opcode's
    writes taken from hcc_liveoracle.rw(), which follows pr_exec.c
    (STORE_* b, the *STORE_F/V and BITSET/BITCLR b, *STOREP_* and
    FETCH_GBL c, every other opcode's c; three words for vectors).  hcc
    has no opcode that takes a global's address, so no write goes
    through a pointer to one;
  - an aliased global lies below end_sys_globals, which the engine
    writes, or in a function's parameter slots, which every call to that
    function writes (EnterFunction);
  - the list does not describe the image: a listed global's value in the
    image differs from the list's, or no statement names its offset.

The engine also writes globals by name: loading a savegame sets every
global named in the save's globals block (ED_ParseGlobals).  -on keeps
only DEF_SAVEGLOBAL names, and the ones an aliased global still carries
are the float components of initialised vectors (VEC_ORIGIN_x, ...).
These are warnings, not failures: a real save holds the value the game
left there, which is the initial value because the first check proves
the game never writes it, so only a hand-edited save could change what
'0 0 0' reads, and a hand-edited save can rewrite any global the game
relies on.  --strict makes them failures.

Usage:
  hcc_oi_alias_check.py [--strict] IMAGE.dat ALIASES.tsv [IMAGE ALIASES]...

Typical run, from a copy of the source tree:
  hcc -src portals -os -oi -on -dumpaliases portals.tsv
  hcc_oi_alias_check.py portals/progs.dat portals.tsv
"""

from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from qcdis import OPS, Progs, DEF_SAVEGLOBAL, is_immediate  # noqa: E402
from hcc_liveoracle import rw, words, parm_sizes, RESERVED_OFS  # noqa: E402

STRIPPED = 'LCL+'       # the name -on gives a stripped global (hcc.c)


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def read_aliases(path):
    """{ofs: [type, name, values, sites, first site]} from -dumpaliases."""
    out = {}
    with open(path) as f:
        for n, line in enumerate(f, 1):
            if line.startswith('#') or not line.strip():
                continue
            parts = line.rstrip('\n').split('\t')
            if len(parts) != 6:
                raise SystemExit('%s:%d: expected 6 tab-separated fields'
                                 % (path, n))
            src, ln, ofs, typ, name, value = parts
            ofs = int(ofs)
            if typ not in ('float', 'vector'):
                raise SystemExit('%s:%d: a %s literal aliases %s; only '
                                 'float and vector literals may share a '
                                 'named global (#744)' % (path, n, typ, name))
            vals = [f32(float(v)) for v in value.split()]
            if len(vals) != (3 if typ == 'vector' else 1):
                raise SystemExit('%s:%d: bad value %r' % (path, n, value))
            d = out.get(ofs)
            if d is None:
                out[ofs] = [typ, name, vals, 1, '%s:%s' % (src, ln)]
            elif (d[0], d[1], d[2]) != (typ, name, vals):
                raise SystemExit('%s:%d: offset %d listed as both %s and %s'
                                 % (path, n, ofs, d[1], name))
            else:
                d[3] += 1
    return out


def check(image, aliases):
    p = Progs(image)
    al = read_aliases(aliases)
    errs, warns = [], []

    # word -> offset of the aliased global holding it
    owner = {}
    for ofs, (typ, name, vals, sites, first) in al.items():
        for k, v in enumerate(vals):
            owner[ofs + k] = ofs
            if not p.in_globals(ofs + k) or p.gfloat(ofs + k) != v:
                errs.append('%s (offset %d) holds %r in the image, %r in %s: '
                            'the list is not from this image'
                            % (name, ofs, p.gfloat(ofs + k), v, aliases))

    def label(w):
        typ, name, vals, sites, first = al[owner[w]]
        part = '' if typ == 'float' else '_%s' % 'xyz'[w - owner[w]]
        return '%s%s (offset %d, %d literal sites, first %s)' % (
            name, part, w, sites, first)

    used = set()
    for k, (op, a, b, c) in enumerate(p.statements):
        used.update((a, b, c))
        n = OPS[op] if op < len(OPS) else 'OP%d' % op
        _, wr, _ = rw(n, a, b, c, p)
        for w in sorted(words(wr) & owner.keys()):
            fn = func_of(p, k)
            errs.append('statement %d (%s in %s) writes %s' % (
                k, n, fn, label(w)))
    for ofs in sorted(al):
        if ofs not in used:
            errs.append('no statement names %s (offset %d): the list is not '
                        'from this image' % (al[ofs][1], ofs))

    end_sys = None
    for t, ofs, s in p.globaldefs:
        if p.string(s) == 'end_sys_globals':
            end_sys = ofs
    if end_sys is None:
        end_sys = RESERVED_OFS
        if al:
            errs.append('no end_sys_globals def: cannot tell which globals '
                        'the engine writes')
    for w in sorted(owner):
        if w < end_sys:
            errs.append('%s lies below end_sys_globals (%d), which the '
                        'engine writes' % (label(w), end_sys))

    for i, f in enumerate(p.functions):
        if f[0] <= 0:
            continue            # a builtin has no parameter globals
        start = f[1]
        size = sum(parm_sizes(p, i)[:max(f[6], 0)])
        for w in sorted(owner.keys() & set(range(start, start + size))):
            errs.append('%s is a parameter of %s, which every call writes'
                        % (label(w), p.func_name(i)))

    for t, ofs, s in p.globaldefs:
        name = p.string(s)
        if ofs not in owner or name in (STRIPPED, '') or is_immediate(name):
            continue
        if (t & ~DEF_SAVEGLOBAL) >= 4:     # entity, field, function, pointer
            continue
        how = ('is saved in every savegame as %s' if t & DEF_SAVEGLOBAL
               else 'keeps its name %s in the image') % name
        warns.append('%s %s: a hand-edited save can set it '
                     '(ED_ParseGlobals)' % (label(ofs), how))

    sites = sum(d[3] for d in al.values())
    return errs, warns, sites, len(al), len(owner), end_sys


def func_of(p, st):
    best, name = -1, '?'
    for i, f in enumerate(p.functions):
        if best < f[0] <= st:
            best, name = f[0], p.func_name(i)
    return name


def main(argv):
    strict = '--strict' in argv
    args = [a for a in argv[1:] if a != '--strict']
    if not args or len(args) % 2:
        sys.exit(__doc__)
    failed = 0
    for image, aliases in zip(args[::2], args[1::2]):
        errs, warns, sites, defs, nwords, end_sys = check(image, aliases)
        print('%s: %d literal sites share %d named globals (%d words; '
              'end_sys_globals %d); %d problems, %d warnings'
              % (image, sites, defs, nwords, end_sys, len(errs), len(warns)))
        for e in errs[:40]:
            print('    FAIL: ' + e)
        for w in warns[:40]:
            print('    %s: %s' % ('FAIL' if strict else 'warning', w))
        failed += bool(errs or (strict and warns))
    if failed:
        sys.exit('FAIL: %d of %d images' % (failed, len(args) // 2))
    print('PASS')


if __name__ == '__main__':
    main(sys.argv)
