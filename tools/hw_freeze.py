#!/usr/bin/env python3
"""
Pin what the HexenWorld game code does, function by function (#767).

gamecode/hc/hw and gamecode/hc/siege are frozen: HexenWorld servers run
them, so they must keep doing what they do now.  This tool reduces a
compiled hwprogs.dat to a text form that keeps everything the code does
and drops everything a comment, a rename or a renumbering can move, and
hashes each function.  The baseline in gamecode/fieldsets/<tree>.frozen
records those hashes, and `check` fails when a build no longer matches.

  check PROGS BASELINE      exit 1 when PROGS drifts from BASELINE
  write PROGS BASELINE      record PROGS as the baseline
  diff  OLD NEW [FUNC...]   what differs between two images, with the
                            normalized bodies of each differing function;
                            --untyped-by-name compares a word STORE_F copied
                            (field offset, function or string index) by every
                            name it could be, so a renumbered function table
                            or string pool is not a difference (#774).  It
                            can in principle miss a change whose old and new
                            words differ in what they are but coincide in
                            something they could be; check never uses it
  dump  PROGS FUNC...       print the normalized bodies

REGENERATING A BASELINE NEEDS THE MAINTAINER'S SIGN-OFF.  A failing check
means the HexenWorld game code now does something else.  Revert the
change, or, if the maintainer has agreed to it, record the new behaviour:

  out=$(nix build .#gamecode --no-link --print-out-paths)/share/hexenwail
  python3 tools/hw_freeze.py write $out/hw/hwprogs.dat gamecode/fieldsets/hw.frozen
  python3 tools/hw_freeze.py write $out/siege/hwprogs.dat gamecode/fieldsets/siege.frozen

and say in the commit and in gamecode/README who agreed and why.

What one normalized statement keeps:
  - the opcode, and each operand by what it is, not where it is:
    R<n>      the reserved return/parameter block (fixed offsets)
    P<n>      the function's own parameters (offset from parm_start)
    L<k>.<i>  the function's other locals, numbered in order of first use
    T<k>.<i>  unnamed globals some statement writes (temporaries), likewise
    G:name    named globals that are variables: saved globals, the engine's
              system globals, or anything a statement writes; a vector -on
              names LCL+ is named by its saved component (G:LCL+@VEC_ORIGIN_x)
    A:name    the base of an indexed array read (FETCH_GBL_*)
    a value   for a constant, read with the type the opcode gives the
              operand: float, vector, string text, field name, function name
              (a "float" that is a denormal is a string or function index,
              since hcc copies any one-word argument with STORE_F; a typed
              string operand reads "" the same at any offset, as the engine
              does, but an untyped word reads as 0 only when it is 0, so a
              denormal equal to an empty string's index is not 0.0;
              diff --loose-empty-strings relaxes that for comparing with
              Raven's binaries, whose "" is not at offset 0)
  - the first time a function names a storage operand other than a
    parameter (L, T, G, X), the initial value of its words, written
    "=value": hcc compiles a
    local's initializer and a shared -oi literal only as that value, and
    under -on a vector literal can share an initialised vector whose own
    name is LCL+ (VEC_ORIGIN), which says nothing by itself
  - jump operands as they are stored, relative to the statement.
"k" is a block of 1 or 3 words (a vector), so two temporaries that share
storage in one build and not in the other still differ.  CALL1 and up carry
their first two arguments in b and c (pr_exec.c copies them to OFS_PARM0
and OFS_PARM1), so those are operands too, read as the callee's parameter
size says, or as all three words when the call does not name a callee with
known sizes (a function pointer, a varargs builtin).  RETURN's operand is
always three words, since OP_RETURN copies three.

Outside the bodies it keeps: the progdefs CRC, each field's name, type and
offset, each saved global's name, type and initial value, each indexed
array's contents, and each function's parameter count, sizes and locals
count (what a recursive call saves).  The build stamp
HexenwailGamecode_YYYYMMDD is recorded as HexenwailGamecode_*, so
restamping ident.hc does not trip the check.

It errs toward false alarms: an edit that changes no behaviour but moves
code, such as swapping two independent statements, changes a hash.  What
it cannot see is data no statement and no record reaches: the initial
value of a global that no function names, outside the saved globals and
arrays recorded above, and anything the engine reads by name from a
global the game code never touches.  An earlier version also missed a
vector literal moved onto VEC_ORIGIN's global and a changed local
initializer; tools/test_hw_freeze.py keeps both as cases.

Stock python3, no dependencies beyond tools/qcdis.py beside it.
"""
import argparse
import difflib
import hashlib
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qcdis  # noqa: E402
from qcdis import OPS, DEF_SAVEGLOBAL, RESERVED_OFS  # noqa: E402

