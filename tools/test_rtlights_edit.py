#!/usr/bin/env python3
"""Gate test for the in-game .rtlights editor (#1304 L2):
- compiles and runs engine/tests/rtlights_edit_test.c against r_rtlights_parse.c
- verifies r_editlights cvars, commands, save/reload/spawn/edit/remove/move/lock,
  clipboard copy/paste, and editor cursor highlight wiring in gl_rtlights.c
- verifies mutations fail the gate
"""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GL_RTL = ROOT / "engine/h2shared/gl_rtlights.c"
PARSE_C = ROOT / "engine/h2shared/r_rtlights_parse.c"
TEST_C = ROOT / "engine/tests/rtlights_edit_test.c"


def extract_fn(text: str, sig: str) -> str:
    m = re.search(rf"^{re.escape(sig)}\s*\n?\{{", text, re.M)
    if not m:
        raise AssertionError(f"missing function {sig}")
    pos = m.end()
    depth = 1
    while depth and pos < len(text):
        ch = text[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
        pos += 1
    return text[m.start():pos]


def check_wiring(src: str) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    req('#include "r_rtlights_edit.h"' in src, "gl_rtlights.c must include r_rtlights_edit.h")

    init = extract_fn(src, "void R_RTLights_Init (void)")
    for cvar in ("&r_editlights", "&r_editlights_cursordistance",
                 "&r_editlights_cursorpushback", "&r_editlights_cursorpushoff",
                 "&r_editlights_cursorgrid"):
        req(f"Cvar_RegisterVariable ({cvar});" in init, f"missing cvar registration {cvar}")

    for cmd in ("r_editlights_help", "r_editlights_clear", "r_editlights_reload",
                "r_editlights_importlightentitiesfrommap", "r_editlights_spawn",
                "r_editlights_remove", "r_editlights_move", "r_editlights_edit",
                "r_editlights_editall", "r_editlights_toggleshadow",
                "r_editlights_togglecorona", "r_editlights_copyinfo",
                "r_editlights_pasteinfo", "r_editlights_lock", "r_editlights_save"):
        req(f'Cmd_AddCommand ("{cmd}"' in init, f"missing command registration {cmd}")

    save = extract_fn(src, "static void R_EditLights_Save_f (void)")
    req("RTL_FormatLight (" in save and "FS_WriteFile (" in save,
        "R_EditLights_Save_f must serialize via RTL_FormatLight and write via FS_WriteFile")

    spawn = extract_fn(src, "static void R_EditLights_Spawn_f (void)")
    req("RTL_InitDefaultLight (" in spawn and "RTL_RebuildLeafBits ()" in spawn,
        "R_EditLights_Spawn_f must initialize default light and rebuild leaf bits")

    edit = extract_fn(src, "static void R_EditLights_Edit_f (void)")
    req("RTL_ApplyProperty (" in edit, "R_EditLights_Edit_f must use RTL_ApplyProperty")

    draw = extract_fn(src, "void R_RTLights_DrawDebug (void)")
    req("r_editlights.integer" in draw and "RTL_UpdateEditorCursor ()" in draw,
        "R_RTLights_DrawDebug must activate and update cursor under r_editlights")

    load = extract_fn(src, "static void RTL_LoadLights (rtl_source_t source)")
    req("rtl_edit_selected = -1;" in load and "rtl_edit_locked = false;" in load,
        "RTL_LoadLights must clear editor selection and lock")

    return errs


def run_unit_test() -> None:
    cc = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory(prefix="rtl_edit.") as td:
        exe = Path(td) / "rtlights_edit_test"
        subprocess.run(
            [cc, "-std=c99", "-O1", "-Wall", "-Wextra", "-Werror",
             f"-I{ROOT / 'engine/h2shared'}",
             str(PARSE_C), str(TEST_C), "-lm", "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def run_mutants(src: str) -> None:
    mutants = [
        ("drop r_editlights cvar", lambda s: s.replace("Cvar_RegisterVariable (&r_editlights);", "")),
        ("drop r_editlights_cursorgrid cvar", lambda s: s.replace("Cvar_RegisterVariable (&r_editlights_cursorgrid);", "")),
        ("drop r_editlights_spawn cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_spawn"', '/* drop */ ("r_editlights_spawn"')),
        ("drop r_editlights_remove cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_remove"', '/* drop */ ("r_editlights_remove"')),
        ("drop r_editlights_move cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_move"', '/* drop */ ("r_editlights_move"')),
        ("drop r_editlights_edit cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_edit"', '/* drop */ ("r_editlights_edit"')),
        ("drop r_editlights_editall cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_editall"', '/* drop */ ("r_editlights_editall"')),
        ("drop r_editlights_save cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_save"', '/* drop */ ("r_editlights_save"')),
        ("drop r_editlights_lock cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_lock"', '/* drop */ ("r_editlights_lock"')),
        ("drop r_editlights_copyinfo cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_copyinfo"', '/* drop */ ("r_editlights_copyinfo"')),
        ("drop r_editlights_pasteinfo cmd", lambda s: s.replace('Cmd_AddCommand ("r_editlights_pasteinfo"', '/* drop */ ("r_editlights_pasteinfo"')),
        ("drop FS_WriteFile in Save", lambda s: s.replace("FS_WriteFile (", "/* drop */ (")),
        ("drop RTL_RebuildLeafBits in Spawn", lambda s: s.replace("RTL_InitDefaultLight (", "/* drop */ (")),
        ("drop RTL_UpdateEditorCursor in DrawDebug", lambda s: s.replace("RTL_UpdateEditorCursor ();", "")),
        ("drop selection reset in LoadLights", lambda s: s.replace("rtl_edit_selected = -1;", "")),
    ]
    for name, fn in mutants:
        m = fn(src)
        assert m != src, f"mutant had no effect: {name}"
        errs = check_wiring(m)
        assert errs, f"mutant survived: {name}"
    print(f"PASS rtlights editor (#1304 L2): round-trip/math tests + wiring ({len(mutants)} mutants caught)")


def main() -> int:
    run_unit_test()
    src = GL_RTL.read_text()
    errs = check_wiring(src)
    if errs:
        for e in errs:
            print("FAIL:", e, file=sys.stderr)
        return 1
    run_mutants(src)
    return 0


if __name__ == "__main__":
    sys.exit(main())
