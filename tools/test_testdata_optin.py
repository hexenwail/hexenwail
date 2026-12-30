#!/usr/bin/env python3
"""The engine's -testdata opt-in stays opt-in.

FS_Init (engine/h2shared/quakefs.c, and its Rust port engine/rust/src/
quakefs.rs, which is what ships) refuses to start without Raven's game data.
-testdata lets CI run the renderer on tools/mk-synth-testgame.py's synthetic
install instead, because CI may not fetch or publish Raven content
(uhexen2-3vmk).  It must never change a normal run, so this pins, in both
implementations:

  - the opt-in returns false unless the command line has -testdata AND no
    pak was recognised in data1 (gameflags == 0) AND basedir/data1/
    hexenwail-testdata.txt starts with the whole magic line;
  - it is consulted only in FS_Init's no-Raven-data arm: after the
    registered, OEM and demo arms, immediately before the "Unable to find a
    proper Hexen II installation" refusal;
  - its arm prints the TEST DATA MODE banner and grants nothing (no
    registered/oem cvar, no gameflags);
  - it is compiled out of the browser build;
  - nothing else in the engine reads -testdata;
  - the generator writes the magic line the engine wants.

The engine-level behaviour (flag without marker, marker without flag, a bad
magic, a mod pk3 beside it, Raven data beside it) is covered by the quakefs
sessions in engine/rust/quakefs/tests/session.c.

Every run also applies a list of mutations to the sources in memory and
requires each to be caught, so a check that has gone blind fails here.

  python3 tools/test_testdata_optin.py
"""
from pathlib import Path
import re
import argparse
import sys

ROOT = Path(__file__).resolve().parents[1]
C = "engine/h2shared/quakefs.c"
RS = "engine/rust/src/quakefs.rs"
GEN = "tools/mk-synth-testgame.py"
MAGIC = "HEXENWAIL SYNTHETIC TEST DATA 1\\n"
MARKER = "data1/hexenwail-testdata.txt"
# the files allowed to say -testdata at all
READERS = {C, RS, "engine/rust/quakefs/tests/session.c"}


def strip_c_comments(t):
    return re.sub(r"/\*.*?\*/", "", t, flags=re.S)


def strip_rs_comments(t):
    return re.sub(r"//[^\n]*", "", t)


def c_block(text, start):
    """The text from `start` to its matching close brace."""
    i = text.find(start)
    if i < 0:
        return None
    j = text.find("{", i)
    depth = 0
    for k in range(j, len(text)):
        depth += {"{": 1, "}": -1}.get(text[k], 0)
        if depth == 0:
            return text[i:k + 1]
    return None


def check_c(raw):
    f = []
    t = strip_c_comments(raw)
    if '#define\tTESTDATA_MARKER\t"%s"' % MARKER not in t:
        f.append("C: TESTDATA_MARKER is not %s" % MARKER)
    if '#define\tTESTDATA_MAGIC\t"%s"' % MAGIC not in t:
        f.append("C: TESTDATA_MAGIC is not the generator's magic line")
    fn = c_block(t, "static qboolean FS_TestDataOptIn (void)")
    if fn is None:
        return f + ["C: no FS_TestDataOptIn"]
    if not re.search(r'if \(!COM_CheckParm \("-testdata"\) \|\| gameflags != 0\)\s*return false;', fn):
        f.append("C: FS_TestDataOptIn does not return false without -testdata or with any gameflag")
    if "FS_MakePath_BUF (FS_BASEDIR, &err, path, sizeof(path), TESTDATA_MARKER)" not in fn:
        f.append("C: the marker is not looked up under the basedir")
    if "return got == sizeof(head) && !memcmp (head, TESTDATA_MAGIC, sizeof(head));" not in fn:
        f.append("C: the marker's whole magic line is not compared")
    if "char\thead[sizeof(TESTDATA_MAGIC) - 1];" not in fn:
        f.append("C: the compared head is not the magic's length")
    # compiled out of the browser build: definition and use both guarded
    guarded = re.findall(r"#if !defined\(__EMSCRIPTEN__\)(.*?)#endif", t, flags=re.S)
    if not any("static qboolean FS_TestDataOptIn" in g for g in guarded):
        f.append("C: FS_TestDataOptIn is not inside #if !defined(__EMSCRIPTEN__)")
    if not any("else if (FS_TestDataOptIn ())" in g for g in guarded):
        f.append("C: FS_Init's opt-in arm is not inside #if !defined(__EMSCRIPTEN__)")
    init = c_block(t, "void FS_Init (void)")
    if init is None:
        return f + ["C: no FS_Init"]
    arm = re.search(r'else if \(gameflags & \(GAME_DEMO\|GAME_OLD_DEMO\)\)\s*\{[^}]*\}\s*'
                    r'#if !defined\(__EMSCRIPTEN__\)\s*else if \(FS_TestDataOptIn \(\)\)\s*\{([^}]*)\}\s*'
                    r'#endif\s*else\s*\{\s*#ifdef __EMSCRIPTEN__\s*Sys_Error \("Unable to find a proper',
                    init)
    if not arm:
        f.append("C: the opt-in is not the arm between the demo arm and the no-data refusal")
    else:
        body = arm.group(1)
        if "TEST DATA MODE" not in body:
            f.append("C: the opt-in arm prints no TEST DATA MODE banner")
        if re.search(r"Cvar_Set|gameflags\s*[|&]?=", body):
            f.append("C: the opt-in arm grants something")
        if init.count("FS_TestDataOptIn") != 1:
            f.append("C: FS_Init consults the opt-in more than once")
    return f