STAMP = 'HexenwailGamecode_'
LOCAL_NAME = 'LCL+'     # hcc -on's name for every local

# Operand types per opcode, for a, b and c, read from engine/h2shared/
# pr_exec.c.  f float, v vector, s string, e entity, d field, n function,
# p pointer, j jump, w a word of unknown type (RETURN), - unused.
# Upper case marks the operand the statement writes.
SIG = {}


def _sig(names, a, b, c):
    for n in names.split():
        SIG[n] = (a, b, c)


_sig('DONE', '-', '-', '-')
# OP_RETURN copies three words whatever the function returns.
_sig('RETURN', 'u', '-', '-')
_sig('MUL_F DIV_F ADD_F SUB_F BITAND BITOR AND OR LE GE LT GT EQ_F NE_F',
     'f', 'f', 'F')
_sig('MUL_V EQ_V NE_V', 'v', 'v', 'F')
_sig('MUL_FV', 'f', 'v', 'V')
_sig('MUL_VF', 'v', 'f', 'V')
_sig('ADD_V SUB_V', 'v', 'v', 'V')
_sig('EQ_S NE_S', 's', 's', 'F')
_sig('EQ_E NE_E', 'e', 'e', 'F')
_sig('EQ_FNC NE_FNC', 'n', 'n', 'F')
_sig('LOAD_F', 'e', 'd', 'F')
_sig('LOAD_V', 'e', 'd', 'V')
_sig('LOAD_S', 'e', 'd', 'S')
_sig('LOAD_ENT', 'e', 'd', 'E')
_sig('LOAD_FLD', 'e', 'd', 'D')
_sig('LOAD_FNC', 'e', 'd', 'N')
_sig('ADDRESS', 'e', 'd', 'P')
_sig('STORE_F', 'f', 'F', '-')
_sig('STORE_V', 'v', 'V', '-')
_sig('STORE_S', 's', 'S', '-')
_sig('STORE_ENT', 'e', 'E', '-')
_sig('STORE_FLD', 'd', 'D', '-')
_sig('STORE_FNC', 'n', 'N', '-')
_sig('STOREP_F', 'f', 'p', '-')
_sig('STOREP_V', 'v', 'p', '-')
_sig('STOREP_S', 's', 'p', '-')
_sig('STOREP_ENT', 'e', 'p', '-')
_sig('STOREP_FLD', 'd', 'p', '-')
_sig('STOREP_FNC', 'n', 'p', '-')
_sig('NOT_F', 'f', '-', 'F')
_sig('NOT_V', 'v', '-', 'F')
_sig('NOT_S', 's', '-', 'F')
_sig('NOT_ENT', 'e', '-', 'F')
_sig('NOT_FNC', 'n', '-', 'F')
_sig('IF IFNOT', 'f', 'j', '-')
# CALL1 and up copy their first argument from b, CALL2 and up the second
# from c, 3 words each, into OFS_PARM0 and OFS_PARM1 (Raven's HCC).
_sig('CALL0', 'n', '-', '-')
_sig('CALL1', 'n', 'w', '-')
_sig('CALL2 CALL3 CALL4 CALL5 CALL6 CALL7 CALL8', 'n', 'w', 'w')
_sig('STATE', 'f', 'n', '-')
_sig('GOTO', 'j', '-', '-')
_sig('MULSTORE_F DIVSTORE_F ADDSTORE_F SUBSTORE_F BITSET BITCLR',
     'f', 'F', '-')
