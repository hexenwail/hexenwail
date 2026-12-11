#!/usr/bin/env python3
"""HWCL_LoadModels re-resolves every class model on each load (GitHub #689).

A local game before a HexenWorld connect points player_models[] at slots
CL_ParseServerInfo reserved with Mod_FindName.  Mod_ClearAll wipes, name and
all, every slot that is not a cache-held alias model, so a pointer to a slot
that never loaded (the Demoness's, when the local progs did not precache her)
goes stale.  HWCL_LoadModels used to resolve a class model only when its
pointer was NULL, kept the stale one, and the client died at signon as the
Demoness: R_TranslatePlayerSkin -> Mod_Extradata -> "Mod_LoadModel:  not
found".

This pins:
- HWCL_LoadModels assigns every player_models[i] from Mod_ForName with no
  NULL test in front of it;
- it does so after the precache loop that follows Mod_ClearAll's caller, i.e.
  inside HWCL_LoadModels and nowhere conditional;
- Mod_ClearAll still wipes non-alias slots whole (the reason the pointer can
  go stale), so if that ever changes this test says to revisit the fix;
- player_names lists all five classes, succubus.mdl last.

A source pin: the live check is tools/hw-muzzle-demoness.steps.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
errors = []


def body(text, signature):
    i = text.find(signature)
    if i < 0:
        errors.append(f"missing: {signature}")
        return ""
    j = text.index("{", i)
    depth = 0
    for k in range(j, len(text)):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return text[j:k + 1]
    errors.append(f"unterminated: {signature}")
    return ""


def strip_comments(s):
    return re.sub(r"/\*.*?\*/", "", s, flags=re.S)


cl_hw = (ROOT / "engine/hexen2/cl_hw.c").read_text()
load = strip_comments(body(cl_hw, "static qboolean HWCL_LoadModels (void)"))

names = re.search(r"player_names\[MAX_PLAYER_CLASS\]\s*=\s*\{([^}]*)\}", load)
if not names:
    errors.append("HWCL_LoadModels: no player_names[MAX_PLAYER_CLASS] table")
else:
    listed = re.findall(r'"([^"]+)"', names.group(1))
    want = ["models/paladin.mdl", "models/crusader.mdl", "models/necro.mdl",
            "models/assassin.mdl", "models/succubus.mdl"]
    if listed != want:
        errors.append(f"player_names is {listed}, want {want}")

loop = re.search(
    r"for\s*\(\s*i\s*=\s*0\s*;\s*i\s*<\s*MAX_PLAYER_CLASS\s*;\s*i\+\+\s*\)\s*"
    r"player_models\[i\]\s*=\s*Mod_ForName\s*\(\s*player_names\[i\]\s*,\s*false\s*\)\s*;",
    load)
if not loop:
    errors.append("HWCL_LoadModels: player_models[i] is not assigned from "
                  "Mod_ForName unconditionally for every class (#689)")
if re.search(r"if\s*\(\s*!\s*player_models\s*\[", load):
    errors.append("HWCL_LoadModels: a NULL test on player_models[] is back; a "
                  "wiped slot's stale pointer then survives the connect (#689)")

gl_model = (ROOT / "engine/h2shared/gl_model.c").read_text()
clear = strip_comments(body(gl_model, "void Mod_ClearAll (void)"))
if clear and not re.search(r"memset\s*\(\s*mod\s*,\s*0\s*,\s*sizeof\s*\(\s*qmodel_t\s*\)\s*\)", clear):
    errors.append("Mod_ClearAll no longer zeroes non-alias slots whole: "
                  "revisit #689's comment in HWCL_LoadModels")

if errors:
    for e in errors:
        print("FAIL:", e)
    sys.exit(1)
print("PASS HWCL_LoadModels re-resolves all five class models on every load, "
      "with no NULL test to keep a slot Mod_ClearAll wiped (#689)")
