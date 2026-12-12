#!/usr/bin/env python3
"""Sharing temporaries must change which globals hold a value, nothing else.

hcc moves expression temporaries into a pool of globals that every
function shares (GitHub #741), and closes the gaps they leave.  This
compares an image compiled that way with the same source compiled with
-noot, where every temporary has a global of its own, and fails unless
the two do the same thing:

  - the same functions, parameters and statements, opcode for opcode,
    with the same jumps;
  - every operand that names a global (a def, or an offset below
    RESERVED_OFS) names the same one in both: same name, type and
    initial value, and one global of one image always matches the same
    global of the other;
  - every operand that names an unnamed global (a temporary) is unnamed in
    both, and each word it reads is reached by the same writes in both,
    found by reaching definitions over the function's control flow;
  - the same global defs (name, type, initial value), the same field defs
    and the same progdefs CRC.

For the third test a call counts as a write of every unnamed global
outside the calling function's saved range, [parm_start, parm_start +
locals): the callee, or a function it runs, may write it (a shared
temporary always; a private one through recursion, GitHub #735).  A
temporary that is read where a call may have written it therefore fails
unless both images read the same thing.  One that may be read before this
activation writes it (a case label that is an expression: the case table
reads what an earlier activation left) must be a global only this
function uses, in both images, saved on entry in both or in neither, and
always the same one.

Opcodes that read three words whatever their operand's type (RETURN,
DONE, the CALLn argument copies, CASE, STORE_V into an argument) read one
word of a value that is not a vector; the other two are never used.

Usage:
  hcc_share_check.py NOOT.dat SHARED.dat
"""

from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from qcdis import OPS, Progs  # noqa: E402
from hcc_liveoracle import rw, OFS_PARM0, RESERVED_OFS  # noqa: E402

ENTRY = -1


def opname(op):
    return OPS[op] if op < len(OPS) else 'OP%d' % op


def jump_operand(n):
    if n == 'GOTO':
        return 0
    if n in ('IF', 'IFNOT', 'CASE') or n.startswith('SWITCH'):
        return 1
    if n == 'CASERANGE':
        return 2
    return None


def wide_read(n, b):
    return (n.startswith('CALL') or n in ('RETURN', 'DONE', 'CASE')
            or (n == 'STORE_V' and OFS_PARM0 <= b < RESERVED_OFS))


class Image:
    def __init__(self, path):
        self.p = p = Progs(path)
        self.named = set(p.gname)
        self.n_gl = p.n_gl
        # An array's element count and elements have no def of their own;
        # they belong to the def at the array's base.
        self.arrays = {}
        for op, a, b, c in p.statements:
            if opname(op).startswith('FETCH_GBL') and a in self.named:
                size = 3 if opname(op).endswith('_V') else 1
                self.arrays[a] = (p.gint(a - 1) + 1) * size
        for a, n in self.arrays.items():
            self.named.update(range(a - 1, a + n))
        # The functions whose statements read or write each global.
        starts = sorted(f[0] for f in p.functions if f[0] > 0) + [p.n_st]
        fn_at = {f[0]: i for i, f in enumerate(p.functions) if f[0] > 0}
        self.users = {}
        for s0, s1 in zip(starts, starts[1:]):
            for k in range(s0, s1):
                op, a, b, c = p.statements[k]
                n = opname(op)
                r, w, _ = rw(n, a, b, c, p)
                if wide_read(n, b):
                    r = [(o, 1) for o, _ in r]
                for o, sz in r + w:
                    for x in range(o, o + sz):
                        self.users.setdefault(x, set()).add(fn_at[s0])

    def word(self, o):
        return struct.unpack('<i', self.p.globals[o * 4:o * 4 + 4])[0] \
            if self.p.in_globals(o) else None

    def anon(self, o):
        return o >= RESERVED_OFS and o not in self.named


