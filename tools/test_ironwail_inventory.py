#!/usr/bin/env python3
"""tools/ironwail_inventory.py, and the Ironwail defaults the 2026-12-18 audit pinned.

Part one runs the inventory parser on small fixtures: the cvar_t and CvarC
initializer shapes both trees use, registrations the C and the Rust ports
make, aliases, dedicated-server-only declarations, macro defaults, and the
drift comparison itself.  A parser that silently drops a shape reports less
drift than there is, which is the failure worth catching.

Part two reads this tree (no Ironwail clone needed, so CI can run it):

  * every cvar a menu slider table writes is CVAR_ARCHIVE.  fov, cl_bob and
    cl_rollangle were Game Options sliders that a restart threw away, because
    the cvars behind them were never written to config.cfg (#11 audit);
  * PINS: the (default, archive) pairs that now equal Ironwail d5979e28's
    and must stay equal.

Part three mutates the source text the checks read, once per pin and once
for the slider rule, and requires every mutant to fail.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ironwail_inventory as ii  # noqa: E402

MENU = "engine/hexen2/menu.c"

# name -> (default, archived), Ironwail d5979e28's values.
PINS = {
    "fov": ("90", True),            # Quake/gl_screen.c
    "cl_bob": ("0.02", True),       # Quake/view.c
    "cl_rollangle": ("2.0", True),  # Quake/view.c
    "cl_confirmquit": ("2", True),  # Quake/host_cmd.c; 2 = Classic
    "r_showbboxes_links": ("3", False),    # Quake/gl_rmain.c; #1271
    "r_showbboxes_targets": ("1", False),  # Quake/gl_rmain.c; #1271
    "con_notifyfade": ("0", True),         # Quake/console.c; #1273
    "con_notifyfadetime": ("0.5", True),   # Quake/console.c; #1273
    "scr_conspeed": ("2000", True),        # Quake/gl_screen.c; #1273
    "r_novis": ("0", True),                # Quake/gl_rmain.c; #1273, both renderers
}

failures = []


def check(cond, msg):
    if not cond:
        failures.append(msg)


# ---------------------------------------------------------------- part one

C_FIXTURE = r'''
#define SPEED 44100
// cvar_t commented = {"commented", "1", CVAR_ARCHIVE};
/* cvar_t blocked = {"blocked", "1", CVAR_NONE}; */
cvar_t	plain = {"plain", "0", CVAR_ARCHIVE};
static cvar_t	multi = {"multi",
	"a,b,"
	"c", CVAR_NONE};
cvar_t	macro = {"macro", STRINGIFY(SPEED), CVAR_ARCHIVE|CVAR_NOTIFY};
cvar_t	noflags = {"noflags", "x"};
cvar_t	slash = {"slash", "a//b", CVAR_NONE};
static cvar_t	alias_plain = {"plain_alias", "9", CVAR_NONE};
#if defined(SERVERONLY)
static cvar_t	roll = {"roll", "2.0", CVAR_NONE};
#else
cvar_t	roll2 = {"roll", "2.0", CVAR_ARCHIVE};
#endif
void Init (void)
{
	Cvar_RegisterVariable (&plain);
	Cvar_RegisterVariable (&multi);
	Cvar_RegisterVariable (&macro);
	Cvar_RegisterVariable (&slash);
	Cvar_RegisterAlias (&alias_plain, &plain);
	Cvar_RegisterVariable (&roll);
	Cvar_RegisterVariable (&roll2);
	Cmd_AddCommand ("doit", Do_f);
	Cmd_AddCommand_ClientCommand ("say", Say_f);
	// Cmd_AddCommand ("ghost", Ghost_f);
}
'''

RS_FIXTURE = r'''
static mut SHOWDROP: CvarC = CvarC {
    name: c"showdrop".as_ptr(),
    string: c"0".as_ptr() as *mut c_char,
    flags: CVAR_ARCHIVE,
    value: 0.0,
};
pub unsafe fn init(f: &Fields, g: &Fields) {
    Cvar_RegisterVariable(&raw mut SHOWDROP);
    Cvar_RegisterVariable(f.spectalk);
    for var in [g.damagescale, g.tomemode] {
        Cvar_RegisterVariable(var);
    }
    Cmd_AddCommand(c"rustcmd".as_ptr(), Some(rust_cmd));
}
'''

HW_FIXTURE = r'''
cvar_t	sv_spectalk = {"sv_spectalk", "1", CVAR_NONE};
cvar_t	damageScale = {"damagescale", "1", CVAR_NONE};
cvar_t	tomeMode = {"tomemode", "0", CVAR_NONE};
cvar_t	orphan = {"orphan", "0", CVAR_NONE};
'''

inv = ii.inventory(iter([("engine/a.c", C_FIXTURE), ("engine/b.rs", RS_FIXTURE),
                         ("engine/hexenworld/server/c.c", HW_FIXTURE)]))
cv = inv["cvars"]
check("commented" not in cv and "blocked" not in cv, "a commented-out cvar was parsed")
check(cv["plain"][0]["default"] == "0" and cv["plain"][0]["archive"], "plain cvar misread")
check(cv["multi"][0]["default"] == "a,b,c", "adjacent string literals not concatenated")
check(cv["macro"][0]["default"] == "44100" and cv["macro"][0]["archive"],
      "STRINGIFY(define) default or OR-ed flags misread: %r" % cv["macro"])
check(cv["noflags"][0]["default"] == "x" and not cv["noflags"][0]["archive"],
      "initializer without flags misread")
check(cv["slash"][0]["default"] == "a//b", "a // inside a string was taken as a comment")
alias = cv["plain_alias"][0]
check(alias.get("alias_of") == "plain" and alias["archive"] and alias["default"] == "0",
      "an alias did not take its target's default and flags: %r" % alias)
roll = sorted(d["path"] for d in cv["roll"])
check(roll == ["engine/a.c", "engine/a.c [SERVERONLY]"],
      "SERVERONLY arm not told apart from its #else: %r" % roll)
check(cv["showdrop"][0]["archive"], "Rust CvarC flags misread")
check(set(inv["cmds"]) == {"doit", "say", "rustcmd"},
      "commands misread: %r" % sorted(inv["cmds"]))
unreg = sorted(d[1] for d in inv["unregistered"])
check(unreg == ["noflags", "orphan"],
      "registration through &var, alias, f.field, a loop or a dropped prefix "
      "missed, or an unregistered cvar passed: %r" % unreg)

check(ii.canon("1.0") == ii.canon("1") and ii.canon("auto") != ii.canon("0"),
      "numeric defaults not compared as numbers")

IW = ii.inventory(iter([("Quake/x.c", r'''
cvar_t a = {"roll", "2.0", CVAR_ARCHIVE};
cvar_t b = {"plain", "1", CVAR_ARCHIVE};
cvar_t c = {"onlythem", "1", CVAR_NONE};
cvar_t d = {"noted", "1", CVAR_NONE};
''')]))
DOC = "## Scorecard\n`noted`\n## Default and archive drift\n`plain` deliberate\n## Next\n"
res = ii.compare(IW, inv, DOC)
check([d["name"] for d in res["default_drift"]] == ["plain"],
      "default drift wrong: %r" % res["default_drift"])
check(res["archive_drift"] == [],
      "a dedicated-server copy counted as archive drift: %r" % res["archive_drift"])
check(res["unrecorded_drift"] == [], "drift recorded in its section reported as new")
check(res["ironwail_only_cvars"] == {"in_scorecard": ["noted"],
                                     "not_in_scorecard": ["onlythem"]},
      "ironwail-only split wrong: %r" % res["ironwail_only_cvars"])
res2 = ii.compare(IW, inv, DOC.replace("`plain` deliberate", ""))
check(res2["unrecorded_drift"] == ["plain"], "unrecorded drift not reported")


# ---------------------------------------------------------------- part two

def slider_cvars(menu_text):
    """Cvar names in menu.c's menuslider_t tables."""
    text = ii.strip_c_comments(menu_text)
    names = set()
    for table in re.finditer(r"static\s+const\s+menuslider_t\s+\w+\[\]\s*=\s*\{(.*?)\n\};",
                             text, re.S):
        names |= set(re.findall(r"\{\s*\w+\s*,\s*\"(\w+)\"", table.group(1)))
    return names