def check_rs(raw):
    f = []
    t = strip_rs_comments(raw)
    m = re.search(r'#\[cfg\(not\(target_os = "emscripten"\)\)\]\s*unsafe fn fs_test_data_opt_in\(\) -> bool \{', t)
    if not m:
        return f + ["Rust: no non-emscripten fs_test_data_opt_in"]
    fn = c_block(t[m.start():], "unsafe fn fs_test_data_opt_in")
    if 'const MAGIC: &[u8] = b"%s";' % MAGIC not in fn:
        f.append("Rust: MAGIC is not the generator's magic line")
    if not re.search(r'if unsafe \{ COM_CheckParm\(c"-testdata"\.as_ptr\(\)\) == 0 \|\| gameflags != 0 \} \{\s*return false;', fn):
        f.append("Rust: fs_test_data_opt_in does not return false without -testdata or with any gameflag")
    if not re.search(r'FS_MakePath_BUF\(\s*MAKEPATH_BASEDIR,[^;]*c"%s"' % re.escape(MARKER), fn):
        f.append("Rust: the marker is not looked up under the basedir")
    if "let mut head = [0u8; MAGIC.len()];" not in fn or "got == head.len() && head == *MAGIC" not in fn:
        f.append("Rust: the marker's whole magic line is not compared")
    if not re.search(r'#\[cfg\(target_os = "emscripten"\)\]\s*fn fs_test_data_opt_in\(\) -> bool \{\s*false\s*\}', t):
        f.append("Rust: the emscripten fs_test_data_opt_in is not a bare false")
    init = c_block(t, "pub unsafe extern \"C\" fn FS_Init()")
    if init is None:
        return f + ["Rust: no FS_Init"]
    arm = re.search(r'\} else if \(flags & \(GAME_DEMO \| GAME_OLD_DEMO\)\) != 0 \{\s*'
                    r'unsafe \{[^}]*\};\s*\} else if unsafe \{ fs_test_data_opt_in\(\) \} \{'
                    r'\s*unsafe \{([^}]*)\}\s*\} else \{\s*unsafe \{\s*'
                    r'#\[cfg\(target_os = "emscripten"\)\]\s*Sys_Error\(\s*c"Unable to find a proper', init)
    if not arm:
        f.append("Rust: the opt-in is not the arm between the demo arm and the no-data refusal")
    else:
        body = arm.group(1)
        if "TEST DATA MODE" not in body:
            f.append("Rust: the opt-in arm prints no TEST DATA MODE banner")
        if re.search(r"Cvar_Set|gameflags\s*[|&]?=", body):
            f.append("Rust: the opt-in arm grants something")
        if init.count("fs_test_data_opt_in") != 1:
            f.append("Rust: FS_Init consults the opt-in more than once")
    return f


def check_gen(raw):
    f = []
    if 'MAGIC = b"%s"' % MAGIC not in raw:
        f.append("generator: MAGIC is not the engine's magic line")
    if 'MARKER = "%s"' % MARKER.split("/", 1)[1] not in raw:
        f.append("generator: MARKER is not the engine's marker name")
    return f


def check_readers(others):
    return ["%s reads -testdata; only FS_Init's opt-in may" % p
            for p, text in others if p not in READERS and '"-testdata"' in text]