def reaching(img, s0, s1, saved):
    """Per statement, {word: set of writing statements} for unnamed words
    before it runs.  A call writes every unnamed word outside `saved`."""
    p = img.p
    n_st = s1 - s0
    info = []
    words = set()
    for k in range(s0, s1):
        op, a, b, c = p.statements[k]
        n = opname(op)
        r, w, j = rw(n, a, b, c, p)
        ww = set()
        for o, s in w:
            for x in range(o, o + s):
                if img.anon(x):
                    ww.add(x)
        words |= ww
        for o, s in r:
            for x in range(o, o + s):
                if img.anon(x):
                    words.add(x)
        info.append((n, ww, j, (a, b, c)))
    clobber = set(x for x in words if x not in saved)

    succ = []
    for x, (n, _, j, ops) in enumerate(info):
        k = s0 + x
        ss = []
        if n in ('DONE', 'RETURN'):
            pass
        elif j is not None:
            t = k + p.jump(ops['abc'.index(j)]) - s0
            if n != 'GOTO' and not n.startswith('SWITCH'):
                ss.append(x + 1)
            ss.append(t)
        else:
            ss.append(x + 1)
        succ.append([y for y in ss if 0 <= y < n_st])
    preds = [[] for _ in range(n_st)]
    for x in range(n_st):
        for y in succ[x]:
            preds[y].append(x)

    def out_of(x, inn):
        n, ww, _, _ = info[x]
        if n.startswith('CALL'):
            ww = ww | clobber
        if not ww:
            return inn
        out = dict(inn)
        for wd in ww:
            out[wd] = frozenset((x,))
        return out

    entry = {wd: frozenset((ENTRY,)) for wd in words}
    rin = [None] * n_st
    rout = [None] * n_st
    work = list(range(n_st))
    inwork = set(work)
    while work:
        x = work.pop(0)
        inwork.discard(x)
        if x == 0:
            inn = dict(entry)
        else:
            inn = {}
        for y in preds[x]:
            if rout[y] is None:
                continue
            for wd, ds in rout[y].items():
                cur = inn.get(wd)
                inn[wd] = ds if cur is None else cur | ds
        if rin[x] == inn and rout[x] is not None:
            continue
        rin[x] = inn
        new = out_of(x, inn)
        if new != rout[x]:
            rout[x] = new
            for y in succ[x]:
                if y not in inwork:
                    work.append(y)
                    inwork.add(y)
    return [r if r is not None else {} for r in rin]