_sig('MULSTORE_V', 'f', 'V', '-')
_sig('ADDSTORE_V SUBSTORE_V', 'v', 'V', '-')
_sig('MULSTOREP_F DIVSTOREP_F ADDSTOREP_F SUBSTOREP_F', 'f', 'p', 'F')
_sig('MULSTOREP_V', 'f', 'p', 'V')
_sig('ADDSTOREP_V SUBSTOREP_V', 'v', 'p', 'V')
_sig('BITSETP BITCLRP', 'f', 'p', '-')
_sig('FETCH_GBL_F', 'A', 'f', 'F')
_sig('FETCH_GBL_V', 'A', 'f', 'V')
_sig('FETCH_GBL_S', 'A', 'f', 'S')
_sig('FETCH_GBL_E', 'A', 'f', 'E')
_sig('FETCH_GBL_FNC', 'A', 'f', 'N')
_sig('CSTATE CWSTATE', 'f', 'f', '-')
_sig('THINKTIME', 'e', 'f', '-')
_sig('RAND0', '-', '-', '-')
_sig('RAND1', 'f', '-', '-')
_sig('RAND2', 'f', 'f', '-')
_sig('RANDV0', '-', '-', '-')
_sig('RANDV1', 'v', '-', '-')
_sig('RANDV2', 'v', 'v', '-')
_sig('SWITCH_F', 'f', 'j', '-')
_sig('SWITCH_V', 'v', 'j', '-')
_sig('SWITCH_S', 's', 'j', '-')
_sig('SWITCH_E', 'e', 'j', '-')
_sig('SWITCH_FNC', 'n', 'j', '-')
_sig('CASE', 'f', 'j', '-')
_sig('CASERANGE', 'f', 'f', 'j')

# 'u': three words of a type the opcode does not say (RETURN, an argument
# whose callee is not known), each read as 'w'.
WIDTH = {'v': 3, 'V': 3, 'u': 3}


# diff --untyped-by-name: an untyped word's possible names (Image.alt_token).
# Characters no string repr, function or field name here contains.
ALT_OPEN, ALT_SEP, ALT_CLOSE = '⟦', ' ‖ ', '⟧'
ALT_RE = re.compile(ALT_OPEN + '(.*?)' + ALT_CLOSE)


def lines_match(x, y):
    """x == y, except that two alt tokens at the same place match when they
    share a reading (#774).  Everything outside the tokens must be equal."""
    if x == y:
        return True
    xa, ya = ALT_RE.split(x), ALT_RE.split(y)
    if len(xa) != len(ya):
        return False
    # split() puts the text between tokens at even indexes, the tokens' contents
    # at odd ones.
    for i, (s, t) in enumerate(zip(xa, ya)):
        if i % 2 == 0:
            if s != t:
                return False
        elif not set(s.split(ALT_SEP)) & set(t.split(ALT_SEP)):
            return False
    return True


def bodies_match(x, y):
    return x is not None and y is not None and len(x) == len(y) and \
        all(lines_match(s, t) for s, t in zip(x, y))


def renumbered_only(k, x, y, bo, bn):
    """Whether a diff entry (key, old lines, new lines) is renumbering alone:
    every line matches by name, and for a function, the record matches up to
    its hash and the bodies match by name."""
    if not x or not y or len(x) != len(y):
        return False
    if k.startswith('func '):
        fn = k.split(' ', 1)[1]
        # record: func NAME NUMPARMS SIZES LOCALS HASH -- all but the hash
        return all(s.rsplit(' ', 1)[0] == t.rsplit(' ', 1)[0]
                   for s, t in zip(x, y)) and bodies_match(bo.get(fn), bn.get(fn))
    return all(lines_match(s, t) for s, t in zip(x, y))


def f32(word):
    return struct.unpack('<f', struct.pack('<i', word))[0]


def fmt_float(word):
    x = f32(word)
    if x != x:
        return 'nan:%08x' % (word & 0xffffffff)
    return '%.9g' % x


