#!/usr/bin/env python3
"""hcc must keep a call's result when a second call follows it (#731).

A call leaves its result in the single OFS_RETURN global, and the random
opcodes write it too.  hcc handed that result on by naming OFS_RETURN, so
in "f(a) + g(b)" both operands read g's result, and the same went for
comparisons, && and ||, a call's first two arguments, random(lo, hi) and
thinktime.  A call in a later argument also overwrote the third and later
arguments, already stored in their parameter globals.  When the two calls
returned different types, the second one's type picked the opcode.

A function's saved range, the globals EnterFunction pushes and
LeaveFunction pops, also ran only up to its last "local", so a recursive
call overwrote the caller's parameters and the temporaries it held across
the call (#735).  The interpreter saves and restores that range as the
engine does, so the recursive cases check it.

This test compiles each case in tools/hcc_two_calls/cases.hc on its own,
runs its test() function in a small interpreter of the engine's opcodes
(pr_exec.c: the OP_CALLn argument copies, EnterFunction's parameter copy
and local save, OP_RETURN), and compares the result with the case's
expected value.  The interpreter's random() always draws 0.25 so results
are exact.  Running the code rather than matching statement patterns means
any correct way of compiling a case passes.

The same harness checks two constructs jsHexen2-progs uses (#731).  A
parameter or local of a field type (".float fld") holds the field passed
to it, where hcc gave each one an entity field of its own, so a case can
pin the image's entity field count ("fields N").  And a doubled backslash
in a string is one backslash: a case can pin the bytes of the string its
test() returns ("bytes HEX"), or require that it does not compile
("error").

The compilers put most temporaries in a pool of globals every function
shares (#741).  Each case is compiled twice, normally and with -noot (a
global per temporary, as before), both must pass, and
tools/hcc_share_check.py must find the two images moving the same values.
The interpreter writes vector results word by word in the engine's order,
so a result placed over an operand it still reads goes wrong here as it
would in the engine.

Four older miscompiles (#742) have cases here too: a global string
initialised in its declaration, the "= #1" builtin form, dhcc's "alias",
and a parameter or local named like a same-typed global.  That last is
still the global, as Raven's compiler had it (kept so existing source
compiles as before), so the compiler must warn: a case can require a
warning naming a definition ("warns NAME").  Such a parameter still takes
its slot, or later parameters shift, and a vector whose component name is
taken is refused (jsHexen2-hcc's e89afbc found the shift).

RETURN and the OP_CALLn argument copies read three words whatever the
operand's type, so the interpreter refuses one that runs past the globals
(jsHexen2-hcc's a708f3b; hcc's ReserveGlobalTail, #120, pads for it).

An assignment's value is the value assigned, even when a later argument
or operand writes its variable again (#782, the asg_* cases), and an
assignment in a precache call still puts its name in files.dat.

Usage:
  test_hcc_two_calls.py COMPILER [--dhcc]

--dhcc skips the cases that use syntax only hcc has, and runs those
marked dhcc-only.
"""

from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from qcdis import OPS, Progs  # noqa: E402
import hcc_share_check  # noqa: E402

CASES = ROOT / "tools/hcc_two_calls/cases.hc"
OP = {name: i for i, name in enumerate(OPS)}
OFS_RETURN = 1
OFS_PARM0 = 4
RANDOM = 0.25
CASE_RE = re.compile(r"^// case (\w+): expect (?:(error)|bytes ([0-9a-f]+)|"
                     r"(think (-?[\d.]+) )?(-?[\d.]+))"
                     r"(?: fields (\d+))?(?: warns (\w+))?"
                     r"(?: with (-[\w,-]+))?"
                     r"(?: (hcc-only|dhcc-only))?\s*$")
# An entity field pointer (OP_ADDRESS) as the interpreter encodes it.
PTR_SHIFT = 16


def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


class VMError(Exception):
    pass