def check(path_a, path_b):
    A, B = Image(path_a), Image(path_b)
    pa, pb = A.p, B.p
    errs = []
    if pa.n_fn != pb.n_fn or pa.n_st != pb.n_st:
        return ['function or statement counts differ: %d/%d vs %d/%d'
                % (pa.n_fn, pa.n_st, pb.n_fn, pb.n_st)], 0
    for i in range(pa.n_fn):
        fa, fb = pa.functions[i], pb.functions[i]
        if (fa[0] != fb[0] or pa.string(fa[4]) != pb.string(fb[4])
                or fa[6] != fb[6]
                or pa.buf[pa.ofs_fn + i * 36 + 28:pa.ofs_fn + i * 36 + 36]
                != pb.buf[pb.ofs_fn + i * 36 + 28:pb.ofs_fn + i * 36 + 36]):
            errs.append('function %d (%s) differs' % (i, pa.string(fa[4])))
    if errs:
        return errs, 0

    fmap, rmap = {}, {}

    def same_named(oa, ob, where):
        if oa < RESERVED_OFS or ob < RESERVED_OFS:
            if oa != ob:
                errs.append('%s: reserved %d vs %d' % (where, oa, ob))
            return
        if ob not in B.named:
            errs.append('%s: named %d vs unnamed %d' % (where, oa, ob))
            return
        if fmap.setdefault(oa, ob) != ob or rmap.setdefault(ob, oa) != oa:
            errs.append('%s: global %d maps to %d and %d'
                        % (where, oa, fmap[oa], ob))
            return
        if (pa.gname[oa] != pb.gname[ob]
                or pa.gtype.get(oa) != pb.gtype.get(ob)):
            errs.append('%s: %s vs %s' % (where, pa.gname[oa], pb.gname[ob]))
            return
        size = 3 if pa.gtype.get(oa) == 3 else 1
        if oa in A.arrays:
            if A.arrays[oa] != B.arrays.get(ob):
                errs.append('%s: %s array size differs'
                            % (where, pa.gname[oa]))
                return
            oa, ob, size = oa - 1, ob - 1, A.arrays[oa] + 1
        for d in range(size):
            if A.word(oa + d) != B.word(ob + d):
                errs.append('%s: %s initial value differs'
                            % (where, pa.gname[oa]))
                return

    fns = sorted(f[0] for f in pa.functions if f[0] > 0) + [pa.n_st]
    end_of = {s: fns[k + 1] for k, s in enumerate(fns[:-1])}
    stmt_fn = {}
    for i, f in enumerate(pa.functions):
        if f[0] > 0:
            stmt_fn[f[0]] = i
    checked_reads = 0
    for s0 in fns[:-1]:
        s1 = end_of[s0]
        i = stmt_fn[s0]
        name = pa.func_name(i)
        fa, fb = pa.functions[i], pb.functions[i]
        sva = set(range(fa[1], fa[1] + fa[2]))
        svb = set(range(fb[1], fb[1] + fb[2]))
        rda = reaching(A, s0, s1, sva)
        rdb = reaching(B, s0, s1, svb)
        keep, kept = {}, {}
        for k in range(s0, s1):
            sa, sb = pa.statements[k], pb.statements[k]
            n = opname(sa[0])
            where = '%s statement %d %s' % (name, k, n)
            if sa[0] != sb[0]:
                errs.append('%s: opcode differs' % where)
                continue
            j = jump_operand(n)
            for x in range(3):
                oa, ob = sa[1 + x], sb[1 + x]
                if x == j:
                    if pa.jump(oa) != pb.jump(ob):
                        errs.append('%s: jump differs' % where)
                    continue
                if (oa == 0 and ob == 0):
                    continue
                if A.anon(oa) != B.anon(ob):
                    errs.append('%s: operand %s is %d vs %d'
                                % (where, 'abc'[x], oa, ob))
                elif not A.anon(oa):
                    same_named(oa, ob, where)
            ra, _, _ = rw(n, sa[1], sa[2], sa[3], pa)
            rb, _, _ = rw(n, sb[1], sb[2], sb[3], pb)
            ina, inb = rda[k - s0], rdb[k - s0]
            for (oa, s), (ob, _) in zip(ra, rb):
                if not A.anon(oa):
                    continue
                if s == 3 and wide_read(n, sa[2]):
                    defs = ina.get(oa, frozenset())
                    vec = defs and all(
                        d != ENTRY and any(
                            o == oa and z == 3 for o, z in
                            rw(opname(pa.statements[s0 + d][0]),
                               *pa.statements[s0 + d][1:], pa)[1])
                        for d in defs)
                    if not vec:
                        s = 1
                for d in range(s):
                    da = ina.get(oa + d) if A.anon(oa + d) else None
                    db = inb.get(ob + d) if B.anon(ob + d) else None
                    checked_reads += 1
                    if da != db:
                        errs.append('%s: word %d of %d/%d reached by %s vs %s'
                                    % (where, d, oa, ob,
                                       sorted(da or ()), sorted(db or ())))
                    elif da and ENTRY in da:
                        # The value the last activation left: the same
                        # only in a global of this function's own, saved
                        # or not alike, and always the same one.
                        wa, wb = oa + d, ob + d
                        if (A.users.get(wa) != {i} or B.users.get(wb) != {i}
                                or (wa in sva) != (wb in svb)
                                or keep.setdefault(wa, wb) != wb
                                or kept.setdefault(wb, wa) != wa):
                            errs.append('%s: reads %d/%d before any write, '
                                        'and they are not one function\'s '
                                        'own global' % (where, wa, wb))
    # Every def, used by a statement or not, with its initial value.
    def defset(img):
        out = []
        for t, o, s in img.p.globaldefs:
            size = 3 if (t & 0x7fff) == 3 else 1
            out.append((img.p.string(s), t,
                        tuple(img.word(o + d) for d in range(size))))
        return sorted(out, key=repr)
    if defset(A) != defset(B):
        errs.append('the global defs or their initial values differ')
    if ([(t, o, pa.string(s)) for t, o, s in pa.fielddefs]
            != [(t, o, pb.string(s)) for t, o, s in pb.fielddefs]):
        errs.append('the field defs differ')
    if pa.crc != pb.crc:
        errs.append('the progdefs CRC differs')
    return errs, checked_reads


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__)
    errs, reads = check(argv[1], argv[2])
    for e in errs[:40]:
        print('    ' + e)
    if errs:
        sys.exit('FAIL: %s and %s differ in %d places'
                 % (argv[1], argv[2], len(errs)))
    print('%s and %s: same code, same value flow (%d temporary reads)'
          % (argv[1], argv[2], reads))


if __name__ == '__main__':
    main(sys.argv)
