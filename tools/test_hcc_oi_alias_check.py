#!/usr/bin/env python3
"""hcc_oi_alias_check.py must catch a write to a global a literal shares.

Under -oi, "float K = 7;" gives every later literal 7 K's global, so
"K = 8;" would turn them all into 8 (GitHub #746).  Each case below is
compiled with hcc -os -oi -on -dumpaliases, as portals, hw and siege are, and hcc_oi_alias_check.py must fail
on it or pass it as the case says; a failing case must also name the
global it fails on.  The passing cases must list at least the sites they
name, so the check is not passing for want of anything to check.

Without -oi no literal shares a named global, so the list must be empty;
and a list from another image must be refused.

tools/hcc_two_calls/cases.hc case oi_alias_write runs such an image and
shows the literal reading the new value.

Usage:
  test_hcc_oi_alias_check.py HCC
"""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CHECK = ROOT / "tools/hcc_oi_alias_check.py"

PRELUDE = "void end_sys_globals;\nvoid end_sys_fields;\n"

# name, source, flags, expect ("pass", min sites) or ("fail", words in output)
CASES = [
    ("store", """
float K = 7;
float() test = { K = 8; return 7; };
""", ["-oi"], ("fail", ["writes K", "STORE_F"])),
    ("no_write", """
float K = 7;
float() test = { return 7 + K; };
""", ["-oi"], ("pass", 1)),
    ("addstore", """
float K = 7;
float() test = { K += 1; return 7; };
""", ["-oi"], ("fail", ["writes K"])),
    ("bitset", """
float K = 7;
float() test = { K (+) 8; return 7; };
""", ["-oi"], ("fail", ["writes K"])),
    ("local", """
float() test = { local float L = 7; L = 8; return 7; };
""", ["-oi"], ("fail", ["writes L"])),
    ("vector_component", """
vector V = '1 2 3';
vector() test = { V_y = 5; return '1 2 3'; };
""", ["-oi"], ("fail", ["writes V_y"])),
    ("vector_whole", """
vector V = '1 2 3';
vector() test = { V = '4 5 6'; return '1 2 3'; };
""", ["-oi"], ("fail", ["writes V_x", "writes V_y", "writes V_z"])),
    ("vector_read", """
vector V = '1 2 3';
vector() test = { return '1 2 3' + V; };
""", ["-oi"], ("pass", 1)),
    # A parameter named like a same-typed global is that global and never
    # sees its argument (#742), so the call writes nothing K holds.
    ("parameter", """
float K = 7;
float(float K) f = { return K; };
float() test = { return f(3) + 7; };
""", ["-oi"], ("pass", 1)),
    ("no_oi", """
float K = 7;
float() test = { K = 8; return 7; };
""", [], ("pass", 0)),
]


def compile_case(hcc, work, name, src, flags):
    d = Path(work) / name
    d.mkdir()
    (d / "progs.src").write_text("../%s.dat\n\ncase.hc\n" % name)
    (d / "case.hc").write_text(PRELUDE + src)
    tsv = Path(work) / ("%s.tsv" % name)
    r = subprocess.run([hcc, "-src", str(d), "-os", "-on"] + flags +
                       ["-dumpaliases", str(tsv)],
                       capture_output=True, text=True)
    dat = Path(work) / ("%s.dat" % name)
    if r.returncode != 0 or not dat.exists() or not tsv.exists():
        return None, None, "does not compile: " + (r.stdout + r.stderr)[-300:]
    return dat, tsv, None


def run_check(*args):
    return subprocess.run([sys.executable, str(CHECK)] + [str(a) for a in args],
                          capture_output=True, text=True)


def sites(tsv):
    return sum(1 for ln in tsv.read_text().splitlines()
               if ln and not ln.startswith("#"))


def main(argv):
    if len(argv) != 2:
        sys.exit(__doc__)
    hcc = argv[1]
    failed = []
    with tempfile.TemporaryDirectory() as work:
        built = {}
        for name, src, flags, (want, arg) in CASES:
            dat, tsv, err = compile_case(hcc, work, name, src, flags)
            if err:
                failed.append("%s: %s" % (name, err))
                continue
            built[name] = (dat, tsv)
            r = run_check(dat, tsv)
            out = r.stdout + r.stderr
            n = sites(tsv)
            if want == "pass":
                if r.returncode != 0:
                    failed.append("%s: check fails, must pass:\n%s"
                                  % (name, out))
                elif (n == 0) != (arg == 0) or n < arg:
                    failed.append("%s: %d aliased literal sites listed, "
                                  "expected %s" % (name, n,
                                                   arg or "none"))
            else:
                missing = [w for w in arg if w not in out]
                if r.returncode == 0:
                    failed.append("%s: check passes, must fail:\n%s"
                                  % (name, out))
                elif missing:
                    failed.append("%s: output lacks %s:\n%s"
                                  % (name, missing, out))
            print("%-18s %s (%d sites)" % (name, want, n))

        # A list from another image: K's 7 sits at a different offset.
        if "no_write" in built and "vector_read" in built:
            r = run_check(built["vector_read"][0], built["no_write"][1])
            if r.returncode == 0 or "not from this image" not in r.stdout:
                failed.append("mismatched list: accepted:\n%s" % r.stdout)
            else:
                print("%-18s refused" % "mismatched_list")

        # The vector's components keep DEF_SAVEGLOBAL names: a warning,
        # and a failure under --strict.
        if "vector_read" in built:
            dat, tsv = built["vector_read"]
            r = run_check(dat, tsv)
            s = run_check("--strict", dat, tsv)
            if "warning: V_x" not in r.stdout or s.returncode == 0:
                failed.append("saved vector components: no warning, or "
                              "--strict passes:\n%s%s" % (r.stdout, s.stdout))
            else:
                print("%-18s warned, --strict fails" % "saveglobal")

    for f in failed:
        print("FAIL " + f)
    if failed:
        sys.exit("FAIL: %d of %d checks" % (len(failed), len(CASES) + 2))
    print("PASS")


if __name__ == "__main__":
    main(sys.argv)