class VM:
    """Just enough of pr_exec.c to run the cases.

    An entity is its number and its fields live in self.ents, so OP_LOAD_*,
    OP_ADDRESS and OP_STOREP_* read and write (entity, field offset) as
    pr_exec.c does, without an edict block.
    """

    def __init__(self, progs):
        self.p = progs
        self.g = list(struct.unpack("<%di" % progs.n_gl, progs.globals))
        self.parms = []
        for i in range(progs.n_fn):
            o = progs.ofs_fn + i * 36
            rec = struct.unpack("<7i8B", progs.buf[o:o + 36])
            self.parms.append((rec[6], rec[7:15]))
        self.thinks = []
        self.ents = {}
        self.world_is_readonly = False

    def ent(self, e, fld):
        if not 0 <= fld < self.p.entityfields:
            raise VMError("field offset %d outside %d entity fields"
                          % (fld, self.p.entityfields))
        return (e, fld)

    def f(self, o):
        return struct.unpack("<f", struct.pack("<i", self.g[o]))[0]

    def setf(self, o, v):
        self.g[o] = struct.unpack("<i", struct.pack("<f", v))[0]

    def cstate(self, start, end):
        """OP_CSTATE, the [++ a .. b] frame cycle: needs the frame and
        think fields by name, which a subclass knows."""
        raise VMError("opcode CSTATE is not implemented")

    def v(self, o):
        return [self.f(o + i) for i in range(3)]

    def setv(self, o, v):
        for i in range(3):
            self.setf(o + i, v[i])

    def s(self, o):
        return self.p.string(self.g[o])

    def wide(self, pc, o):
        """RETURN and the OP_CALLn argument copies read three words
        whatever the type; a slice past the end would quietly shorten."""
        if not 0 <= o <= len(self.g) - 3:
            raise VMError("statement %d reads globals %d..%d of %d"
                          % (pc, o, o + 2, len(self.g)))

    def builtin(self, num):
        if num == 1:                    # entity(float n) num_ent
            self.g[OFS_RETURN] = int(self.f(OFS_PARM0))
            return
        raise VMError("builtin #%d is not implemented" % num)

    def call(self, fnum, depth=0):
        """Run function `fnum` with its parameters already in OFS_PARMn."""
        if depth > 32:
            raise VMError("call depth")
        if not 0 < fnum < self.p.n_fn:
            raise VMError("bad function %d" % fnum)
        first, parm_start, locals_ = self.p.functions[fnum][:3]
        if first < 0:
            self.builtin(-first)
            return
        saved = self.g[parm_start:parm_start + locals_]
        numparms, sizes = self.parms[fnum]
        o = parm_start
        for i in range(numparms):
            for j in range(sizes[i]):
                self.g[o] = self.g[OFS_PARM0 + i * 3 + j]
                o += 1
        try:
            self.run(first, depth)
        finally:
            self.g[parm_start:parm_start + locals_] = saved

    def run(self, pc, depth):
        jump = self.p.jump
        switch = None
        for _ in range(100000):
            op, a, b, c = self.p.statements[pc]
            n = OPS[op] if op < len(OPS) else "OP%d" % op
            f, setf, v, setv = self.f, self.setf, self.v, self.setv
            pc += 1
            if n in ("RETURN", "DONE"):
                self.wide(pc - 1, a)
                self.g[OFS_RETURN:OFS_RETURN + 3] = self.g[a:a + 3]
                return
            if n.startswith("CALL"):
                argc = int(n[4:])
                for o in (b, c)[:argc]:
                    self.wide(pc - 1, o)
                if argc >= 2:
                    self.g[OFS_PARM0 + 3:OFS_PARM0 + 6] = self.g[c:c + 3]
                if argc >= 1:
                    self.g[OFS_PARM0:OFS_PARM0 + 3] = self.g[b:b + 3]
                self.call(self.g[a], depth + 1)
            elif n in ("STORE_F", "STORE_S", "STORE_ENT", "STORE_FLD",
                       "STORE_FNC"):
                self.g[b] = self.g[a]
            elif n == "STORE_V":
                self.g[b:b + 3] = self.g[a:a + 3]
            elif n in ("LOAD_F", "LOAD_S", "LOAD_ENT", "LOAD_FLD",
                       "LOAD_FNC"):
                self.g[c] = self.ents.get(self.ent(self.g[a], self.g[b]), 0)
            elif n == "LOAD_V":
                for i in range(3):
                    self.g[c + i] = self.ents.get(
                        self.ent(self.g[a], self.g[b] + i), 0)
            # hcc's array read; the word before the array is its last
            # index, as pr_exec.c checks it.
            elif n in ("FETCH_GBL_F", "FETCH_GBL_S", "FETCH_GBL_E",
                       "FETCH_GBL_FNC"):
                i = int(f(b))
                if not 0 <= i <= self.g[a - 1]:
                    raise VMError("array index %d out of bounds" % i)
                self.g[c] = self.g[a + i]
            elif n == "ADDRESS":
                self.ent(self.g[a], self.g[b])
                # pr_exec.c refuses this once the server is running.
                if self.g[a] == 0 and self.world_is_readonly:
                    raise VMError("assignment to world entity")
                self.g[c] = (self.g[a] << PTR_SHIFT) | self.g[b]
            elif n in ("STOREP_F", "STOREP_S", "STOREP_ENT", "STOREP_FLD",
                       "STOREP_FNC", "STOREP_V"):
                ptr = self.g[b]
                e, fld = ptr >> PTR_SHIFT, ptr & ((1 << PTR_SHIFT) - 1)
                for i in range(3 if n == "STOREP_V" else 1):
                    self.ents[self.ent(e, fld + i)] = self.g[a + i]
            # e.f op= f, as pr_exec.c: the result also goes to c.
            elif n in ("ADDSTOREP_F", "SUBSTOREP_F", "DIVSTOREP_F"):
                ptr = self.g[b]
                key = self.ent(ptr >> PTR_SHIFT, ptr & ((1 << PTR_SHIFT) - 1))
                old = struct.unpack("<f", struct.pack(
                    "<i", self.ents.get(key, 0)))[0]
                new = f32({"ADDSTOREP_F": old + f(a), "SUBSTOREP_F": old - f(a),
                           "DIVSTOREP_F": old / f(a)}[n])
                self.ents[key] = struct.unpack("<i", struct.pack("<f", new))[0]
                setf(c, new)
            elif n == "ADDSTOREP_V":
                ptr = self.g[b]
                for i in range(3):
                    key = self.ent(ptr >> PTR_SHIFT, (ptr & ((1 << PTR_SHIFT) - 1)) + i)
                    old = struct.unpack("<f", struct.pack("<i", self.ents.get(key, 0)))[0]
                    setf(c + i, old + f(a + i))
                    self.ents[key] = self.g[c + i]
            # f op= f on a global: b is the target, no result.
            elif n in ("ADDSTORE_F", "SUBSTORE_F"):
                setf(b, f32(f(b) + f(a) if n == "ADDSTORE_F" else f(b) - f(a)))
            elif n in ("MULSTORE_F", "DIVSTORE_F"):
                setf(b, f32(f(b) * f(a) if n == "MULSTORE_F" else f(b) / f(a)))
            # v op= v and v *= f, word by word as pr_exec.c.
            elif n in ("ADDSTORE_V", "SUBSTORE_V"):
                for i in range(3):
                    setf(b + i, f32(f(b + i) + f(a + i) if n == "ADDSTORE_V"
                                    else f(b + i) - f(a + i)))
            elif n == "MULSTORE_V":
                for i in range(3):
                    setf(b + i, f32(f(b + i) * f(a)))
            elif n in ("EQ_E", "NE_E"):
                setf(c, float((self.g[a] == self.g[b]) == (n == "EQ_E")))
            elif n in ("EQ_FNC", "NE_FNC"):
                setf(c, float((self.g[a] == self.g[b]) == (n == "EQ_FNC")))
            # x (+) f and x (-) f: b is the target, no result.
            elif n in ("BITSET", "BITCLR"):
                x, m = int(f(b)), int(f(a))
                setf(b, float(x | m if n == "BITSET" else x & ~m))
            elif n in ("BITSETP", "BITCLRP"):
                ptr = self.g[b]
                key = self.ent(ptr >> PTR_SHIFT, ptr & ((1 << PTR_SHIFT) - 1))
                x = int(struct.unpack("<f", struct.pack(
                    "<i", self.ents.get(key, 0)))[0])
                m = int(f(a))
                self.ents[key] = struct.unpack("<i", struct.pack(
                    "<f", float(x | m if n == "BITSETP" else x & ~m)))[0]
            elif n == "ADD_F":
                setf(c, f32(f(a) + f(b)))
            elif n == "SUB_F":
                setf(c, f32(f(a) - f(b)))
            elif n == "MUL_F":
                setf(c, f32(f(a) * f(b)))
            elif n == "DIV_F":
                setf(c, f32(f(a) / f(b)))
            # Word by word, in the engine's order, so a result that
            # overlaps an operand reads what it has already written.
            elif n == "ADD_V":
                for i in range(3):
                    setf(c + i, f32(f(a + i) + f(b + i)))
            elif n == "SUB_V":
                for i in range(3):
                    setf(c + i, f32(f(a + i) - f(b + i)))
            elif n == "MUL_V":
                setf(c, f32(sum(x * y for x, y in zip(v(a), v(b)))))
            elif n == "MUL_FV":
                for i in range(3):
                    setf(c + i, f32(f(a) * f(b + i)))
            elif n == "MUL_VF":
                for i in range(3):
                    setf(c + i, f32(f(b) * f(a + i)))
            elif n == "BITOR":
                setf(c, float(int(f(a)) | int(f(b))))
            elif n == "BITAND":
                setf(c, float(int(f(a)) & int(f(b))))
            elif n == "AND":
                setf(c, float(bool(f(a)) and bool(f(b))))
            elif n == "OR":
                setf(c, float(bool(f(a)) or bool(f(b))))
            elif n in ("EQ_F", "NE_F", "LT", "GT", "LE", "GE"):
                x, y = f(a), f(b)
                setf(c, float({"EQ_F": x == y, "NE_F": x != y, "LT": x < y,
                               "GT": x > y, "LE": x <= y, "GE": x >= y}[n]))
            elif n in ("EQ_V", "NE_V"):
                setf(c, float((v(a) == v(b)) == (n == "EQ_V")))
            elif n in ("EQ_S", "NE_S"):
                setf(c, float((self.s(a) == self.s(b)) == (n == "EQ_S")))
            elif n == "NOT_F":
                setf(c, float(not f(a)))
            elif n == "NOT_V":
                setf(c, float(not any(v(a))))
            elif n in ("NOT_ENT", "NOT_FNC"):
                # pr_exec.c: an entity is false when it is world (0), a
                # function when it is null (0); both are raw ints here.
                setf(c, float(self.g[a] == 0))
            elif n == "SWITCH_F":
                switch = f(a)
                pc += jump(b) - 1
            elif n == "CASE":
                if switch is None:
                    raise VMError("CASE without SWITCH_F")
                if switch == f(a):
                    pc += jump(b) - 1
            elif n == "CASERANGE":
                if switch is None:
                    raise VMError("CASERANGE without SWITCH_F")
                if f(a) <= switch <= f(b):
                    pc += jump(c) - 1
            elif n in ("IF", "IFNOT"):
                if bool(self.g[a]) == (n == "IF"):
                    pc += jump(b) - 1
            elif n == "GOTO":
                pc += jump(a) - 1
            elif n == "RAND0":
                setf(OFS_RETURN, RANDOM)
            elif n == "RAND1":
                setf(OFS_RETURN, f32(RANDOM * f(a)))
            elif n == "RAND2":
                lo, hi = sorted((f(a), f(b)))
                setf(OFS_RETURN, f32(lo + RANDOM * (hi - lo)))
            elif n == "RANDV0":
                setv(OFS_RETURN, [RANDOM] * 3)
            elif n == "RANDV1":
                setv(OFS_RETURN, [f32(RANDOM * x) for x in v(a)])
            elif n == "RANDV2":
                setv(OFS_RETURN, [f32(min(x, y) + RANDOM * abs(y - x))
                                  for x, y in zip(v(a), v(b))])
            elif n == "THINKTIME":
                self.thinks.append((self.g[a], f(b)))
            elif n == "CSTATE":
                self.cstate(f(a), f(b))
            else:
                raise VMError("opcode %s is not implemented" % n)
        raise VMError("runaway loop")


