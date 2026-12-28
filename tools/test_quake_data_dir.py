#!/usr/bin/env python3
"""Quake's data is never a Hexen II mod, and no game switch is fatal (#1238).

A copy of Quake's id1 in the Hexen II folder under another name (qid1, say)
used to be listed in the Mods menu, and selecting it was a Sys_Error:
mounted as a mod, its gfx.wad replaced Hexen II's, which has the tinyfont
lump the client fetches by name.  This pins, without game data:

  - fs_pak_dir_is_quake (quakefs.rs), compiled with rustc and run against
    PAK directories: Quake's pak0 (E1M1 and the palette) is Quake data, in
    any letter case; Hexen II's (the palette, no E1M1) is not, nor is a name
    that only starts like one, nor a ragged tail;
  - QuakeFS_WadUnusable (quakefs_target.c), compiled and run under
    AddressSanitizer against WAD2 files: Hexen II's lumps pass, Quake's
    gfx.wad fails on tinyfont, a missing sbar or screen lump is named, a
    file that is not WAD2 or whose lump table runs past its end fails
    without reading past it;
  - the wiring: the Mods scan skips Quake data under both roots;
    Host_Game_f refuses it before anything is torn down, and after mounting
    any other game asks the client whether it can run it and goes back to
    data1 when it cannot, before Draw_ReInit; the dedicated targets answer
    "usable"; the hook is in the ABI stubs and the symbol gate;
  - the same at launch (#1242): FS_Init hands -game/-mod to
    fs_startup_game, which refuses Quake's data under both roots and, after
    mounting any other game, falls back to the base game FS_Init built when
    the client cannot run it; the notice is printed by the servers from
    FS_Init and by the client after Con_Init, so it reaches the console.

Every check is run against mutants of the sources too, and each mutant must
be caught.
"""
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "rs": ROOT / "engine/rust/src/quakefs.rs",
    "shim": ROOT / "engine/rust/quakefs_target.c",
    "menu": ROOT / "engine/hexen2/menu.c",
    "h": ROOT / "engine/h2shared/quakefs.h",
    "abi": ROOT / "engine/rust/tests/abi_layout.c",
    "gate": ROOT / "scripts/check-rust-quakefs.sh",
    "host": ROOT / "engine/rust/src/host_boot.rs",
}


def block(text, signature):
    """From `signature` to its matching close brace."""
    start = text.find(signature)
    if start < 0:
        raise ValueError("no %s" % signature)
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


# ---------------------------------------------------------------------------
# fs_pak_dir_is_quake, run

def entry(name, pos=0, length=0):
    raw = name.encode() if isinstance(name, str) else name
    return raw.ljust(56, b"\0")[:56] + struct.pack("<ii", pos, length)


PAK_CASES = [
    # (what, directory bytes, expected)
    ("Quake's pak0", entry("gfx/palette.lmp") + entry("maps/e1m1.bsp") + entry("progs.dat"), True),
    ("Quake's pak0 in upper case", entry("GFX/PALETTE.LMP") + entry("MAPS/E1M1.BSP"), True),
    ("Hexen II's pak0", entry("gfx/palette.lmp") + entry("maps/demo1.bsp") + entry("gfx.wad"), False),
    ("E1M1 without a palette", entry("maps/e1m1.bsp"), False),
    ("a name that only starts like E1M1", entry("gfx/palette.lmp") + entry("maps/e1m1.bspx"), False),
    ("a name that only starts like the palette", entry("gfx/palette.lmpz") + entry("maps/e1m1.bsp"), False),
    ("junk after the name's terminator", entry(b"maps/e1m1.bsp\0junk") + entry(b"gfx/palette.lmp\0x"), True),
    ("a ragged tail is not an entry", entry("gfx/palette.lmp") + entry("maps/e1m1.bsp")[:40], False),
    ("an empty directory", b"", False),
]


