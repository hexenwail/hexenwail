#!/usr/bin/env python3
"""Every value a function holds across a call must lie in its saved range.

The engine saves a function's globals [parm_start, parm_start + locals) on
its local stack in EnterFunction and restores them in LeaveFunction
(engine/h2shared/pr_exec.c).  A parameter or temporary outside that range
is overwritten when the call re-enters the function, directly or through a
builtin that runs a touch or think function (GitHub #735).  hcc's
SaveAcrossCalls decides which globals to hold with a cheap interval rule;
this is an independent check of its output with a different method.

For each function, the candidates are the globals outside its saved
range that a call may disturb: its parameters, the globals only it
references and that it writes, and the unnamed globals it writes that
other functions reference too.  The last are hcc's shared temporaries
(GitHub #741): every function uses the same few, so one held across a
call would be overwritten by whatever the callee computes, recursive or
not.  For those, the check computes liveness and reaching
definitions over the function's control-flow graph, with each opcode's
reads and writes taken from pr_exec.c.  It reports every CALL after which
a candidate is live and has a definition reaching it.

Some opcodes read three words whatever their operand's type: RETURN and
DONE, the CALLn argument copies, CASE, and STORE_V into an argument slot
(hcc stores variadic arguments with it).  Those reads are narrowed to one
word unless the operand is known to start a vector; read three wide, a
float would seem to keep the two globals after it alive.

Written by the adversarial audit of PR #739, and adopted with these
changes:
  - read-modify-write opcodes count as writes, so a global changed only by
    them is still a candidate
  - ADDSTOREP_V, SUBSTOREP_V and MULSTOREP_V write all three words of c,
    as pr_exec.c has it (MULSTOREP_V wrote c[0] three times until the r37
    audit, #818)
  - exit status 1 on any finding

Usage:
  hcc_liveoracle.py PROGS.DAT...
"""

from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from qcdis import OPS, Progs  # noqa: E402

OFS_PARM0, RESERVED_OFS = 4, 28
VEC_AB = {'MUL_V', 'ADD_V', 'SUB_V', 'EQ_V', 'NE_V'}


def rw(n, a, b, c, p):
    """(reads, writes, jump operand) of one statement, as (ofs, size) lists."""
    if n in ('DONE', 'RETURN'):
        return [(a, 3)], [], None
    if n.startswith('CALL'):
        k = int(n[4:])
        r = [(a, 1)]
        if k >= 1:
            r.append((b, 3))
        if k >= 2:
            r.append((c, 3))
        return r, [], None
    if n == 'GOTO':
        return [], [], 'a'
    if n in ('IF', 'IFNOT'):
        return [(a, 1)], [], 'b'
    if n.startswith('SWITCH'):
        return [(a, 3 if n == 'SWITCH_V' else 1)], [], 'b'
    if n == 'CASE':
        return [(a, 3)], [], 'b'
    if n == 'CASERANGE':
        return [(a, 1), (b, 1)], [], 'c'
    if n.startswith('STORE_'):
        s = 3 if n == 'STORE_V' else 1
        return [(a, s)], [(b, s)], None
    if n.startswith('STOREP_'):
        return [(a, 3 if n == 'STOREP_V' else 1), (b, 1)], [], None
    if n in ('MULSTORE_F', 'DIVSTORE_F', 'ADDSTORE_F', 'SUBSTORE_F',
             'BITSET', 'BITCLR'):
        return [(a, 1), (b, 1)], [(b, 1)], None
    if n == 'MULSTORE_V':
        return [(a, 1), (b, 3)], [(b, 3)], None
    if n in ('ADDSTORE_V', 'SUBSTORE_V'):
        return [(a, 3), (b, 3)], [(b, 3)], None
    if 'STOREP' in n:   # MULSTOREP_F, ADDSTOREP_V, ...: e.f op= a, c = result
        v = n in ('ADDSTOREP_V', 'SUBSTOREP_V')        # e.v op= v
        cv = v or n == 'MULSTOREP_V'                     # e.v *= f writes c[0..2]
        return [(a, 3 if v else 1), (b, 1)], [(c, 3 if cv else 1)], None
    if n in ('BITSETP', 'BITCLRP', 'STATE', 'CSTATE', 'CWSTATE', 'THINKTIME'):
        return [(a, 1), (b, 1)], [], None
    if n.startswith('RAND'):
        return {'RAND1': [(a, 1)], 'RAND2': [(a, 1), (b, 1)],
                'RANDV1': [(a, 3)], 'RANDV2': [(a, 3), (b, 3)]}.get(n, []), \
            [], None
    if n.startswith('FETCH_GBL'):
        cnt = p.gint(a - 1) + 1
        s = 3 if n.endswith('_V') else 1
        return [(a - 1, cnt * s + 1), (b, 1)], [(c, s)], None
    if n.startswith('NOT_'):
        return [(a, 3 if n == 'NOT_V' else 1)], [(c, 1)], None
    if n.startswith('LOAD_') or n == 'ADDRESS':
        return [(a, 1), (b, 1)], [(c, 3 if n == 'LOAD_V' else 1)], None
    if n == 'MUL_FV':
        return [(a, 1), (b, 3)], [(c, 3)], None
    if n == 'MUL_VF':
        return [(a, 3), (b, 1)], [(c, 3)], None
    if n in VEC_AB:
        return [(a, 3), (b, 3)], [(c, 3 if n in ('ADD_V', 'SUB_V') else 1)], \
            None
    return [(a, 1), (b, 1)], [(c, 1)], None