def parse_cases():
    text = CASES.read_text().splitlines(keepends=True)
    prelude, cases, cur = [], [], None
    for line in text:
        m = CASE_RE.match(line)
        if m:
            cur = {"name": m.group(1),
                   "error": bool(m.group(2)),
                   "bytes": bytes.fromhex(m.group(3)) if m.group(3)
                   else None,
                   "think": float(m.group(5)) if m.group(4) else None,
                   "expect": float(m.group(6)) if m.group(6) else None,
                   "fields": int(m.group(7)) if m.group(7) else None,
                   "warns": m.group(8),
                   "flags": m.group(9).split(",") if m.group(9) else [],
                   "only": m.group(10), "src": []}
            cases.append(cur)
        elif line.startswith("// case "):
            sys.exit("FAIL: malformed case header: %s" % line.strip())
        elif cur is None:
            prelude.append(line)
        else:
            cur["src"].append(line)
    if len(cases) < 20:
        sys.exit("FAIL: parsed only %d cases from %s" % (len(cases), CASES))
    return "".join(prelude), cases


def run_case(compiler, prelude, case, work):
    """Run the case as compiled, then with -noot, which gives every
    temporary a global of its own (#741).  Both must pass, and the two
    images must move the same values (tools/hcc_share_check.py)."""
    err = run_one(compiler, prelude, case, work, "", [])
    if err is not None:
        return err
    err = run_one(compiler, prelude, case, work, "_noot", ["-noot"])
    if err is not None:
        return "with -noot: " + err
    if case["error"]:
        return None
    shared = Path(work) / ("%s.dat" % case["name"])
    own = Path(work) / ("%s_noot.dat" % case["name"])
    errs, _ = hcc_share_check.check(str(own), str(shared))
    if errs:
        return "shared temporaries change the code: " + errs[0]
    return None


