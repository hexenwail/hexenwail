#!/usr/bin/env python3
"""The Single Player menu reaches the maps browser (uhexen2-4hpt).

Ironwail's Single Player menu ends in a "Levels" entry that opens its maps
browser, and Esc there comes back to Single Player.  menu.c does the same with
a LEVELS row after NEW, LOAD, SAVE and, with Portals of Praevus, OLD MISSION
and PORTALS INTRO.  Three things hold it, and each is pinned here:

  1. LEVELS is drawn on the last row (SP_LEVELS_ROW), whose index moves with
     GAME_PORTALS: 3 without Portals, 5 with it.
  2. Enter on that row is handled BEFORE M_SinglePlayer_Key's switch.  Without
     Portals LEVELS is row 3, and the switch's `case 3:` is OLD MISSION, which
     falls through into starting a new game: put the test after the switch,
     or as a case in it, and LEVELS starts a game instead.
  3. Esc in the maps browser returns to Single Player, not the main menu.

Checked live under Xvfb on the demo data and on retail Portals: LEVELS opens
the browser from row 3 and from row 5, Esc comes back, OLD MISSION is still
row 3 with Portals.
"""
from pathlib import Path
import re
import sys

src = (Path(__file__).resolve().parents[1] / "engine/hexen2/menu.c").read_text()
fail = []


def body(name):
    m = re.search(r"static void %s \(int key\)\s*\{(.*?)\n\}" % name, src, re.S)
    if not m:
        sys.exit("FAIL: no %s in menu.c" % name)
    return m.group(1)


draw = re.search(r"static void M_SinglePlayer_Draw \(void\)\s*\{(.*?)\n\}", src, re.S)
if not draw or not re.search(r'M_DrawBigString \(72, 60 \+ \(SP_LEVELS_ROW \* 20\), "LEVELS"\)', draw.group(1)):
    fail.append("M_SinglePlayer_Draw must draw LEVELS on SP_LEVELS_ROW")
if not re.search(r"#define SP_LEVELS_ROW\s+\(M_SinglePlayer_Items \(\) - 1\)", src):
    fail.append("SP_LEVELS_ROW must be the last row, M_SinglePlayer_Items () - 1")

key = body("M_SinglePlayer_Key")
enter = key[key.index("case K_ENTER:"):] if "case K_ENTER:" in key else ""
levels = enter.find("if (m_singleplayer_cursor == SP_LEVELS_ROW)")
switch = enter.find("switch (m_singleplayer_cursor)")
if levels < 0 or switch < 0 or levels > switch:
    fail.append("Enter on SP_LEVELS_ROW must be handled before the switch: "
                "without Portals it is row 3, the switch's OLD MISSION case")
elif "M_Menu_Maps_f ();" not in enter[levels:switch]:
    fail.append("Enter on SP_LEVELS_ROW must open M_Menu_Maps_f")
if re.search(r"SINGLEPLAYER_ITEMS\s*\+\s*SP_PORTALS_ITEMS\s*\)?\s*;", key):
    fail.append("M_SinglePlayer_Key wraps on a row count without LEVELS; use M_SinglePlayer_Items ()")

maps = body("M_Maps_Key")
esc = maps[maps.index("case K_ESCAPE:"):] if "case K_ESCAPE:" in maps else ""
esc = esc[:esc.find("break;\n\n") if "break;\n\n" in esc else len(esc)]
if "M_Menu_SinglePlayer_f ();" not in esc or "M_Menu_Main_f ();" in esc:
    fail.append("Esc in the maps browser must return to M_Menu_SinglePlayer_f, not the main menu")

for f in fail:
    print("FAIL: " + f)
if fail:
    sys.exit(1)
print("PASS the Single Player menu's LEVELS row opens the maps browser, and Esc comes back (uhexen2-4hpt)")