def run_pak(rs, td):
    fn = block(rs, "fn fs_pak_dir_is_quake(")
    cases = "\n".join("    (%s, &[%s], %s)," % (json.dumps(w),
                                                ", ".join(str(b) for b in d), str(e).lower())
                      for w, d, e in PAK_CASES)
    src = fn + "\nfn main() {\n    let cases: &[(&str, &[u8], bool)] = &[\n" + cases + """
    ];
    let mut bad = 0;
    for (what, dir, want) in cases {
        if fs_pak_dir_is_quake(dir) != *want {
            println!("{}: expected {}", what, want);
            bad += 1;
        }
    }
    std::process::exit(bad);
}
"""
    path = Path(td) / "pak.rs"
    exe = Path(td) / "pak"
    path.write_text(src)
    r = subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "-o", str(exe), str(path)],
                       capture_output=True, text=True)
    if r.returncode:
        return "rustc failed:\n" + r.stdout + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode:
        return "fs_pak_dir_is_quake: " + r.stdout.strip()
    return None


# ---------------------------------------------------------------------------
# QuakeFS_WadUnusable, run

H2_LUMPS = ["conchars", "tinyfont", "num_0", "num_1", "num_2", "num_3", "num_4", "num_5",
            "num_6", "num_7", "num_8", "num_9", "num_minus", "num_colon", "num_slash",
            "ram", "net", "turtle", "disc"]


def wad(names, ident=b"WAD2", table_at=None, numlumps=None):
    body = b"\0" * 16
    table = b"".join(struct.pack("<iiibbbb", 12, 16, 16, 0x42, 0, 0, 0) +
                     (n.encode() if isinstance(n, str) else n).ljust(16, b"\0")[:16] for n in names)
    ofs = 12 + len(body) if table_at is None else table_at
    count = len(names) if numlumps is None else numlumps
    return ident + struct.pack("<ii", count, ofs) + body + table


WAD_CASES = [
    # (what, bytes, expected reason or None)
    ("Hexen II's gfx.wad", wad(H2_LUMPS), None),
    ("upper-case lump names", wad([n.upper() for n in H2_LUMPS]), None),
    ("Quake's gfx.wad", wad([n for n in H2_LUMPS if n != "tinyfont"]), "its gfx.wad has no tinyfont"),
    ("no num_slash", wad([n for n in H2_LUMPS if n != "num_slash"]), "its gfx.wad has no num_slash"),
    ("no turtle", wad([n for n in H2_LUMPS if n != "turtle"]), "its gfx.wad has no turtle"),
    ("tinyfontx is not tinyfont", wad(["tinyfontx" if n == "tinyfont" else n for n in H2_LUMPS]),
     "its gfx.wad has no tinyfont"),
    ("a WAD3", wad(H2_LUMPS, ident=b"WAD3"), "its gfx.wad is not a WAD2 file"),
    ("shorter than a header", b"WAD2\0\0", "its gfx.wad is not a WAD2 file"),
    ("the table runs past the end", wad(H2_LUMPS, numlumps=len(H2_LUMPS) + 1),
     "its gfx.wad is truncated"),
    ("the table starts past the end", wad(H2_LUMPS, table_at=1 << 20), "its gfx.wad is truncated"),
    ("a negative lump count", wad(H2_LUMPS, numlumps=-1), "its gfx.wad is truncated"),
    ("a lump count that overflows", wad(H2_LUMPS, numlumps=0x7fffffff), "its gfx.wad is truncated"),
]