def run_one(compiler, prelude, case, work, tag, flags):
    name = case["name"] + tag
    src = Path(work) / name
    src.mkdir()
    (src / "progs.src").write_text("../%s.dat\n\ncase.hc\n" % name)
    (src / "case.hc").write_text(prelude + "".join(case["src"]))
    out = Path(work) / ("%s.dat" % name)
    r = subprocess.run([compiler, "-src", str(src)] + case["flags"] + flags,
                       capture_output=True, text=True)
    if case["error"]:
        if r.returncode != 0 and not out.exists():
            return None
        return "compiles, but must be rejected"
    if r.returncode != 0 or not out.exists():
        log = (r.stdout + r.stderr).strip().splitlines()
        errors = [l for l in log if re.search(r"\(\d+\) :", l)] or log[-3:]
        return "does not compile: " + " | ".join(errors)[:200]
    if case["warns"] and not re.search(r": warning : .*'%s'" % case["warns"],
                                       r.stdout + r.stderr):
        return "no warning naming '%s'" % case["warns"]
    progs = Progs(str(out))
    if case["fields"] is not None and progs.entityfields != case["fields"]:
        names = sorted(progs.string(s) for _, _, s in progs.fielddefs)
        return "%d entity fields, want %d (field defs: %s)" % (
            progs.entityfields, case["fields"], " ".join(n for n in names if n))
    vm = VM(progs)
    fnum = progs.funcbyname.get("test")
    if fnum is None:
        return "no test() in the image"
    try:
        vm.call(fnum)
    except VMError as e:
        return "interpreter: %s" % e
    if case["think"] is not None:
        want = [(int(case["think"]), case["expect"])]
        if vm.thinks != want:
            return "thinktime %r, want %r" % (vm.thinks, want)
        return None
    if case["bytes"] is not None:
        s = vm.g[OFS_RETURN]
        if not 0 <= s < progs.n_str:
            return "returned string offset %d is outside the pool" % s
        start = progs.ofs_str + s
        got = progs.buf[start:progs.buf.index(b"\0", start)]
        if got != case["bytes"]:
            return "returned string %s, want %s" % (got.hex(),
                                                    case["bytes"].hex())
        return None
    got = vm.f(OFS_RETURN)
    if abs(got - case["expect"]) > 1e-3:
        return "returned %g, want %g" % (got, case["expect"])
    return None