def words(lst):
    out = set()
    for o, s in lst:
        out.update(range(o, o + s))
    return out


def parm_sizes(p, i):
    rec = p.buf[p.ofs_fn + i * 36:p.ofs_fn + i * 36 + 36]
    return list(rec[28:36])


def analyse(path):
    p = Progs(path)
    fns = [(i, f) for i, f in enumerate(p.functions) if f[0] > 0]
    starts = sorted(f[0] for _, f in fns) + [p.n_st]
    end_of = {s: starts[k + 1] for k, s in enumerate(starts[:-1])}
    rng = {i: (f[0], end_of[f[0]]) for i, f in fns}

    # Globals known to start a vector: vector defs, vector writes, vector
    # parameters.  Only these keep a three-word read three words wide.
    vecstart = set(o for o, t in p.gtype.items() if t == 3)
    raw = []
    for op, a, b, c in p.statements:
        n = OPS[op] if op < len(OPS) else 'OP%d' % op
        raw.append((n,) + rw(n, a, b, c, p))
        for o, s in raw[-1][2]:
            if s == 3:
                vecstart.add(o)
    for i, f in enumerate(p.functions):
        o = f[1]
        for s in parm_sizes(p, i)[:max(f[6], 0)]:
            if s == 3:
                vecstart.add(o)
            o += s

    # Shared temporaries hold a vector in one expression and a float in
    # the next, so for them the width of a value comes from the last write
    # before the read in the same function, or, with none before it, from
    # any write in the function.
    fn_of = {}
    for i, (s0, s1) in rng.items():
        for k in range(s0, s1):
            fn_of[k] = i
    named_by = {}
    for k, (n, r, w, j) in enumerate(raw):
        if k in fn_of:
            for o, _ in r + w:
                named_by.setdefault(o, set()).add(fn_of[k])
    shared = set(o for o, fs in named_by.items()
                 if len(fs) > 1 and o >= RESERVED_OFS and o not in p.gname)
    vec_in = {}
    for k, (n, r, w, j) in enumerate(raw):
        for o, s in w:
            if s == 3 and o in shared and k in fn_of:
                vec_in.setdefault(fn_of[k], set()).add(o)

    stinfo = []
    last_w = {}
    for k, (n, r, w, j) in enumerate(raw):
        b = p.statements[k][2]
        if k in fn_of and fn_of[k] != fn_of.get(k - 1):
            last_w = {}
        if (n.startswith('CALL') or n in ('RETURN', 'DONE', 'CASE')
                or (n == 'STORE_V' and OFS_PARM0 <= b < RESERVED_OFS)):
            def width(o, s):
                if s == 1:
                    return 1
                if o in shared:
                    if o in last_w:
                        return last_w[o]
                    return 3 if o in vec_in.get(fn_of.get(k), ()) else 1
                return s if o in vecstart else 1
            r = [(o, width(o, s)) for o, s in r]
        for o, s in w:
            last_w[o] = s
        stinfo.append((n, words(r), words(w), j))

    refby = {}
    for i, (s0, s1) in rng.items():
        for k in range(s0, s1):
            _, r, w, _ = stinfo[k]
            for g in r | w:
                refby.setdefault(g, set()).add(i)

    problems = []
    for i, f in fns:
        s0, s1 = rng[i]
        parm_start, nloc, numparms = f[1], f[2], f[6]
        pw = sum(parm_sizes(p, i)[:max(numparms, 0)])
        params = set(range(parm_start, parm_start + pw))
        written = set()
        for k in range(s0, s1):
            written |= stinfo[k][2]
        cand = set(g for g in params | written
                   if g >= parm_start and refby.get(g) == {i})
        cand |= set(g for g in written
                    if g >= RESERVED_OFS and g not in p.gname
                    and len(refby.get(g, ())) > 1)
        cand -= set(range(parm_start, parm_start + nloc))
        if not cand:
            continue

        n_st = s1 - s0
        succ = []
        for k in range(s0, s1):
            n, _, _, j = stinfo[k]
            op, a, b, c = p.statements[k]
            ss = []
            if n in ('DONE', 'RETURN'):
                pass
            elif j is not None:
                t = k + p.jump({'a': a, 'b': b, 'c': c}[j]) - s0
                if n != 'GOTO' and not n.startswith('SWITCH'):
                    ss.append(k + 1 - s0)
                ss.append(t)
            else:
                ss.append(k + 1 - s0)
            succ.append([x for x in ss if 0 <= x < n_st])

        live_in = [set() for _ in range(n_st)]
        changed = True
        while changed:
            changed = False
            for x in range(n_st - 1, -1, -1):
                _, r, w, _ = stinfo[s0 + x]
                out = set()
                for y in succ[x]:
                    out |= live_in[y]
                new = ((out - w) | r) & cand
                if new != live_in[x]:
                    live_in[x] = new
                    changed = True

        preds = [[] for _ in range(n_st)]
        for x in range(n_st):
            for y in succ[x]:
                preds[y].append(x)
        entry = params & cand
        reach = [set() for _ in range(n_st)]
        reach[0] = set(entry)
        changed = True
        while changed:
            changed = False
            for x in range(n_st):
                inn = set(entry) if x == 0 else set()
                for y in preds[x]:
                    inn |= reach[y] | (stinfo[s0 + y][2] & cand)
                if inn != reach[x]:
                    reach[x] = inn
                    changed = True

        for x in range(n_st):
            if not stinfo[s0 + x][0].startswith('CALL'):
                continue
            out = set()
            for y in succ[x]:
                out |= live_in[y]
            bad = out & reach[x]
            if bad:
                problems.append((p.func_name(i), s0 + x, sorted(bad),
                                 parm_start, nloc))
    return problems


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    failed = 0
    for path in argv[1:]:
        probs = analyse(path)
        fnames = sorted(set(x[0] for x in probs))
        print('%s: %d functions hold a value across a call outside their '
              'saved range (%d call sites)' % (path, len(fnames), len(probs)))
        for name, st, bad, ps, nloc in probs[:40]:
            print('    %s: statement %d, globals %s, saved range %d..%d'
                  % (name, st, bad, ps, ps + nloc - 1))
        failed += bool(probs)
    if failed:
        sys.exit('FAIL: %d of %d images' % (failed, len(argv) - 1))
    print('PASS')


if __name__ == '__main__':
    main(sys.argv)