def client(decls):
    return [d for d in decls if not ii.SERVER_PATH.search(d["path"])]


def tree_problems(files):
    """Everything part two objects to, for a {path: text} snapshot."""
    problems = []
    inv = ii.inventory(iter(sorted(files.items())))
    sliders = slider_cvars(files[MENU])
    if len(sliders) < 20:
        problems.append("only %d slider cvars found in %s; the table shape changed"
                        % (len(sliders), MENU))
    for name in sorted(sliders):
        decls = client(inv["cvars"].get(name, []))
        if not decls:
            continue    # a slider over a cvar this parser cannot see is not this test's
        bad = [d["path"] for d in decls if not d["archive"]]
        if bad:
            problems.append("menu slider cvar %s is not archived in %s" % (name, bad))
    for name, (default, archive) in sorted(PINS.items()):
        decls = client(inv["cvars"].get(name, []))
        if not decls:
            problems.append("pinned cvar %s not found" % name)
        for d in decls:
            if ii.canon(d["default"]) != ii.canon(default) or d["archive"] != archive:
                problems.append("%s in %s is (%r, archive=%s); Ironwail's is (%r, %s)"
                                % (name, d["path"], d["default"], d["archive"],
                                   default, archive))
    return problems


files = dict(ii.our_files(ii.ROOT))
for p in tree_problems(files):
    failures.append(p)