WAD_PRELUDE = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
#define q_snprintf snprintf
"""


def c_bytes(b):
    return "{" + ", ".join(str(x) for x in b) + "}" if b else "{0}"


def run_wad(cc, shim, td):
    src = WAD_PRELUDE
    src += block(shim, "static const char *const quakefs_wad_lumps[]") + ";\n"
    src += block(shim, "static qboolean QuakeFS_LumpIs (") + "\n"
    src += block(shim, "static const char *QuakeFS_WadUnusable (") + "\n"
    src += "int main (void)\n{\n\tint bad = 0;\n"
    for i, (what, data, want) in enumerate(WAD_CASES):
        # each case gets an allocation of exactly its own length, so ASan
        # sees any read past it
        src += "\t{\n\t\tstatic const byte d[] = %s;\n" % c_bytes(data)
        src += "\t\tsize_t n = %d;\n\t\tbyte *w = malloc (n ? n : 1);\n" % len(data)
        src += "\t\tconst char *got;\n\t\tmemcpy (w, d, n);\n"
        src += "\t\tgot = QuakeFS_WadUnusable (w, n);\n"
        if want is None:
            src += '\t\tif (got) { printf ("%s: %%s\\n", got); bad++; }\n' % what
        else:
            src += ('\t\tif (!got || strcmp (got, "%s")) { printf ("%s: got %%s\\n", got ? got : "NULL"); bad++; }\n'
                    % (want, what))
        src += "\t\tfree (w);\n\t}\n"
    src += "\treturn bad;\n}\n"
    path = Path(td) / "wad.c"
    exe = Path(td) / "wad"
    path.write_text(src)
    flags = ["-std=c99", "-O1", "-Wall", "-Wextra", "-Werror"]
    san = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    r = subprocess.run([cc] + flags + san + [str(path), "-o", str(exe)], capture_output=True, text=True)
    if r.returncode:   # no sanitizer runtime here: still run, unguarded
        r = subprocess.run([cc] + flags + [str(path), "-o", str(exe)], capture_output=True, text=True)
        if r.returncode:
            return "cc failed:\n" + r.stdout + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode:
        return "QuakeFS_WadUnusable: " + (r.stdout + r.stderr).strip()[-2000:]
    return None


# ---------------------------------------------------------------------------
# wiring

def source_checks(s):
    errs = []
    game = block(s["rs"], "unsafe extern \"C\" fn Host_Game_f()")
    try:
        refuse = game.index("FS_IsQuakeData(fs_basedir_ptr(), dir) != 0")
        reset = game.index("QuakeFS_TargetClientReset")
        mount = game.index("fs_add_game_directory(dir, base_fs);")
        ask = game.index("let why = QuakeFS_TargetGameUnusable();")
        reinit = game.index("QuakeFS_TargetClientReinit")
    except ValueError as e:
        return ["Host_Game_f: " + str(e)]
    if not refuse < reset:
        errs.append("Host_Game_f tears the game down before refusing Quake's data")
    if "FS_IsQuakeData((*host_parms).userdir, dir) != 0" not in game:
        errs.append("Host_Game_f lets Quake's data in the userdir through")
    tail = game[refuse:game.index("\n        }\n", refuse)]
    if "return;" not in tail:
        errs.append("Host_Game_f goes on after refusing Quake's data")
    if not mount < ask < reinit:
        errs.append("Host_Game_f asks whether the game is usable outside mount..reinit")
    fallback = game[ask:reinit]
    for need, why in (
        ("fs_unwind_searchpaths(FS_BASE_NOMP_SEARCHPATHS, 0);", "keeps the unusable game mounted"),
        ("FS_BASE_SEARCHPATHS = FS_BASE_NOMP_SEARCHPATHS;", "leaves the base mark on the dropped game"),
        ("gameflags &= !GAME_PORTALS;", "keeps the portals flag after unwinding portals"),
        ("fs_quake_restore_startup();", "leaves a Quake mode's PAK mounted"),
        ("fs_gamedir_data1();", "keeps the unusable gamedir's name"),
        ("if !why.is_null()", "drops every game"),
    ):
        if need not in fallback:
            errs.append("the fallback " + why)
    if 'if ndirs > 0 {\n        let why' not in game:
        errs.append("data1 itself is checked and could be refused")
    # the report reads the search path after the fallback, so an unusable
    # game is announced as data1 (#1272 reads it off the mounts)
    try:
        report = game.index("fs_game_names(&mut names);\n    CON_Printf(")
    except ValueError:
        report = -1
    if not ask < report:
        errs.append("the fallback announces the unusable game as the one changed to")

    detect = block(s["rs"], "pub unsafe extern \"C\" fn FS_IsQuakeData(")
    for need, why in (
        ("quakestore::find_pak0(folder.as_ptr(), &mut pak0)", "looks for pak0 some other way"),
        ("fs_pak_dir_is_quake(core::slice::from_raw_parts(buf, dirlen as usize))", "does not judge the directory"),
        ("dirlen % entsize == 0", "reads a ragged directory"),
        ("dirlen <= MAX_FILES_IN_PACK * entsize", "reads an unbounded directory"),
        ("fclose(handle);", "leaks the PAK handle"),
    ):
        if need not in detect:
            errs.append("FS_IsQuakeData " + why)

    scan = block(s["menu"], "static void M_Mods_ScanRoot (const char *root)")
    if "if (FS_IsQuakeData(root, alldirs[i]))" not in scan:
        errs.append("the Mods scan lists Quake's data")
    else:
        skip = scan[scan.index("if (FS_IsQuakeData(root, alldirs[i]))"):]
        if "continue;" not in skip[:skip.index("}")]:
            errs.append("the Mods scan notes Quake's data and lists it anyway")

    unusable = block(s["shim"], "const char *QuakeFS_TargetGameUnusable (void)\n{")
    for need, why in (
        ('FS_LoadMallocFile ("gfx.wad", NULL)', "reads some other file"),
        ("QuakeFS_WadUnusable (wad, (size_t)fs_filesize)", "does not check the wad"),
        ("free (wad);", "leaks the wad"),
        ("if (isDedicated)\n\t\treturn NULL;", "checks a dedicated server, which draws nothing"),
    ):
        if need not in unusable:
            errs.append("QuakeFS_TargetGameUnusable " + why)
    if "const char *QuakeFS_TargetGameUnusable (void) { return NULL; }" not in s["shim"]:
        errs.append("the dedicated targets have no QuakeFS_TargetGameUnusable")
    if "fn QuakeFS_TargetGameUnusable() -> *const c_char;" not in s["rs"]:
        errs.append("quakefs.rs does not declare the hook")
    if "const char *QuakeFS_TargetGameUnusable (void) { abort(); }" not in s["abi"]:
        errs.append("abi_layout.c has no stub for the hook")
    if " QuakeFS_TargetGameUnusable " not in s["gate"]:
        errs.append("check-rust-quakefs.sh does not look for the hook in every binary")
    if "int FS_IsQuakeData (const char *root, const char *dir);" not in s["h"]:
        errs.append("quakefs.h does not declare FS_IsQuakeData")
    errs += startup_checks(s)
    return errs


def startup_checks(s):
    """-game/-mod at launch (#1242)."""
    errs = []
    try:
        init = block(s["rs"], "pub unsafe extern \"C\" fn FS_Init()")
        start = block(s["rs"], "unsafe fn fs_startup_game(dir: *const c_char)")
        show = block(s["rs"], "pub unsafe extern \"C\" fn FS_PrintStartupNotice()")
        hinit = block(s["host"], "unsafe fn start_client(")
    except ValueError as e:
        return ["startup: " + str(e)]
    if "fs_startup_game(*(*host_parms).argv.add((i + 1) as usize));" not in init:
        errs.append("FS_Init does not check -game")
    if "FS_Gamedir(*(*host_parms).argv" in init:
        errs.append("FS_Init mounts -game unchecked")
    if not re.search(r"if QuakeFS_TargetHasConsole\(\) == 0 \{\s*FS_PrintStartupNotice\(\);\s*\}\s*\}$", init):
        errs.append("the servers never print the startup notice")

    try:
        refuse = start.index("if FS_IsQuakeData(fs_basedir_ptr(), dir) != 0")
        mount = start.index("FS_Gamedir(dir);")
        ask = start.index("let why = QuakeFS_TargetGameUnusable();")
    except ValueError as e:
        return errs + ["fs_startup_game: " + str(e)]
    if "|| FS_IsQuakeData((*host_parms).userdir, dir) != 0" not in start[refuse:mount]:
        errs.append("a Quake copy in the userdir starts as a mod")
    if not re.search(r"\);\s*return;\s*\}", start[refuse:mount]):
        errs.append("Quake's data is mounted after it is refused")
    saved = start.index("q_strlcpy(nopath.as_mut_ptr()")
    if not refuse < saved < mount < ask:
        errs.append("fs_startup_game checks out of order")
    if not re.search(r"if why\.is_null\(\) \{\s*return;", start[ask:]):
        errs.append("every game at launch falls back")
    fallback = start[ask:]
    for need, why in (
        ("fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0);", "keeps the unusable game mounted"),
        ("q_strlcpy((&raw mut fs_gamedir_nopath).cast::<c_char>(), nopath.as_ptr(), MAX_QPATH);",
         "keeps the unusable game's name"),
        ("q_strlcpy((&raw mut FS_GAMEDIR).cast::<c_char>(), gamedir.as_ptr(), MAX_OSPATH);",
         "keeps the unusable game's directory"),
        ("q_strlcpy((&raw mut FS_USERDIR).cast::<c_char>(), userdir.as_ptr(), MAX_OSPATH);",
         "keeps the unusable game's userdir"),
    ):
        if need not in fallback:
            errs.append("the launch fallback " + why)
    if "*notice = 0;" not in show or "CON_Printf(PRINT_NORMAL" not in show:
        errs.append("the startup notice is not printed once")

    con = hinit.find("Con_Init();")
    call = hinit.find("crate::quakefs::FS_PrintStartupNotice();")
    if con < 0 or call < con:
        errs.append("the client prints the startup notice before its console exists")
    if "int QuakeFS_TargetHasConsole (void) { return 0; }" not in s["shim"]:
        errs.append("the servers claim a console of their own")
    if not re.search(r"int QuakeFS_TargetHasConsole \(void\)\n\{\n\treturn 1;\n\}", s["shim"]):
        errs.append("the client prints the startup notice from FS_Init")
    if "fn QuakeFS_TargetHasConsole() -> c_int;" not in s["rs"]:
        errs.append("quakefs.rs does not declare QuakeFS_TargetHasConsole")
    if "int QuakeFS_TargetHasConsole (void) { abort(); }" not in s["abi"]:
        errs.append("abi_layout.c has no stub for QuakeFS_TargetHasConsole")
    if " QuakeFS_TargetHasConsole " not in s["gate"]:
        errs.append("check-rust-quakefs.sh does not look for QuakeFS_TargetHasConsole")
    hint = re.findall(r'holds Quake\'s data, not a Hexen II mod: %s\\n"\.as_ptr\(\),\s*dir,\s*QuakeFS_TargetQuakeDataHint\(\),', s["rs"])
    if len(hint) != 2:
        errs.append("a Quake-data refusal does not say where Quake goes on this target")
    server = re.search(r'#define\tQUAKEFS_SERVER_QUAKE_HINT\t"([^"]*)"', s["shim"])
    if not server or "-quakemaps" not in server.group(1):
        errs.append("the server hint does not point at -quakemaps")
    if not re.search(r"const char \*QuakeFS_TargetQuakeDataHint \(void\)\n\{\n\treturn QUAKEFS_SERVER_QUAKE_HINT;\n\}", s["shim"]):
        errs.append("the servers are not given the -quakemaps hint")
    client = re.search(r"const char \*QuakeFS_TargetQuakeDataHint \(void\)\n\{\n\textern qboolean isDedicated;\n\n"
                       r'\tif \(isDedicated\)\n\t\treturn QUAKEFS_SERVER_QUAKE_HINT;\n\treturn "([^"]*)";', s["shim"])
    if not client or "Mods > Quake" not in client.group(1) or "quake_path" not in client.group(1):
        errs.append("the client is not pointed at quake_path and Mods > Quake")
    if "fn QuakeFS_TargetQuakeDataHint() -> *const c_char;" not in s["rs"]:
        errs.append("quakefs.rs does not declare QuakeFS_TargetQuakeDataHint")
    if "const char *QuakeFS_TargetQuakeDataHint (void) { abort(); }" not in s["abi"]:
        errs.append("abi_layout.c has no stub for QuakeFS_TargetQuakeDataHint")
    if " QuakeFS_TargetQuakeDataHint " not in s["gate"]:
        errs.append("check-rust-quakefs.sh does not look for QuakeFS_TargetQuakeDataHint")
    if "void FS_PrintStartupNotice (void);" not in s["h"]:
        errs.append("quakefs.h does not declare FS_PrintStartupNotice")
    return errs


def check(cc, srcs, td):
    errs = source_checks(srcs)
    if errs:
        return "\n".join(errs)
    return run_pak(srcs["rs"], td) or run_wad(cc, srcs["shim"], td)


MUTANTS = [
    # (what, file, old, new, count)
    ("E1M1 alone is Quake", "rs", "    map && pal\n", "    map\n", 1),
    ("the palette alone is Quake", "rs", "    map && pal\n", "    pal\n", 1),
    ("names compare by case", "rs",
     'map |= name[..len].eq_ignore_ascii_case(b"maps/e1m1.bsp");',
     'map |= &name[..len] == b"maps/e1m1.bsp";', 1),
    ("names compare by prefix", "rs",
     'map |= name[..len].eq_ignore_ascii_case(b"maps/e1m1.bsp");',
     'map |= name[..len].len() >= 13 && name[..13].eq_ignore_ascii_case(b"maps/e1m1.bsp");', 1),
    ("the terminator is ignored", "rs",
     "let len = name.iter().position(|&c| c == 0).unwrap_or(56);",
     "let len = 56;", 1),
    ("a ragged tail counts", "rs", "for entry in dir.chunks_exact(64) {",
     "for entry in dir.chunks(64) {\n        if entry.len() < 56 { map = true; continue; }", 1),
    ("Quake's data in the basedir is let through", "rs",
     "            if FS_IsQuakeData(fs_basedir_ptr(), dir) != 0\n", "            if false\n", 1),
    ("the userdir copy is let through", "rs",
     "                || FS_IsQuakeData((*host_parms).userdir, dir) != 0\n", "", 1),
    ("the fallback keeps the game mounted", "rs",
     "            fs_unwind_searchpaths(FS_BASE_NOMP_SEARCHPATHS, 0);\n            FS_BASE_SEARCHPATHS",
     "            FS_BASE_SEARCHPATHS", 1),
    ("the fallback keeps the gamedir name", "rs",
     "            fs_quake_restore_startup();\n            fs_gamedir_data1();\n",
     "            fs_quake_restore_startup();\n", 1),
    ("the fallback keeps a Quake PAK", "rs",
     "            fs_quake_restore_startup();\n            fs_gamedir_data1", "            fs_gamedir_data1", 1),
    ("no fallback", "rs", "        if !why.is_null() {", "        if false && !why.is_null() {", 1),
    ("the Mods scan lists Quake data", "menu",
     "\t\tif (FS_IsQuakeData(root, alldirs[i]))\n", "\t\tif (0 && FS_IsQuakeData(root, alldirs[i]))\n", 1),
    ("tinyfont is not required", "shim", '\t"tinyfont",\t\t\t\t/* Draw_Init */\n', "", 1),
    ("the sbar lumps are not required", "shim",
     '\t"num_minus", "num_colon", "num_slash",\t/* Sbar_Init */\n', "", 1),
    ("lump names compare by case", "shim",
     "\t\tif (c >= 'A' && c <= 'Z')\n\t\t\tc += 'a' - 'A';\n", "", 1),
    ("a longer lump name matches", "shim",
     "\t\tif (c != (byte)want[k])\n\t\t\treturn false;\n\t\tif (!c)",
     "\t\tif (!want[k])\n\t\t\treturn true;\n\t\tif (c != (byte)want[k])\n\t\t\treturn false;\n\t\tif (!c)", 1),
    ("the header is not checked", "shim", 'memcmp (wad, "WAD2", 4) != 0', "0", 1),
    ("the table bound is off", "shim",
     "(size_t)numlumps > (len - (size_t)infotableofs) / 32", "(size_t)numlumps > (len - (size_t)infotableofs) / 16", 1),
    ("the table start is not bounded", "shim", "(size_t)infotableofs > len ||", "", 1),
    ("a dedicated server is checked", "shim",
     "\tif (isDedicated)\n\t\treturn NULL;\n\twad", "\twad", 1),
    ("the dedicated stub refuses", "shim",
     "const char *QuakeFS_TargetGameUnusable (void) { return NULL; }",
     'const char *QuakeFS_TargetGameUnusable (void) { return "x"; }', 1),
    # at launch (#1242)
    ("-game is mounted unchecked", "rs",
     "            fs_startup_game(*(*host_parms).argv.add((i + 1) as usize));",
     "            FS_Gamedir(*(*host_parms).argv.add((i + 1) as usize));", 1),
    ("Quake's data starts as a mod", "rs",
     ".cast::<c_char>();\n    if FS_IsQuakeData(fs_basedir_ptr(), dir) != 0\n",
     ".cast::<c_char>();\n    if false\n", 1),
    ("a userdir Quake copy starts as a mod", "rs",
     "        || FS_IsQuakeData((*host_parms).userdir, dir) != 0\n    {", "    {", 1),
    ("Quake's data is refused and mounted anyway", "rs",
     "            QuakeFS_TargetQuakeDataHint(),\n        );\n        return;\n    }\n\n    let mut nopath",
     "            QuakeFS_TargetQuakeDataHint(),\n        );\n    }\n\n    let mut nopath", 1),
    # the hint (#1244): the client's menu, a server's command line
    ("a server is pointed at a menu it does not have", "shim",
     "\treturn QUAKEFS_SERVER_QUAKE_HINT;\n}", '\treturn "point quake_path at it and pick a mode from Mods > Quake";\n}', 1),
    ("a dedicated client is pointed at the menu", "shim",
     "\tif (isDedicated)\n\t\treturn QUAKEFS_SERVER_QUAKE_HINT;\n\treturn \"point", "\treturn \"point", 1),
    ("the runtime refusal says nothing of where Quake goes", "rs",
     "                    dir,\n                    QuakeFS_TargetQuakeDataHint(),\n",
     '                    dir,\n                    c"".as_ptr(),\n', 1),
    ("the launch refusal says nothing of where Quake goes", "rs",
     "            dir,\n            QuakeFS_TargetQuakeDataHint(),\n",
     '            dir,\n            c"".as_ptr(),\n', 1),
    ("no fallback at launch", "rs", "    if why.is_null() {\n        return;\n    }",
     "    if true {\n        return;\n    }", 1),
    ("the launch fallback keeps the game mounted", "rs",
     "    );\n    fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0);\n    q_strlcpy(", "    );\n    q_strlcpy(", 1),
    ("the launch fallback keeps the game's name", "rs",
     "    q_strlcpy((&raw mut fs_gamedir_nopath).cast::<c_char>(), nopath.as_ptr(), MAX_QPATH);\n", "", 1),
    ("the servers never print the notice", "rs",
     "    if QuakeFS_TargetHasConsole() == 0 {\n        FS_PrintStartupNotice();\n    }\n", "", 1),
    ("the client never prints the notice", "host", "crate::quakefs::FS_PrintStartupNotice();", "", 1),
    ("the servers wait for a console", "shim",
     "int QuakeFS_TargetHasConsole (void) { return 0; }", "int QuakeFS_TargetHasConsole (void) { return 1; }", 1),
    ("the client prints before its console", "shim",
     "int QuakeFS_TargetHasConsole (void)\n{\n\treturn 1;", "int QuakeFS_TargetHasConsole (void)\n{\n\treturn 0;", 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:60], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


def main():
    cc = os.environ.get("CC", "cc")
    srcs = {k: p.read_text() for k, p in FILES.items()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL:\n" + err)
        missed = []
        for name, which, old, new, count in MUTANTS:
            if not check(cc, apply(srcs, which, old, new, count), td):
                missed.append(name)
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS Quake's data is no Hexen II mod, and neither a game switch nor -game at launch is fatal "
          "(#1238, #1242): "
          "%d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
