#!/usr/bin/env python3
"""Gate test for Ironwail-style menu mouse navigation (#3942):
- right-click (MOUSE2) and side-back (MOUSE4) delivery and back navigation
- hover across Setup, Net, LanConfig, GameOptions, ServerList
- Help left-click page advance
- draggable / page-clickable scrollbars on Maps, Keys, jsHexen2 Progs, Mods
- empty-space click rejection and canvas bounds across menus
"""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MENU_C = ROOT / "engine/hexen2/menu.c"
INPUT_RS = ROOT / "engine/rust/src/platform_input.rs"
ORIG_C = ROOT / "engine/rust/platform_input/tests/original.c"
PTR_H = ROOT / "engine/h2shared/menu_pointer.h"
PTR_TEST = ROOT / "engine/tests/menu_pointer_test.c"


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


def check_wiring(menu_src: str, input_rs: str, orig_c: str) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    # 1. Input layer delivers MOUSE2 and MOUSE4 in key_menu while filtering MOUSE3/MOUSE5.
    req("const MOUSE2: i32 = 201;" in input_rs and "const MOUSE4: i32 = 205;" in input_rs,
        "platform_input.rs must define MOUSE2 (201) and MOUSE4 (205)")
    req("else if key != MOUSE2 && key != MOUSE4 {" in input_rs,
        "platform_input.rs must allow MOUSE2 and MOUSE4 in key_menu")
    req("else if (key != K_MOUSE2 && key != K_MOUSE4)" in orig_c,
        "platform_input/tests/original.c must stay in sync with platform_input.rs")

    # 2. M_Keydown maps K_MOUSE2 and K_MOUSE4 -> K_ESCAPE (gated on button bit & ui_mouse).
    kd = extract_fn(menu_src, "void M_Keydown (int key, qboolean repeat)")
    req("else if (key == K_MOUSE2 || key == K_MOUSE4)" in kd,
        "M_Keydown must handle K_MOUSE2 and K_MOUSE4")
    req("MENU_MOUSE_RIGHT" in kd and "MENU_MOUSE_X1" in kd,
        "M_Keydown must verify MENU_MOUSE_RIGHT / MENU_MOUSE_X1 pointer bits")
    req("!ui_mouse.integer" in kd and "key = K_ESCAPE;" in kd,
        "M_Keydown must gate back-click on ui_mouse and map to K_ESCAPE")

    # 3. Help screen advances on left-click (K_ENTER).
    hk = extract_fn(menu_src, "static void M_Help_Key (int key)")
    req("case K_ENTER:" in hk, "M_Help_Key must handle K_ENTER for left-click page advance")

    # 4. Hover on Setup, Net, LanConfig, GameOptions, ServerList.
    req("M_MouseToTableItem (menu_mouse_y, setup_cursor_table, NUM_SETUP_CMDS" in
        extract_fn(menu_src, "static void M_Setup_Draw (void)"),
        "M_Setup_Draw must hover setup_cursor_table")
    req("M_MouseToMenuItem (menu_mouse_y, 72, 20, items)" in
        extract_fn(menu_src, "static void M_Net_Draw (void)"),
        "M_Net_Draw must hover protocol rows")
    req("M_MouseToTableItem (menu_mouse_y, lanConfig_cursor_table, items" in
        extract_fn(menu_src, "static void M_LanConfig_Draw (void)"),
        "M_LanConfig_Draw must hover lanConfig_cursor_table")
    req("M_MouseToTableItem (menu_mouse_y, gameoptions_cursor_table, NUM_GAMEOPTIONS, 28" in
        extract_fn(menu_src, "static void M_GameOptions_Draw (void)"),
        "M_GameOptions_Draw must hover gameoptions_cursor_table (+28)")
    req("M_MouseToMenuItem (menu_mouse_y, 60, 8, hostCacheCount)" in
        extract_fn(menu_src, "static void M_ServerList_Draw (void)"),
        "M_ServerList_Draw must hover server rows")

    # 5. Scrollbars (MenuScrollbar_Layout + drag + page) on Maps, Keys, Jsp, Mods.
    for fn_sig, sb_var in [
        ("static void M_Maps_Draw (void)", "&maps_sb"),
        ("static void M_Keys_Draw (void)", "&keys_sb"),
        ("static void M_Jsp_Draw (void)", "&jsp_sb"),
    ]:
        body = extract_fn(menu_src, fn_sig)
        req(f"MenuScrollbar_Layout ({sb_var}," in body and f"MenuScrollbar_CellIsThumb ({sb_var}," in body,
            f"{fn_sig} must lay out and render scrollbar via MenuScrollbar_Layout/CellIsThumb")

    think = extract_fn(menu_src, "static void M_Pointer_Think (void)")
    for drag_fn in ("M_Mods_DragScrollbar ()", "M_Maps_DragScrollbar ()",
                    "M_Keys_DragScrollbar ()", "M_Jsp_DragScrollbar ()"):
        req(drag_fn in think, f"M_Pointer_Think must dispatch {drag_fn}")

    # 6. M_MousePress delegates scrollable menus, checks canvas bounds, and resolves rows.
    mp = extract_fn(menu_src, "static qboolean M_MousePress (void)")
    for sym in ("M_Mods_MousePress ()", "M_Maps_MousePress ()",
                "M_Keys_MousePress ()", "M_Jsp_MousePress ()",
                "if (!MenuPointer_OnCanvas (vx))\n\t\treturn true;",
                "case m_options:", "case m_display:",
                "case m_setup:", "case m_net:", "case m_lanconfig:",
                "case m_gameoptions:", "case m_slist:"):
        req(sym in mp, f"M_MousePress must handle {sym}")

    # 7. Keys hover bounded to visible rows and before draw.
    kd_draw = extract_fn(menu_src, "static void M_Keys_Draw (void)")
    req("M_MouseToMenuItem(menu_mouse_y, 80, 8, shown)" in kd_draw,
        "M_Keys_Draw must bound hover to visible rows (shown)")

    return errs