# -------------------------------------------------------------- part three

MUTANTS = [
    ("fov unarchived (GL)", "engine/h2shared/gl_screen.c",
     '{"fov", "90", CVAR_ARCHIVE}', '{"fov", "90", CVAR_NONE}'),
    ("fov unarchived (software)", "engine/h2shared/screen.c",
     '{"fov", "90", CVAR_ARCHIVE}', '{"fov", "90", CVAR_NONE}'),
    ("cl_bob unarchived", "engine/rust/src/cl_view.rs",
     'c"cl_bob", c"0.02", CVAR_ARCHIVE', 'c"cl_bob", c"0.02", 0'),
    ("cl_rollangle unarchived", "engine/rust/src/cvar.rs",
     'c"cl_rollangle", c"2.0", if CLIENT { CVAR_ARCHIVE } else { 0 }', 'c"cl_rollangle", c"2.0", 0'),
    ("cl_confirmquit back to 1", "engine/rust/src/host_commands.rs",
     'CvarC::new(c"cl_confirmquit", c"2", CVAR_ARCHIVE)',
     'CvarC::new(c"cl_confirmquit", c"1", CVAR_ARCHIVE)'),
    ("r_showbboxes_links back to 0", "engine/hexen2/gl_rmain.c",
     '{"r_showbboxes_links", "3", CVAR_NONE}', '{"r_showbboxes_links", "0", CVAR_NONE}'),
    ("r_showbboxes_targets back to 0", "engine/hexen2/gl_rmain.c",
     '{"r_showbboxes_targets", "1", CVAR_NONE}', '{"r_showbboxes_targets", "0", CVAR_NONE}'),
    ("con_notifyfade back on", "engine/hexen2/console.c",
     '{"con_notifyfade", "0", CVAR_ARCHIVE}', '{"con_notifyfade", "1", CVAR_ARCHIVE}'),
    ("con_notifyfadetime back to 1", "engine/hexen2/console.c",
     '{"con_notifyfadetime", "0.5", CVAR_ARCHIVE}', '{"con_notifyfadetime", "1", CVAR_ARCHIVE}'),
    ("scr_conspeed back to 300", "engine/h2shared/scr_console.inc",
     '{"scr_conspeed", "2000", CVAR_ARCHIVE}', '{"scr_conspeed", "300", CVAR_ARCHIVE}'),
    ("scr_conspeed unarchived", "engine/h2shared/scr_console.inc",
     '{"scr_conspeed", "2000", CVAR_ARCHIVE}', '{"scr_conspeed", "2000", CVAR_NONE}'),
    ("r_novis unarchived (GL)", "engine/hexen2/gl_rmain.c",
     '{"r_novis", "0", CVAR_ARCHIVE}', '{"r_novis", "0", CVAR_NONE}'),
    ("r_novis unarchived (software)", "engine/hexen2/r_main.c",
     '{"r_novis", "0", CVAR_ARCHIVE}', '{"r_novis", "0", CVAR_NONE}'),
    ("a new unarchived slider", "engine/h2shared/gl_draw.c",
     '{"scr_conbrightness", "1", CVAR_ARCHIVE}', '{"scr_conbrightness", "1", CVAR_NONE}'),
]

if "--no-mutants" not in sys.argv:
    for label, path, old, new in MUTANTS:
        text = files[path]
        flat = re.sub(r"\s+", " ", text)
        if re.sub(r"\s+", " ", old) not in flat:
            failures.append("mutant %r: anchor not found in %s" % (label, path))
            continue
        # The anchors are whitespace-normalised so column alignment in the
        # source does not decide whether a mutant applies.
        pattern = r"\s*".join(re.escape(t) for t in re.split(r"(\s+)", old) if t.strip())
        mutated = dict(files)
        mutated[path] = re.sub(pattern, new, text, count=1)
        if not tree_problems(mutated):
            failures.append("mutant survived: %s" % label)

if failures:
    for f in failures:
        print("FAIL:", f)
    sys.exit(1)
print("ironwail inventory: parser fixtures, %d slider cvars archived, %d pins hold%s"
      % (len(slider_cvars(files[MENU])), len(PINS),
         "" if "--no-mutants" in sys.argv else ", %d mutants killed" % len(MUTANTS)))