class Image:
    def __init__(self, path, merge=False, loose_empty_strings=False,
                 untyped_by_name=False):
        self.merge = merge      # locals and temporaries as one class (diff)
        # Read an untyped word as every string, function and field it could
        # name (diff --untyped-by-name, #774); see alt_token.
        self.untyped_by_name = untyped_by_name
        # Read an empty string at any offset as 0 (diff --loose-empty-strings).
        # Only for comparing with a build whose "" sits elsewhere, such as
        # Raven's: otherwise a denormal float that happens to equal the
        # offset of an empty string would read the same as 0.
        self.loose_empty = loose_empty_strings
        self._array_names = None
        self.p = p = qcdis.Progs(path)
        self.path = path
        self.ops = [OPS[s[0]] if s[0] < len(OPS) else 'OP%d' % s[0]
                    for s in p.statements]
        bad = sorted(set(o for o in self.ops if o not in SIG))
        if bad:
            raise qcdis.ProgsError('%s: opcodes this tool has no operand '
                                   'types for: %s' % (path, ' '.join(bad)))
        self.gflags = {}
        self.allnames = {}
        for t, ofs, s in p.globaldefs:
            self.gflags.setdefault(ofs, t)
            self.allnames.setdefault(ofs, []).append(p.string(s))
        self.end_sys = next((ofs for _t, ofs, s in p.globaldefs
                             if p.string(s) == 'end_sys_globals'), RESERVED_OFS)
        # Every global word a statement writes.
        self.written = set()
        for (_op, a, b, c), nm in zip(p.statements, self.ops):
            for o, t in zip((a, b, c), SIG[nm]):
                if t.isupper() and t != 'A':
                    self.written.update(range(o, o + WIDTH.get(t, 1)))
        raw = p.buf[p.ofs_fn:p.ofs_fn + p.n_fn * 36]
        self.parm_size = [struct.unpack('<7i8B', raw[i * 36:i * 36 + 36])[7:]
                          for i in range(p.n_fn)]
        # A function's own storage starts at parm_start.  hcc before #739
        # wrote a locals count that could leave out the parameters (0 for
        # AddServerFlag(float)), so the span is at least the parameters.
        self.span = [max(fn[2], sum(self.parm_size[i][:fn[6]]))
                     for i, fn in enumerate(p.functions)]
        self.ranges = []        # (parm_start, end, function index)
        for i, fn in enumerate(p.functions):
            if fn[0] > 0 and self.span[i] > 0:
                self.ranges.append((fn[1], fn[1] + self.span[i], i))

    def unique_name(self, ofs, n):
        """-on names an initialised vector LCL+ but keeps its saved
        components' names (VEC_ORIGIN_x), so name it by those: two such
        vectors must not read alike."""
        if n != LOCAL_NAME:
            return n
        for other in self.allnames.get(ofs, ()):
            if other and other != LOCAL_NAME and not qcdis.is_immediate(other):
                return '%s@%s' % (n, other)
        return n

    def name(self, ofs):
        n = self.p.gname.get(ofs)
        if n is None or n == '' or qcdis.is_immediate(n):
            return None
        return n

    def is_variable(self, ofs, width=1):
        return any(self.gflags.get(o, 0) & DEF_SAVEGLOBAL
                   or o < self.end_sys or o in self.written
                   for o in range(ofs, ofs + width))

    def fname(self, index):
        n = self.p.func_name(index)
        if n is None:
            return 'fn?%d' % index
        if n.startswith(STAMP):
            return STAMP + '*'
        return n or 'null'

    def value(self, ofs, t):
        p = self.p
        w = p.gint(ofs)
        # hcc copies any one-word argument with STORE_F, so a "float" that
        # is a denormal is a string or function index: read it as 'w'.
        if t in 'fF' and not 0 < w < 0x800000:
            return fmt_float(w)
        # Each word as 'f', so a word that is really a string or function
        # index (storage a vector shares with one) reads as that.
        if t in 'vV':
            return "'%s %s %s'" % tuple(self.value(ofs + i, 'f')
                                        for i in range(3))
        # The engine reads string 0 as "" (NOT_S, EQ_S compare text), so
        # an empty string reads the same at any offset.
        if t in 'sS':
            return repr(p.string(w)) if w else "''"
        if t in 'dD':
            return '.' + p.fname.get(w, 'fld?%d' % w)
        if t in 'nN':
            return self.fname(w) + '()'
        if t in 'eE':
            return 'ent:%d' % w
        if t in 'pP':
            return 'ptr:%d' % w
        if t == 'u':
            return '<%s>' % '|'.join(self.value(ofs + i, 'w') for i in range(3))
        # 'w': a word whose type the opcode does not say.  No
        # float constant is a denormal, so a small nonzero word is a string
        # or a function.
        if w == 0:
            return '0'
        if 0 < w < 0x800000 and self.untyped_by_name:
            return self.alt_token(w)
        if 0 < w < 0x800000:
            if w < p.n_str and p.buf[p.ofs_str + w - 1] == 0:
                if not p.string(w) and self.loose_empty:
                    return '0'
                return repr(p.string(w))
            return self.fname(w) + '()'
        return fmt_float(w)

    def alt_token(self, w):
        """An untyped small word as every name it could be (#774).

        STORE_F copies field offsets, function indexes and string offsets
        alike, and nothing in the image says which one a word is.  Read by
        number, a word means a different name whenever the function table
        or the string pool is renumbered, so one function inserted or
        removed makes every function holding such a word "differ" (41 hw and
        45 siege records against Raven's 0.15; 10 when BadBackpackDump went).
        This lists them all, ALT_OPEN fn:..|fld:..|str:.. ALT_CLOSE, and
        bodies_match counts two such tokens equal when they share one.  The
        raw number is left out on purpose: it is what renumbering changes."""
        p = self.p
        alts = []
        if w < p.n_str and p.buf[p.ofs_str + w - 1] == 0:
            s = p.string(w)
            alts.append('str:0' if not s and self.loose_empty else 'str:' + repr(s))
        if w < p.n_fn:
            alts.append('fn:' + self.fname(w))
        if w in p.fname:
            alts.append('fld:.' + p.fname[w])
        if not alts:
            return fmt_float(w)
        return ALT_OPEN + ALT_SEP.join(sorted(alts)) + ALT_CLOSE

    def call_sig(self, a, sig):
        """The argument in b or c of a call is read as a vector or one word
        when the call names its callee and the callee's parameter size says
        which; otherwise (a function pointer, a varargs builtin) as all
        three words the engine copies."""
        sizes = None
        if not (self.is_variable(a) or self.name(a) == LOCAL_NAME):
            callee = self.p.gint(a)
            if 0 < callee < self.p.n_fn:
                sizes = self.parm_size[callee]
        out = [sig[0]]
        for i, t in enumerate(sig[1:]):
            if t == 'w':
                size = sizes[i] if sizes else 0
                t = 'v' if size == 3 else 'w' if size == 1 else 'u'
            out.append(t)
        return tuple(out)

    def body(self, fi):
        """The normalized statements of function index fi."""
        p = self.p
        first, parm_start = p.functions[fi][:2]
        locals_ = self.span[fi]
        psize = sum(self.parm_size[fi][:p.functions[fi][6]])
        limit = min(p.n_st, p._end_of(first))
        blocks = {'L': {}, 'T': {}, 'S': {}}    # word -> (block number, index)
        count = {'L': 0, 'T': 0, 'S': 0}

        def block(cls, ofs, width):
            m = blocks[cls]
            if ofs not in m:
                k = count[cls]
                count[cls] += 1
                for i in range(width):
                    m.setdefault(ofs + i, (k, i))
            k, i = m[ofs]
            name = '%s%d.%d' % (cls, k, i)
            # A vector whose other two words belong to some other block
            # shares storage with it; spell that out, or two builds that
            # overlap differently would read the same.
            for j in range(1, width):
                if m.get(ofs + j) != (k, i + j):
                    if ofs + j not in m:
                        m[ofs + j] = (count[cls], 0)
                        count[cls] += 1
                    name += '[%d:%s%d.%d]' % ((j, cls) + m[ofs + j])
            return name

        seen_init = set()

        def with_init(tok, ofs, t):
            # A storage operand also carries the initial value of its words
            # the first time the function names it: hcc stores a local's
            # initializer and a shared -oi literal only as that value, and
            # -on gives the literal's vector the name LCL+, which says
            # nothing.  Later mentions read the same words.
            words = range(ofs, ofs + WIDTH.get(t, 1))
            if all(o in seen_init for o in words):
                return tok
            seen_init.update(words)
            return '%s=%s' % (tok, self.value(ofs, t.lower()))

        def operand(ofs, t):
            tok = raw_operand(ofs, t)
            if tok is None or tok[0] not in 'LTSGX' or tok[1] not in '0123456789:':
                return tok
            return with_init(tok, ofs, t)

        def raw_operand(ofs, t):
            if t == '-':
                return None
            if t == 'j':
                return '%+d' % p.jump(ofs)
            if t == 'A':
                return 'A:' + self.array_name(ofs)
            # A 'u' operand is classified, and numbered, by its first word;
            # its value and initial value still cover all three.
            width = 1 if t == 'u' else WIDTH.get(t, 1)
            if ofs < RESERVED_OFS:
                return 'R%d' % ofs
            # hcc interleaves immediates with locals, so the locals span
            # (wider since #739) can cover a constant: no statement writes
            # one, and it reads as its value below.
            if parm_start <= ofs < parm_start + locals_ and (
                    ofs - parm_start < psize or self.is_variable(ofs, width)):
                rel = ofs - parm_start
                if rel < psize:
                    return 'P%d' % rel
                return block('S' if self.merge else 'L', ofs, width)
            n = self.name(ofs)
            if n == LOCAL_NAME and self.is_variable(ofs, width):
                for lo, hi, owner in self.ranges:
                    if lo <= ofs < hi:
                        return 'X:%s+%d' % (self.fname(owner), ofs - lo)
            if self.is_variable(ofs, width):
                if n is not None:
                    return 'G:' + self.unique_name(ofs, n)
                return block('S' if self.merge else 'T', ofs, width)
            return self.value(ofs, t)

        out = []
        for pc in range(first, limit):
            _op, a, b, c = p.statements[pc]
            nm = self.ops[pc]
            sig = SIG[nm]
            if nm.startswith('CALL') and nm != 'CALL0':
                sig = self.call_sig(a, sig)
            ops = [operand(o, t) for o, t in zip((a, b, c), sig)]
            out.append(' '.join([nm] + [x for x in ops if x is not None]))
            if nm in ('DONE', 'RETURN') and (pc + 1 >= limit
                                             or pc + 1 in p.func_starts()):
                break
        return out

    def array_name(self, ofs):
        """A named array by its name; one -on left unnamed (LCL+) by the
        first function that indexes it, and its place among that function's
        arrays, which no renumbering moves."""
        n = self.name(ofs)
        if n and n != LOCAL_NAME:
            return n
        if self._array_names is None:
            starts = sorted((fn[0], i) for i, fn in enumerate(self.p.functions)
                            if fn[0] > 0)
            names, seen = {}, {}
            for first, i in starts:
                for pc in range(first, self.p._end_of(first)):
                    if self.ops[pc].startswith('FETCH_GBL_'):
                        a = self.p.statements[pc][1]
                        if a not in names:
                            k = seen.get(i, 0)
                            seen[i] = k + 1
                            names[a] = '%s[%d]' % (self.fname(i), k)
            self._array_names = names
        return self._array_names.get(ofs, 'g?')

    def arrays(self):
        """Contents of every global an indexed read reaches."""
        p = self.p
        seen = {}
        for (_op, a, _b, _c), nm in zip(p.statements, self.ops):
            if nm.startswith('FETCH_GBL_'):
                seen.setdefault(a, 'v' if nm == 'FETCH_GBL_V' else
                                {'F': 'f', 'S': 's', 'E': 'e', 'FNC': 'n'}
                                [nm[len('FETCH_GBL_'):]])
        out = []
        for a, t in sorted(seen.items()):
            n = p.gint(a - 1) + 1
            w = WIDTH.get(t, 1)
            vals = [self.value(a + i * w, t) for i in range(max(0, min(n, 4096)))]
            out.append('array %s %s %d %s' % (self.array_name(a), t, n,
                                               ' '.join(vals)))
        return out

    def records(self):
        """Every baseline line, sorted, and each function's body."""
        p = self.p
        lines = ['progs version %d crc %d entityfields %d'
                 % (p.version, p.crc, p.entityfields)]
        for t, ofs, s in p.fielddefs:
            lines.append('field %d %s %s' % (ofs, qcdis.TYPES[t & 7]
                                             if (t & 7) < 8 else t,
                                             p.string(s)))
        seen = set()
        for t, ofs, s in p.globaldefs:
            n = p.string(s)
            if (not n or n == LOCAL_NAME or qcdis.is_immediate(n)
                    or (n, ofs) in seen):
                continue
            seen.add((n, ofs))
            base = t & ~DEF_SAVEGLOBAL
            if base in (qcdis.T_FUNCTION, 5):  # functions, fields: by name
                continue
            if not (t & DEF_SAVEGLOBAL or ofs < self.end_sys):
                continue
            tc = {1: 's', 2: 'f', 3: 'v', 4: 'e'}.get(base, 'w')
            init = self.value(ofs, tc) if tc != 'e' else 'ent:%d' % p.gint(ofs)
            lines.append('global %s %s %s' % (n, qcdis.TYPES[base & 7], init))
        lines += self.arrays()
        bodies = {}
        names = {}
        for i, fn in enumerate(p.functions):
            if i == 0:
                continue
            n = self.fname(i)
            names[n] = names.get(n, 0) + 1
            if names[n] > 1:
                n = '%s#%d' % (n, names[n])
            sizes = ','.join(str(x) for x in self.parm_size[i][:fn[6]])
            if fn[0] < 0:
                lines.append('builtin %s %d #%d' % (n, fn[6], -fn[0]))
                continue
            body = self.body(i)
            bodies[n] = body
            h = hashlib.sha256('\n'.join(body).encode('utf-8')).hexdigest()
            lines.append('func %s %d %s L%d %s' % (n, fn[6], sizes or '-',
                                                    fn[2], h[:16]))
        return sorted(lines), bodies