# progdefs.h (the engine's globalvars_t/entvars_t) and the CRC stored in
# the image must not change when a function with field-typed parameters
# comes before end_sys_fields: those parameters are no entity fields.
PROGDEFS_HEAD = "entity self;\nvoid end_sys_globals;\n.float health;\n"
PROGDEFS_TAIL = (".vector origin;\n.float armor;\n.string netname;\n"
                 "void end_sys_fields;\n")
PROGDEFS_FUNCS = (
    "float(entity e, .vector vf) peek = { return 0; };\n",
    "float(entity e, .float f) peekf = { local .vector lv; return 0; };\n",
)


def compile_progdefs(compiler, work, name, src_text):
    src = Path(work) / name
    src.mkdir()
    (src / "progs.src").write_text("../%s.dat\n\ncase.hc\n" % name)
    (src / "case.hc").write_text(src_text)
    out = Path(work) / ("%s.dat" % name)
    r = subprocess.run([compiler, "-src", str(src)], capture_output=True,
                       text=True)
    if r.returncode != 0 or not out.exists():
        return None, "does not compile: " + (r.stdout + r.stderr)[-200:]
    return ((src / "progdefs.h").read_text(), Progs(str(out)).crc), None


def check_progdefs(compiler, work):
    want, err = compile_progdefs(compiler, work, "pd_plain",
                                 PROGDEFS_HEAD + PROGDEFS_TAIL)
    if err:
        return err
    for i, fn in enumerate(PROGDEFS_FUNCS):
        got, err = compile_progdefs(compiler, work, "pd_%d" % i,
                                    PROGDEFS_HEAD + fn + PROGDEFS_TAIL)
        if err:
            return err
        if got != want:
            return "progdefs.h or its CRC changed by %r: %r" % (
                fn.strip(), got[0].split("entvars")[0][-200:])
    return None