def check(src, others):
    return check_c(src[C]) + check_rs(src[RS]) + check_gen(src[GEN]) + check_readers(others)


def mutants(src):
    """(name, file, old, new): each must be caught."""
    return [
        ("C: drop the gameflags test", C, ' || gameflags != 0)', ')'),
        ("C: drop the flag", C, '!COM_CheckParm ("-testdata") || ', ''),
        ("C: short magic compare", C, "return got == sizeof(head) && !memcmp", "return got > 0 && !memcmp"),
        ("C: change the magic", C, '"HEXENWAIL SYNTHETIC TEST DATA 1\\n"', '"HEXENWAIL SYNTHETIC TEST DATA\\n"'),
        ("C: marker under the userdir", C, "FS_MakePath_BUF (FS_BASEDIR, &err", "FS_MakePath_BUF (FS_USERBASE, &err"),
        ("C: grant registered", C, 'Sys_Printf ("*** TEST DATA MODE', 'Cvar_SetROM ("registered", "1");\n\t\tSys_Printf ("*** TEST DATA MODE'),
        ("C: no banner", C, '"*** TEST DATA MODE: synthetic', '"*** synthetic'),
        ("C: browser build keeps it", C, "#if !defined(__EMSCRIPTEN__)\n\telse if (FS_TestDataOptIn ())", "#if 1\n\telse if (FS_TestDataOptIn ())"),
        ("C: opt-in ahead of retail", C, "\tif (gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD))\n\t{\n\t\tCvar_SetROM",
         "\tif (FS_TestDataOptIn ())\n\t\t;\n\telse if (gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD))\n\t{\n\t\tCvar_SetROM"),
        ("Rust: drop the gameflags test", RS, " || gameflags != 0 } {", " } {"),
        ("Rust: change the magic", RS, 'b"HEXENWAIL SYNTHETIC TEST DATA 1\\n"', 'b"HEXENWAIL SYNTHETIC\\n"'),
        ("Rust: marker under the userdir", RS, "            MAKEPATH_BASEDIR,\n            &mut err,", "            MAKEPATH_USERDIR,\n            &mut err,"),
        ("Rust: browser build keeps it", RS, '#[cfg(target_os = "emscripten")]\nfn fs_test_data_opt_in() -> bool {\n    false\n}',
         '#[cfg(target_os = "emscripten")]\nfn fs_test_data_opt_in() -> bool {\n    true\n}'),
        ("Rust: grant a gameflag", RS, '            c"*** TEST DATA MODE', '            c"x".as_ptr(),\n        );\n        gameflags |= GAME_DEMO;\n        CON_Printf(\n            PRINT_TERMONLY,\n            c"*** TEST DATA MODE'),
        ("Rust: short magic compare", RS, "got == head.len() && head == *MAGIC", "got > 0"),
        ("generator: other magic", GEN, 'MAGIC = b"HEXENWAIL SYNTHETIC TEST DATA 1\\n"', 'MAGIC = b"HEXENWAIL TEST DATA\\n"'),
    ]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--no-mutants", action="store_true", help="run only the regression cases")
    args = parser.parse_args()
    src = {p: (ROOT / p).read_text() for p in (C, RS, GEN)}
    others = [(str(p.relative_to(ROOT)), p.read_text(errors="replace"))
              for p in sorted((ROOT / "engine").rglob("*")) if p.suffix in (".c", ".h", ".rs")]
    fails = check(src, others)
    if fails:
        print("FAIL:\n  " + "\n  ".join(fails))
        return 1
    if args.no_mutants:
        return 0
    blind = []
    for name, path, old, new in mutants(src):
        if old not in src[path]:
            blind.append("mutant %r no longer applies (update the mutant with the source)" % name)
            continue
        if not check(dict(src, **{path: src[path].replace(old, new, 1)}), others):
            blind.append("mutant %r was not caught" % name)
    stray = check_readers([("engine/hexen2/host.c", 'if (COM_CheckParm ("-testdata"))')])
    if not stray:
        blind.append("a stray -testdata reader was not caught")
    if blind:
        print("FAIL (the checks have gone blind):\n  " + "\n  ".join(blind))
        return 1
    print("ok: -testdata is an opt-in in quakefs.c and quakefs.rs alike (flag, marker magic, no "
          "Raven flags, no-data arm only, grants nothing, not in the browser build); "
          "%d mutants caught" % (len(mutants(src)) + 1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