def keyed(lines):
    """Map each baseline line to a key, so a report can say what moved."""
    out = {}
    for ln in lines:
        w = ln.split(' ')
        key = ' '.join(w[:2]) if w[0] in ('func', 'builtin', 'global', 'array') \
            else ' '.join(w[:3]) if w[0] == 'field' else w[0]
        out.setdefault(key, []).append(ln)
    return out


def compare(old, new):
    """Lines (key, old, new) where the two record lists differ."""
    a, b = keyed(old), keyed(new)
    out = []
    for k in sorted(set(a) | set(b)):
        if a.get(k) != b.get(k):
            out.append((k, a.get(k), b.get(k)))
    return out


HEADER = """\
# What gamecode/hc/{tree} compiles to, function by function (#767).
#
# DO NOT REGENERATE WITHOUT THE MAINTAINER'S SIGN-OFF.  HexenWorld game code
# is frozen for server compatibility.  If the gamecode build fails on this
# file, the change made {tree} do something else: revert it, or get the
# maintainer's agreement and record why in gamecode/README.  To regenerate:
#   python3 tools/hw_freeze.py write <out>/{tree}/hwprogs.dat gamecode/fieldsets/{tree}.frozen
# Comment-only and stamp-only edits leave this file as it is.
"""


def read_baseline(path):
    with open(path, encoding='utf-8') as f:
        return [ln.rstrip('\n') for ln in f if ln.strip() and not ln.startswith('#')]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    c = sub.add_parser('check')
    c.add_argument('progs')
    c.add_argument('baseline')
    w = sub.add_parser('write')
    w.add_argument('progs')
    w.add_argument('baseline')
    w.add_argument('--tree', help='tree name for the header (default: the '
                   'baseline file name without .frozen)')
    d = sub.add_parser('diff')
    d.add_argument('old')
    d.add_argument('new')
    d.add_argument('functions', nargs='*')
    d.add_argument('--brief', action='store_true',
                   help='list what differs, without the bodies')
    d.add_argument('--loose-empty-strings', action='store_true',
                   help='read an empty string at any offset as 0, for '
                   'comparing with a build whose "" is elsewhere (Raven\'s)')
    d.add_argument('--merge-storage', action='store_true',
                   help='number locals and temporaries as one class, to see '
                   'through hcc moving a temporary into the locals (#739)')
    d.add_argument('--untyped-by-name', action='store_true',
                   help='compare an untyped word (a field offset, function or '
                   'string index copied with STORE_F) by every name it could '
                   'be, not by number, so a renumbered function table or '
                   'string pool is not a difference (#774)')
    u = sub.add_parser('dump')
    u.add_argument('progs')
    u.add_argument('functions', nargs='+')
    a = ap.parse_args(argv)

    try:
        if a.cmd == 'check':
            got, _ = Image(a.progs).records()
            try:
                want = read_baseline(a.baseline)
            except OSError as e:
                print('hw_freeze: %s' % e, file=sys.stderr)
                return 2
            diffs = compare(want, got)
            if not diffs:
                print('hw_freeze: %s matches %s (%d records)'
                      % (a.progs, a.baseline, len(got)))
                return 0
            print('hw_freeze: %s no longer does what %s records.  HexenWorld '
                  'game code is frozen (#767); revert the change, or see the '
                  'header of %s.' % (a.progs, a.baseline, a.baseline),
                  file=sys.stderr)
            for k, x, y in diffs:
                print('  %s\n    baseline: %s\n    build:    %s'
                      % (k, ' | '.join(x or ['(absent)']),
                         ' | '.join(y or ['(absent)'])), file=sys.stderr)
            print('To see the code: python3 tools/hw_freeze.py diff '
                  'OLD.dat %s FUNC, with OLD.dat from a build of the last '
                  'commit that passed.' % a.progs, file=sys.stderr)
            return 1

        if a.cmd == 'write':
            got, _ = Image(a.progs).records()
            tree = a.tree or os.path.basename(a.baseline).split('.')[0]
            with open(a.baseline, 'w', encoding='utf-8') as f:
                f.write(HEADER.format(tree=tree))
                f.write('\n'.join(got) + '\n')
            print('hw_freeze: wrote %d records to %s' % (len(got), a.baseline))
            return 0

        if a.cmd == 'diff':
            old = Image(a.old, a.merge_storage, a.loose_empty_strings,
                        a.untyped_by_name)
            new = Image(a.new, a.merge_storage, a.loose_empty_strings,
                        a.untyped_by_name)
            ro, bo = old.records()
            rn, bn = new.records()
            diffs = compare(ro, rn)
            if a.untyped_by_name:
                diffs = [(k, x, y) for k, x, y in diffs
                         if not renumbered_only(k, x, y, bo, bn)]
            names = set(a.functions)
            for k, x, y in diffs:
                if names and k.split(' ', 1)[-1] not in names:
                    continue
                print('%s\n  old: %s\n  new: %s' % (k, ' | '.join(x or ['(absent)']),
                                                    ' | '.join(y or ['(absent)'])))
                fn = k.split(' ', 1)[1] if k.startswith('func ') else None
                if fn and not a.brief:
                    sys.stdout.write('\n'.join(difflib.unified_diff(
                        bo.get(fn, []), bn.get(fn, []), 'old/' + fn, 'new/' + fn,
                        lineterm='', n=3)) + '\n')
            for fn in a.functions:
                if bo.get(fn) == bn.get(fn) and fn in bo:
                    print('func %s: identical (%d statements)' % (fn, len(bo[fn])))
            print('%d records differ' % len(diffs))
            return 1 if diffs else 0

        if a.cmd == 'dump':
            _, bodies = Image(a.progs).records()
            for fn in a.functions:
                print('; %s' % fn)
                print('\n'.join(bodies.get(fn, ['<no function>'])))
            return 0
    except (OSError, qcdis.ProgsError) as e:
        print('hw_freeze: %s' % e, file=sys.stderr)
        return 2
    return 2


if __name__ == '__main__':
    sys.exit(main())