# The precache lists (files.dat) come from the first argument of a call to
# a function named precache_sound, precache_model or precache_file.  An
# assignment there, or as the function called, must still name the
# literal and the builtin (#782; jsHexen2-hcc e532c22 restored this after
# its copies of assigned values had lost it).
PRECACHE_SRC = (
    "void end_sys_globals;\nvoid end_sys_fields;\n"
    "void(string s) precache_sound = #1;\n"
    "void(string s) precache_model = #2;\n"
    "void(string s) f = {};\n"
    "string snd = \"splash.wav\";\n"
    "string mdl = \"thing.mdl\";\n"
    "void() test = { local string x;\n"
    "\t(f = precache_sound)(x = snd);\n"
    "\tprecache_model(x = mdl);\n"
    "};\n")
PRECACHE_WANT = "1\n1 splash.wav\n1\n1 thing.mdl\n0\n"


def check_precache(compiler, work):
    src = Path(work) / "precache"
    src.mkdir()
    (src / "progs.src").write_text("../precache.dat\n\ncase.hc\n")
    (src / "case.hc").write_text(PRECACHE_SRC)
    r = subprocess.run([compiler, "-src", str(src)], capture_output=True,
                       text=True)
    if r.returncode != 0:
        return "does not compile: " + (r.stdout + r.stderr)[-200:]
    got = (src / "files.dat").read_text()
    if got != PRECACHE_WANT:
        return "files.dat is %r, want %r" % (got, PRECACHE_WANT)
    return None