def run_pointer_test() -> None:
    cc = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory(prefix="menu_ptr.") as td:
        exe = Path(td) / "menu_pointer_test"
        subprocess.run(
            [cc, "-std=c99", "-Wall", "-Wextra", "-Werror",
             f"-I{ROOT / 'engine/h2shared'}", str(PTR_TEST), "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
    print("PASS menu_pointer_test")


def run_mutants(menu_src: str, input_rs: str, orig_c: str) -> None:
    mutants = [
        ("drop MOUSE2/MOUSE4 in platform_input.rs",
         lambda m, r, o: (m, r.replace("else if key != MOUSE2 && key != MOUSE4 {", "else {"), o)),
        ("desync original.c",
         lambda m, r, o: (m, r, o.replace("else if (key != K_MOUSE2 && key != K_MOUSE4)", "else"))),
        ("drop K_MOUSE2/K_MOUSE4 in M_Keydown",
         lambda m, r, o: (m.replace("else if (key == K_MOUSE2 || key == K_MOUSE4)", "else if (0)"), r, o)),
        ("drop ui_mouse gate on back click",
         lambda m, r, o: (m.replace("if (repeat || !pointer || !ui_mouse.integer)", "if (repeat || !pointer)"), r, o)),
        ("drop K_ENTER in M_Help_Key",
         lambda m, r, o: (m.replace("\tcase K_ENTER:\n\tcase K_UPARROW:\n\tcase K_RIGHTARROW:\n\t\tm_entersound = true;\n\t\tif (++help_page", "\tcase K_UPARROW:\n\tcase K_RIGHTARROW:\n\t\tm_entersound = true;\n\t\tif (++help_page"), r, o)),
        ("drop M_Setup_Draw hover",
         lambda m, r, o: (m.replace("M_MouseToTableItem (menu_mouse_y, setup_cursor_table, NUM_SETUP_CMDS, 0, 8)", "-1"), r, o)),
        ("drop M_Net_Draw hover",
         lambda m, r, o: (m.replace("M_MouseToMenuItem (menu_mouse_y, 72, 20, items)", "-1"), r, o)),
        ("drop M_LanConfig_Draw hover",
         lambda m, r, o: (m.replace("M_MouseToTableItem (menu_mouse_y, lanConfig_cursor_table, items, 0, 8)", "-1"), r, o)),
        ("drop M_GameOptions_Draw hover",
         lambda m, r, o: (m.replace("M_MouseToTableItem (menu_mouse_y, gameoptions_cursor_table, NUM_GAMEOPTIONS, 28, 8)", "-1"), r, o)),
        ("drop M_ServerList_Draw hover",
         lambda m, r, o: (m.replace("M_MouseToMenuItem (menu_mouse_y, 60, 8, hostCacheCount)", "-1"), r, o)),
        ("drop M_Maps_DragScrollbar dispatch",
         lambda m, r, o: (m.replace("M_Maps_DragScrollbar ();", ""), r, o)),
        ("drop M_Keys_DragScrollbar dispatch",
         lambda m, r, o: (m.replace("M_Keys_DragScrollbar ();", ""), r, o)),
        ("drop M_Jsp_DragScrollbar dispatch",
         lambda m, r, o: (m.replace("M_Jsp_DragScrollbar ();", ""), r, o)),
        ("drop canvas bounds check in M_MousePress",
         lambda m, r, o: (m.replace("if (!MenuPointer_OnCanvas (vx))\n\t\treturn true;", ""), r, o)),
        ("drop M_Maps_MousePress dispatch",
         lambda m, r, o: (m.replace("return M_Maps_MousePress ();", "return false;"), r, o)),
    ]
    for name, fn in mutants:
        mm, mr, mo = fn(menu_src, input_rs, orig_c)
        assert (mm, mr, mo) != (menu_src, input_rs, orig_c), f"mutant had no effect: {name}"
        errs = check_wiring(mm, mr, mo)
        assert errs, f"mutant survived: {name}"
    print(f"PASS menu mouse nav (#3942): pointer unit tests + wiring ({len(mutants)} mutants caught)")


def main() -> int:
    run_pointer_test()
    menu_src = MENU_C.read_text()
    input_rs = INPUT_RS.read_text()
    orig_c = ORIG_C.read_text()
    errs = check_wiring(menu_src, input_rs, orig_c)
    if errs:
        for e in errs:
            print("FAIL:", e, file=sys.stderr)
        return 1
    run_mutants(menu_src, input_rs, orig_c)
    return 0


if __name__ == "__main__":
    sys.exit(main())
