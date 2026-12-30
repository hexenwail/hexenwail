#!/usr/bin/env python3
"""The `game` command takes Ironwail's syntax (#1272).

Ironwail's COM_Game_f / COM_SwitchGame (Quake/common.c), adapted to Hexen II,
in the C original (engine/h2shared/quakefs.c) and the live Rust port
(engine/rust/src/quakefs.rs) alike:

  - several directories, mounted bottom to top in the order given, and a
    `-name` argument is a mission pack, mounted first (`game mymod -portals`);
    portals goes first however it is named;
  - the old `game <dir> 1` still works: a number after the first argument is
    the portals flag, never a directory;
  - `:` is refused at runtime, as -game refuses it at launch;
  - max_edicts goes back to its default on a switch, and only on one;
  - the reports are upstream's: `"game" is "..."`, `"game" is already
    "..."`, `"game" changed to "..."`.

The quakefs replay drives the command through the C fixture generator and
Rust independently, checking game-dirs, game-portals, game-paths and
game-edicts against the same frozen sessions. It
needs cargo and the demo data, so it runs as scripts/check-rust-quakefs.sh.

This file is the fast lane: it pins the wiring on both sides, the menu's
spelling and the harness cases, and proves each pin bites with a mutant.

    python3 tools/test_game_command.py             # pins + source mutants
    python3 tools/test_game_command.py --harness   # behaviour mutants through
                                                   # the real harness (slow:
                                                   # nix develop, cargo, demo data)
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FILES = {
    "c": ROOT / "engine/h2shared/quakefs.c",
    "rs": ROOT / "engine/rust/src/quakefs.rs",
    "menu": ROOT / "engine/hexen2/menu.c",
    "harness": ROOT / "engine/rust/quakefs/tests/session.c",
    "run": ROOT / "engine/rust/quakefs/tests/native.sh",
    "usage": ROOT / "USAGE.md",
}


def block(text, head):
    """The function starting at `head`, through its closing brace."""
    i = text.index(head)
    j = text.index("{", i)
    depth = 0
    for k in range(j, len(text)):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return text[i:k + 1]
    raise ValueError("unbalanced " + head)


C_HEAD = "static void Host_Game_f (void)"
RS_HEAD = 'unsafe extern "C" fn Host_Game_f()'


def c_literals(body):
    return set(re.findall(r'"((?:[^"\\]|\\.)*)"', body))


def rs_literals(body):
    return set(re.findall(r'c"((?:[^"\\]|\\.)*)"', body))


def ordered(body, marks):
    try:
        pos = [body.index(m) for m in marks]
    except ValueError:
        return False
    return pos == sorted(pos)


def source_checks(s):
    errs = []
    try:
        c = block(s["c"], C_HEAD)
        rs = block(s["rs"], RS_HEAD)
    except ValueError as e:
        return [str(e)]

    # the reports, upstream's wording, the same on both sides
    for lit in ('\\"game\\" is \\"%s\\"\\n', '\\"game\\" is already \\"%s\\"\\n',
                '\\n\\"game\\" changed to \\"%s\\"\\n',
                "gamedir should be a single directory name, not a path\\n"):
        if lit not in c_literals(c):
            errs.append("C: no %r" % lit)
        if lit not in rs_literals(rs):
            errs.append("Rust: no %r" % lit)
    # every message the C prints, the port prints too
    missing = sorted(x for x in c_literals(c) - rs_literals(rs)
                     if "\\n" in x)
    if missing:
        errs.append("messages only the C prints: %s" % missing)

    # what is reported is read off the search path, after the mount
    if "fs_game_names(&mut current);" not in rs or "FS_GameNames (current);" not in c:
        errs.append("the current list is not read off the search path")
    if not ordered(rs, ["fs_add_game_directory(dir, base_fs);", "fs_game_names(&mut names);\n        CON_Printf("]):
        errs.append("Rust: the report is not read after the mount")
    if not ordered(c, ["FS_AddGameDirectory (dirs[j], base_fs);", "FS_GameNames (names);\n\tCon_Printf"]):
        errs.append("C: the report is not read after the mount")
    names_c = block(s["c"], "void FS_GameNames (char out[FS_GAMENAMES_LEN])")
    names_rs = block(s["rs"], "fn mounted_names<'a>(")
    dirs_rs = block(s["rs"], "fn game_dirs<'a>(")
    if "game_switch::mounted_names(paths)" not in block(s["rs"], 'unsafe extern "C" fn fs_game_names('):
        errs.append("Rust: the mount traversal is not used for the report")
    if "game_switch::game_dirs(" not in rs:
        errs.append("Rust: the game command bypasses directory validation")
    if "search->pack || search->zip || !search->path_id" not in names_c:
        errs.append("C: FS_GameNames counts archives or the Quake PAK as gamedirs")
    if "s.pack.is_null() && s.zip.is_null() && s.path_id != 0" not in names_rs:
        errs.append("Rust: fs_game_names counts archives or the Quake PAK as gamedirs")
    if "ids[i] == search->path_id" not in names_c or "\t\tif (i < n)\n\t\t\tcontinue;" not in names_c \
            or "!ids[..n].contains(&s.path_id)" not in names_rs:
        errs.append("a gamedir's basedir and userdir halves are listed twice")

    # `:` at runtime
    if "strchr(p, ':')" not in c:
        errs.append("C: ':' is let through at runtime")
    if "c == b':'" not in dirs_rs:
        errs.append("Rust: ':' is let through at runtime")

    # -name first, then the rest
    if "if (pri == 0)\n\t\t\t{\n\t\t\t\tif (*p != '-')\n\t\t\t\t\tcontinue;\n\t\t\t\tp++;" not in c:
        errs.append("C: a -name argument is not a mission pack")
    if 'if pri == 0 {\n                    let Some(name) = arg.strip_prefix(b"-") else { continue };\n                    name' not in dirs_rs:
        errs.append("Rust: a -name argument is not a mission pack")

    # the old numeric flag: after the first argument only
    if "if (i > 1 && *p && strspn(p, \"0123456789\") == strlen(p))" not in c:
        errs.append("C: the numeric portals flag is not parsed as before")
    if "if i > 1 && !arg.is_empty() && arg.iter().all(u8::is_ascii_digit) {" not in dirs_rs:
        errs.append("Rust: the numeric portals flag is not parsed as before")

    # portals is the base: hoisted to the bottom
    if "q_strlcpy (dirs[0], \"portals\", MAX_QPATH);" not in c:
        errs.append("C: portals is not mounted first")
    if "dirs[..=j].rotate_right(1);" not in dirs_rs:
        errs.append("Rust: portals is not mounted first")

    # max_edicts, reset after the mount and never on a refusal
    if not ordered(c, ['\\"game\\" is already', "FS_AddGameDirectory (dirs[j], base_fs);",
                       'Cvar_FindVar ("max_edicts")', "Cvar_SetQuick (var, var->default_string);",
                       "Draw_ReInit ();"]):
        errs.append("C: max_edicts is not reset between the mount and the reload")
    if not ordered(rs, ['\\"game\\" is already', "fs_add_game_directory(dir, base_fs);",
                        'Cvar_FindVar(c"max_edicts".as_ptr())',
                        "Cvar_SetQuick(edicts, (*edicts).default_string);",
                        "reload_client()"]):
        errs.append("Rust: max_edicts is not reset between the mount and the reload")

    # the menu speaks the new syntax
    mods = s["menu"]
    if 'va("game \\"%s\\" %d\\n"' in mods:
        errs.append("the Mods menu still sends the numeric flag")
    if 'with_portals ? " -portals\\n" : "\\n"' not in mods:
        errs.append("the Mods menu does not send -portals for a custom mod")
    if 'Cbuf_AddText (va("game %s\\n", m->game));' not in mods:
        errs.append("Mods > Quake does not send a bare `game <mode>`")

    # the harness drives all four
    h = s["harness"]
    for case in ("game-dirs", "game-portals", "game-paths", "game-edicts"):
        if '{"%s",' % case not in h:
            errs.append("the harness does not run " + case)
    for need in ('"game x:y"', '"game moda -portals"', '"game moda 1"', '"game moda modb"',
                 'Cvar_Set("max_edicts", "2048");'):
        if need not in h:
            errs.append("the harness lost " + need)
    if "--wrap=Cmd_StartupScript" not in s["run"]:
        errs.append("the native session driver does not wrap Cmd_StartupScript")

    if '`game mymod -portals`' not in s["usage"] or "`game mymod 1`" not in s["usage"]:
        errs.append("USAGE.md does not document the syntax")
    return errs


MUTANTS = [
    ("C reports the old way", "c", '"\\"game\\" is \\"%s\\"\\n"', '"Current game directory: %s\\n"', 1),
    ("Rust reports the old way", "rs", 'c"\\"game\\" is \\"%s\\"\\n"', 'c"Current game directory: %s\\n"', 1),
    ("Rust says Already running", "rs", 'c"\\"game\\" is already \\"%s\\"\\n"', 'c"Already running: %s\\n"', 1),
    ("C forgets ':'", "c", " ||\n\t\t\t    strchr(p, '\\\\') || strchr(p, ':') ||", " ||\n\t\t\t    strchr(p, '\\\\') ||", 1),
    ("Rust forgets ':'", "rs", "name.iter().any(|&c| c == b'/' || c == b'\\\\' || c == b':')", "name.iter().any(|&c| c == b'/' || c == b'\\\\')", 1),
    ("C keeps max_edicts", "c", "\t\tCvar_SetQuick (var, var->default_string);\n", "", 1),
    ("Rust keeps max_edicts", "rs", "        Cvar_SetQuick(edicts, (*edicts).default_string);\n", "", 1),
    ("Rust resets max_edicts before refusing", "rs",
     "    // FS_Init's -game gate, at runtime too",
     "    Cvar_SetQuick(edicts, (*edicts).default_string);\n    // FS_Init's -game gate, at runtime too", 1),
    ("C takes -name for a name", "c", "\t\t\t\tif (*p != '-')\n\t\t\t\t\tcontinue;\n\t\t\t\tp++;",
     "\t\t\t\tcontinue;", 1),
    ("Rust takes -name for a name", "rs",
     '                    let Some(name) = arg.strip_prefix(b"-") else { continue };\n                    name',
     "                    continue;", 1),
    ("C reads a number as a dir", "c", "if (i > 1 && *p && strspn(p, \"0123456789\") == strlen(p))",
     "if (0)", 1),
    ("Rust reads a number as a dir", "rs",
     "if i > 1 && !arg.is_empty() && arg.iter().all(u8::is_ascii_digit) {", "if false {", 1),
    ("C leaves portals where it is named", "c", "\t\tq_strlcpy (dirs[0], \"portals\", MAX_QPATH);\n", "", 1),
    ("Rust leaves portals where it is named", "rs", "        dirs[..=j].rotate_right(1);\n", "", 1),
    ("Rust reports before mounting", "rs",
     "        fs_game_names(&mut names);\n        CON_Printf(PRINT_NORMAL, c\"\\n",
     "        CON_Printf(PRINT_NORMAL, c\"\\n", 1),
    ("Rust lists the Quake PAK as a gamedir", "rs",
     "s.pack.is_null() && s.zip.is_null() && s.path_id != 0", "s.pack.is_null() && s.zip.is_null()", 1),
    ("C lists both halves of a gamedir", "c", "\t\tif (i < n)\n\t\t\tcontinue;\n\t\tids[n]", "\t\tids[n]", 1),
    ("the menu sends the number", "menu", 'with_portals ? " -portals\\n" : "\\n"',
     'with_portals ? " 1\\n" : " 0\\n"', 1),
    ("Mods > Quake sends a trailing 0", "menu", 'va("game %s\\n", m->game)', 'va("game %s 0\\n", m->game)', 1),
    ("the harness drops the path case", "harness", '{"game-paths", scenario_game_paths},', "", 1),
    ("the driver does not wrap the startup script", "run", ",--wrap=Cmd_StartupScript", "", 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:70], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


# Behaviour mutants must fail the native checks or disagree with the recording.
HARNESS_MUTANTS = [
    ("C forgets ':'", "c", " ||\n\t\t\t    strchr(p, '\\\\') || strchr(p, ':') ||", " ||\n\t\t\t    strchr(p, '\\\\') ||"),
    ("C keeps max_edicts", "c", "\t\tCvar_SetQuick (var, var->default_string);\n", ""),
    ("C takes -name for a name", "c", "\t\t\t\tif (*p != '-')\n\t\t\t\t\tcontinue;\n\t\t\t\tp++;", "\t\t\t\tcontinue;"),
    ("C reads a number as a dir", "c", "if (i > 1 && *p && strspn(p, \"0123456789\") == strlen(p))", "if (0)"),
    ("C leaves portals where it is named", "c", "\t\tq_strlcpy (dirs[0], \"portals\", MAX_QPATH);\n", ""),
    ("C keeps a repeated dir", "c", "\t\t\tif (j < ndirs)\n\t\t\t\tcontinue;\n\t\t\tif (ndirs ==", "\t\t\tif (ndirs =="),
    ("C moves the base mark under portals alone", "c",
     "\t\tif (base_fs && j + 1 < ndirs)", "\t\tif (base_fs)"),
    ("C reports the old way", "c", '"\\"game\\" is \\"%s\\"\\n"', '"Current game directory: %s\\n"'),
    ("Rust forgets ':'", "rs", "name.iter().any(|&c| c == b'/' || c == b'\\\\' || c == b':')", "name.iter().any(|&c| c == b'/' || c == b'\\\\')"),
    ("Rust keeps max_edicts", "rs", "        Cvar_SetQuick(edicts, (*edicts).default_string);\n", ""),
    # Not here: reporting the requested list instead of re-reading the
    # mounts differs only on the unusable-mod fallback, which the C original
    # does not have; test_quake_data_dir.py and the fast lane pin that one.
    ("Rust reads a number as a dir", "rs",
     "if i > 1 && !arg.is_empty() && arg.iter().all(u8::is_ascii_digit) {", "if false {"),
    ("Rust moves the base mark under portals alone", "rs",
     "        if base_fs != 0 && j + 1 < ndirs {", "        if base_fs != 0 {"),
]


def harness_lane():
    """Check each mutation against the client sessions without editing the checkout."""
    work = Path(tempfile.mkdtemp(prefix="game1272-mut-"))
    try:
        tree = work / "tree"
        tree.mkdir()
        for d in ("engine", "common"):
            shutil.copytree(ROOT / d, tree / d, ignore=shutil.ignore_patterns("target"))
        target = work / "target"
        features = "zone,hashindex,cvar,cmd,info_str,sizebuf,byteorder,crc,strlcpy,strlcat"
        demo = subprocess.run(["nix", "build", str(ROOT) + "#demodata", "--no-link", "--print-out-paths"],
                              capture_output=True, text=True, check=True).stdout.strip()
        env = dict(os.environ, CARGO_TARGET_DIR=str(target), QF_DEMO=demo + "/share/hexenwail")
        rel = {"c": "engine/h2shared/quakefs.c", "rs": "engine/rust/src/quakefs.rs"}
        pristine = {k: (tree / v).read_text() for k, v in rel.items()}

        rust = tree / "engine/rust"
        tests = rust / "quakefs/tests"
        subprocess.run(["cargo", "build", "--release", "--offline", "--manifest-path",
                        rust / "Cargo.toml", "--features", features], env=env, check=True)
        expected = (tests / "fixtures/client.txt").read_bytes()

        def harness(which):
            if which == "c":
                with tempfile.TemporaryDirectory(dir=work) as out:
                    (Path(out) / "demo").symlink_to(env["QF_DEMO"])
                    subprocess.run(["bash", tests / "native.sh", "client", out,
                                    target / "release/libengine_rs.a"], check=True)
                    r = subprocess.run(["./generate"], cwd=out, capture_output=True, timeout=45)
                    if r.returncode and b"failed to freeze case" not in r.stderr:
                        sys.exit(r.stderr.decode())
                    return r.returncode == 0 and r.stdout == expected
            r = subprocess.run(["cargo", "test", "--release", "--offline", "--manifest-path",
                                rust / "quakefs/Cargo.toml", "--features", "client", "filesystem_sessions"],
                               env=env, capture_output=True, text=True, timeout=90)
            if r.returncode and "test filesystem_sessions ... FAILED" not in r.stdout:
                sys.exit(r.stderr)
            return "test filesystem_sessions ... ok" in r.stdout

        if not all(harness(which) for which in rel):
            sys.exit("FAIL: the unmutated tree does not pass the harness")
        survived = []
        for name, which, old, new in HARNESS_MUTANTS:
            src = pristine[which]
            if src.count(old) != 1:
                sys.exit("FAIL: harness mutant anchor %r matches %d times" % (old[:70], src.count(old)))
            (tree / rel[which]).write_text(src.replace(old, new))
            ok = harness(which)
            (tree / rel[which]).write_text(src)
            print("  %-48s %s" % (name, "SURVIVED" if ok else "caught"))
            if ok:
                survived.append(name)
        if survived:
            sys.exit("FAIL: behaviour mutants the harness missed: " + "; ".join(survived))
        print("PASS the quakefs harness catches %d behaviour mutants of `game` (#1272)"
              % len(HARNESS_MUTANTS))
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main():
    if "--harness" in sys.argv[1:]:
        harness_lane()
        return
    srcs = {k: p.read_text() for k, p in FILES.items()}
    errs = source_checks(srcs)
    if errs:
        sys.exit("FAIL:\n  " + "\n  ".join(errs))
    missed = []
    for name, which, old, new, count in MUTANTS:
        if not source_checks(apply(srcs, which, old, new, count)):
            missed.append(name)
    if missed:
        sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS `game` takes Ironwail's syntax in the C original, the port and the menu (#1272): "
          "%d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