PR_EXEC = ROOT / "engine/h2shared/pr_exec.c"


def check_storep_model():
    """hcc_share_check.py and hcc_liveoracle.py take each statement's
    writes from hcc_liveoracle.rw().  For the *STOREP_V opcodes those must
    be the words of c that pr_exec.c writes, read from its source: all
    three for each (MULSTOREP_V wrote c[0] three times until #818)."""
    from hcc_liveoracle import rw
    src = PR_EXEC.read_text()
    for name in ("MULSTOREP_V", "ADDSTOREP_V", "SUBSTOREP_V"):
        m = re.search(r"case OP_%s:(.*?)break;" % name, src, re.S)
        if not m:
            return "no case OP_%s in %s" % (name, PR_EXEC)
        engine = {int(k) for k in re.findall(r"\bc->vector\[(\d)\]\s*=",
                                             m.group(1))}
        c = 1000
        _, writes, _ = rw(name, 10, 20, c, None)
        model = {o - c + i for o, n in writes for i in range(n) if o == c}
        if model != engine:
            return "rw() has %s write c words %s, pr_exec.c writes %s" % (
                name, sorted(model), sorted(engine))
    return None


# dhcc's "alias" owns no storage, so progdefs.h (the engine's globalvars_t
# and entvars_t) and its CRC must be what the same source gives without
# the alias lines, marked "@" here (#742).
ALIAS_PROGDEFS = (
    "entity self;\nfloat gf;\n@float ga alias gf;\nvector gv;\n"
    "@vector gva alias gv;\nvoid end_sys_globals;\n.float health;\n"
    "@.float hp alias health;\n.vector org;\n@.vector o2 alias org;\n"
    ".float armor;\nvoid end_sys_fields;\n")


def check_alias_progdefs(compiler, work):
    lines = ALIAS_PROGDEFS.splitlines(keepends=True)
    want, err = compile_progdefs(compiler, work, "pd_noalias", "".join(
        l for l in lines if not l.startswith("@")))
    if err:
        return err
    got, err = compile_progdefs(compiler, work, "pd_alias", "".join(
        l.lstrip("@") for l in lines))
    if err:
        return err
    if got != want:
        return "aliases change progdefs.h or its CRC: %r" % (
            got[0].split("typedef")[-1][:200],)
    return None


def main(argv):
    args = [a for a in argv[1:] if a != "--dhcc"]
    if len(args) != 1:
        sys.exit(__doc__)
    dhcc = "--dhcc" in argv
    compiler = args[0]
    prelude, cases = parse_cases()
    failed = 0
    ran = 0
    with tempfile.TemporaryDirectory() as work:
        for case in cases:
            if case["only"] == ("dhcc-only" if not dhcc else "hcc-only"):
                continue
            ran += 1
            err = run_case(compiler, prelude, case, work)
            print("%-24s %s" % (case["name"], "ok" if err is None else
                                "BAD: " + err))
            failed += err is not None
        ran += 1
        err = check_progdefs(compiler, work)
        print("%-24s %s" % ("progdefs_field_parms", "ok" if err is None else
                            "BAD: " + err))
        failed += err is not None
        ran += 1
        err = check_precache(compiler, work)
        print("%-24s %s" % ("precache_assigned", "ok" if err is None else
                            "BAD: " + err))
        failed += err is not None
    if dhcc:
        with tempfile.TemporaryDirectory() as work:
            ran += 1
            err = check_alias_progdefs(compiler, work)
            print("%-24s %s" % ("progdefs_alias", "ok" if err is None
                                else "BAD: " + err))
            failed += err is not None
    ran += 1
    err = check_storep_model()
    print("%-24s %s" % ("storep_v_model", "ok" if err is None else
                        "BAD: " + err))
    failed += err is not None
    if failed:
        sys.exit("FAIL: %d of %d cases: %s miscompiled them"
                 % (failed, ran, compiler))
    print("PASS (%d cases)" % ran)


if __name__ == "__main__":
    main(sys.argv)
