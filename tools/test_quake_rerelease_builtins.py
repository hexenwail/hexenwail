#!/usr/bin/env python3
"""The 2021 Quake rerelease's builtins work in the Quake VM (#1291).

The rerelease's progs.dat calls builtins that id's 1996 progs never had,
some of them on numbers Hexen II's table already uses:

  #79 finaleFinished, #80 localsound, #81 stof, #99 checkextension
      (Hexen II's plaque_draw, rain_go, particleexplosion, matchAngleToSlope)
  #0 by name: ex_bprint, ex_sprint, ex_centerprint, ex_finaleFinished,
      ex_localsound, ex_CheckPlayerEXFlags, ex_walkpathtogoal

pr_cmds.c ports Ironwail's answers (d5979e28, pr_cmds.c "2021 re-release",
pr_edict.c PR_InitBuiltins) into slots 131-135, after Hexen II's last, and
PR_BindQuakeBuiltins points a Quake image's functions at them while that
image is current.  Hexen II's gamecode keeps every number it had.

No rerelease progs is on the dev box and none may be committed.  This
compiles pr_cmds.c's new code against stubs and checks:

  - PR_QuakeRereleaseEntry binds a #0 function (no statements, parameters
    or locals) by its name, without case, and the four numbers by number;
    a real function, one with parameters or locals, ex_draw_* and an
    ordinary number are left alone;
  - finaleFinished, CheckPlayerEXFlags and walkpathtogoal answer 0, as
    Ironwail does; stof reads the number;
  - localsound sends the client "play <sample>" for a precached sample, and
    nothing for an unprecached one, a name the console would split, a
    non-client or an inactive client;
  - every one of them is Quake's alone: a Hexen II progs that reaches 131-135
    stops with "unimplemented builtin", as PF_Fixme stopped it before;
  - the table, PR_BindQuakeABI and the campaign/horde cvars are wired.

Every check is run against mutants too, and each must be caught.

  test_quake_rerelease_builtins.py
  test_quake_rerelease_builtins.py --live H2DED UTILS_BIN BASEDIR

--live also runs a synthetic Quake progs through h2ded: it compiles a .hc
calling each builtin with .#utils' hcc, gives it Quake's crc 5927 and qcc's
calling convention, packs it with a synthetic map and a QuakeEX.kpf, and
checks what the progs prints.  A Quake mode needs a registered Hexen II, so
BASEDIR is a retail install and CI cannot run it.  Live verification with
the rerelease's own progs is still owed (#1291).
"""
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
H2S = ROOT / "engine/h2shared"
PR_CMDS = H2S / "pr_cmds.c"
ABI = H2S / "pr_quake_abi.h"
PROGS_H = H2S / "progs.h"
HOST = ROOT / "engine/hexen2/host.c"
SV_HOST = ROOT / "engine/rust/src/host_dedicated.rs"
RULES = ROOT / "engine/rust/src/host_rules.rs"

STUBS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>
typedef int qboolean;
#define true 1
#define false 0
typedef void (*builtin_t) (void);
#define OFS_RETURN 1
#define OFS_PARM0 4
#define OFS_PARM1 7
#define MAX_SOUNDS 512
#define svc_stufftext 9
static float g_float[16];
static int g_edictnum[16];
static const char *g_string[16];
#define G_FLOAT(o) g_float[o]
#define G_EDICTNUM(o) g_edictnum[o]
#define G_STRING(o) g_string[o]
static int q_isalnum (int c) { return isalnum (c); }
static int q_strcasecmp (const char *a, const char *b) { return strcasecmp (a, b); }
typedef struct { char data[256]; int len; } sizebuf_t;
typedef struct { qboolean active; sizebuf_t message; } client_t;
static struct { const char *sound_precache[MAX_SOUNDS]; } sv;
static qboolean PR_SoundPrecached (const char *name)
{
	int i;
	for (i = 0; i < MAX_SOUNDS && sv.sound_precache[i]; i++)
		if (!strcmp (sv.sound_precache[i], name))
			return true;
	return false;
}
/* pr_cmds.c's picks the "quake:" copy in the cross modes; here q/ names. */
static char sound_to_play[64];
static const char *PR_SoundToPlay (const char *samp)
{
	if (strncmp (samp, "q/", 2))
		return samp;
	snprintf (sound_to_play, sizeof sound_to_play, "quake:%s", samp);
	return sound_to_play;
}
static struct { client_t clients[4]; int maxclients; } svs;
#define SV_MAXCLIENTS svs.maxclients
#define SV_NETMSG(c) ((c)->message)
static void MSG_WriteByte (sizebuf_t *m, int c) { m->data[m->len++] = (char) c; }
static void MSG_WriteString (sizebuf_t *m, const char *s) { size_t n = strlen (s) + 1; memcpy (m->data + m->len, s, n); m->len += (int) n; }
static char vabuf[256];
static char *va (const char *f, ...) { va_list a; va_start (a, f); vsnprintf (vabuf, sizeof vabuf, f, a); va_end (a); return vabuf; }
static int printed, runerror;
static void Con_Printf (const char *f, ...) { printed++; (void) f; }
static void PR_RunError (const char *f, ...) { runerror++; (void) f; }
static qboolean quake;
static qboolean PF_QuakeProgs (void) { return quake; }
static void PF_centerprint (void) {}
static void PF_bprint (void) {}
static void PF_sprint (void) {}
static void PF_checkextension (void) {}
@STOF@
@BLOCK@
@ENTRY@

static int fails;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL %s\n", what); fails++; } } while (0)
static builtin_t bound (int fs, int parm, int locals, const char *name)
{
	int e = PR_QuakeRereleaseEntry (fs, parm, locals, name);
	return e < 0 ? NULL : pr_quake_rerelease[e].func;
}
static void reset (void)
{
	int i;
	memset (g_float, 0, sizeof g_float);
	printed = runerror = 0;
	for (i = 0; i < 4; i++)
		svs.clients[i].message.len = 0;
}
static int sent (int c, const char *s)
{
	const sizebuf_t *m = &svs.clients[c].message;
	return m->len == (int) strlen (s) + 2 && m->data[0] == svc_stufftext && !strcmp (m->data + 1, s);
}
static int nothing_sent (void)
{
	int i;
	for (i = 0; i < 4; i++)
		if (svs.clients[i].message.len)
			return 0;
	return 1;
}

int main (void)
{
	builtin_t answers[] = { PF_finaleFinished, PF_CheckPlayerEXFlags, PF_walkpathtogoal };
	size_t i;

	CHECK (bound (0, 0, 0, "ex_finaleFinished") == PF_finaleFinished, "ex_finaleFinished, defs.qc's spelling");
	CHECK (bound (0, 0, 0, "ex_finalefinished") == PF_finaleFinished, "ex_finalefinished, Ironwail's spelling");
	CHECK (bound (0, 0, 0, "ex_bprint") == PF_bprint, "ex_bprint");
	CHECK (bound (0, 0, 0, "ex_sprint") == PF_sprint, "ex_sprint");
	CHECK (bound (0, 0, 0, "ex_centerprint") == PF_centerprint, "ex_centerprint");
	CHECK (bound (0, 0, 0, "ex_CheckPlayerEXFlags") == PF_CheckPlayerEXFlags, "ex_CheckPlayerEXFlags");
	CHECK (bound (0, 0, 0, "ex_walkpathtogoal") == PF_walkpathtogoal, "ex_walkpathtogoal");
	CHECK (bound (0, 0, 0, "ex_localsound") == PF_localsound, "ex_localsound");
	CHECK (!bound (0, 0, 0, "ex_draw_point"), "ex_draw_point stays unbound, as Ironwail's");
	CHECK (!bound (0, 0, 0, "ex_bot_movetopoint"), "ex_bot_movetopoint stays unbound");
	CHECK (!bound (0, 0, 0, "bprint"), "a #0 function named bprint is not ex_bprint");
	CHECK (!bound (12, 0, 0, "ex_bprint"), "a function with statements keeps them");
	CHECK (!bound (0, 30, 0, "ex_bprint"), "a #0 function with a parameter block is not a builtin");
	CHECK (!bound (0, 0, 2, "ex_bprint"), "a #0 function with locals is not a builtin");
	CHECK (!bound (0, 0, 0, NULL), "no name");
	CHECK (!bound (-23, 0, 0, "ex_bprint"), "a numbered builtin keeps its number, whatever its name");
	CHECK (bound (-79, 0, 0, NULL) == PF_finaleFinished, "#79 finaleFinished");
	CHECK (bound (-80, 0, 0, NULL) == PF_localsound, "#80 localsound");
	CHECK (bound (-81, 0, 0, NULL) == PF_QuakeStof, "#81 stof");
	CHECK (bound (-99, 0, 0, NULL) == PF_checkextension, "#99 checkextension");
	CHECK (!bound (-78, 0, 0, NULL) && !bound (-82, 0, 0, NULL) && !bound (-100, 0, 0, NULL),
	       "Quake's own numbers stay as they are");
	CHECK (!bound (79, 0, 0, NULL), "statement 79 is no builtin");

	quake = true;
	for (i = 0; i < sizeof answers / sizeof answers[0]; i++)
	{
		reset ();
		g_float[OFS_RETURN] = 7;
		answers[i] ();
		CHECK (g_float[OFS_RETURN] == 0 && !runerror, "a stub answers 0");
	}
	reset ();
	g_string[OFS_PARM0] = "12.5";
	PF_QuakeStof ();
	CHECK (g_float[OFS_RETURN] == 12.5f, "stof reads 12.5");

	svs.maxclients = 4;
	svs.clients[1].active = true;
	svs.clients[2].active = false;
	sv.sound_precache[0] = "";
	sv.sound_precache[1] = "misc/talk.wav";
	sv.sound_precache[2] = "a;quit";
	sv.sound_precache[3] = "has space.wav";
	sv.sound_precache[4] = "quake:q/talk.wav";
	sv.sound_precache[5] = "x\"; quit; \"";
	reset ();
	g_edictnum[OFS_PARM0] = 2;
	g_string[OFS_PARM1] = "misc/talk.wav";
	PF_localsound ();
	CHECK (sent (1, "play \"misc/talk.wav\"\n"), "localsound plays a precached sample to its client");
	reset ();
	g_string[OFS_PARM1] = "q/talk.wav";
	PF_localsound ();
	CHECK (sent (1, "play \"quake:q/talk.wav\"\n"), "localsound plays the copy sound() would, quoted");
	reset ();
	g_string[OFS_PARM1] = "";
	PF_localsound ();
	CHECK (nothing_sent () && printed, "an empty name is refused");
	reset ();
	g_string[OFS_PARM1] = "x\"; quit; \"";
	PF_localsound ();
	CHECK (nothing_sent () && printed, "a name with quotes is refused");
	reset ();
	g_string[OFS_PARM1] = "misc/other.wav";
	PF_localsound ();
	CHECK (nothing_sent () && printed, "an unprecached sample is refused");
	reset ();
	g_string[OFS_PARM1] = "a;quit";
	PF_localsound ();
	CHECK (nothing_sent () && printed, "a name with ; is refused");
	reset ();
	g_string[OFS_PARM1] = "has space.wav";
	PF_localsound ();
	CHECK (nothing_sent () && printed, "a name with a space is refused");
	reset ();
	g_edictnum[OFS_PARM0] = 0;
	g_string[OFS_PARM1] = "misc/talk.wav";
	PF_localsound ();
	CHECK (nothing_sent () && printed, "the world is no client");
	reset ();
	g_edictnum[OFS_PARM0] = 5;
	PF_localsound ();
	CHECK (nothing_sent () && printed, "past maxclients is no client");
	reset ();
	g_edictnum[OFS_PARM0] = 3;
	PF_localsound ();
	CHECK (nothing_sent (), "an inactive client gets nothing");

	quake = false;
	for (i = 0; i < sizeof answers / sizeof answers[0]; i++)
	{
		reset ();
		g_float[OFS_RETURN] = 7;
		answers[i] ();
		CHECK (runerror && g_float[OFS_RETURN] == 7, "Hexen II's progs meet unimplemented builtin");
	}
	reset ();
	g_float[OFS_RETURN] = 7;
	PF_QuakeStof ();
	CHECK (runerror && g_float[OFS_RETURN] == 7, "Hexen II's progs meet unimplemented builtin at stof");
	reset ();
	g_edictnum[OFS_PARM0] = 2;
	PF_localsound ();
	CHECK (runerror && nothing_sent (), "Hexen II's progs meet unimplemented builtin at localsound");
	return fails != 0;
}
"""


def function(text, signature):
    start = re.search(re.escape(signature) + r"[^{;]*\{", text).start()
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def block(pr):
    start = pr.index("/* A Hexen II progs that calls past #130")
    end = pr.index("#endif\t/* !H2W */", start)
    return pr[start:end]


def run_harness(cc, src, td):
    try:
        prog = (STUBS.replace("@STOF@", function(src["pr"], "static void PF_stof (void)"))
                .replace("@BLOCK@", block(src["pr"]))
                .replace("@ENTRY@", function(src["pr"], "int PR_QuakeRereleaseEntry (")))
    except (AttributeError, ValueError):
        return "the rerelease builtins are not where the harness looks in pr_cmds.c"
    c = Path(td) / "harness.c"
    c.write_text(prog)
    exe = Path(td) / "harness"
    r = subprocess.run([cc, "-std=gnu99", "-O1", "-w", "-o", str(exe), str(c)],
                       capture_output=True, text=True)
    if r.returncode:
        return "compile failed:\n%s%s" % (r.stdout, r.stderr[-3000:])
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return (r.stdout or "harness failed") if r.returncode else None


def source_checks(src):
    errs = []
    pr = src["pr"]
    table = pr[pr.index("static builtin_t pr_builtin[] ="):]
    table = table[:table.index("};")]
    tail = re.search(r"PF_checkextension,\s*// 130\s*#ifndef H2W\s*(.*?)#endif\s*$", table, re.S)
    want = ["PF_finaleFinished", "PF_CheckPlayerEXFlags", "PF_walkpathtogoal", "PF_localsound", "PF_QuakeStof"]
    if not tail or re.findall(r"(PF_\w+),\s*//", tail.group(1)) != want:
        errs.append("slots 131-135 are not the rerelease's, after #130 and outside HexenWorld")
    elif [int(n) for n in re.findall(r"// (\d+)", tail.group(1))] != list(range(131, 136)):
        errs.append("the slot comments after #130 are not 131-135")
    bind = function(pr, "void PR_BindQuakeBuiltins (void)")
    if "for (i = 0; i < progs->numfunctions; i++)" not in bind:
        errs.append("PR_BindQuakeBuiltins does not walk every function of the image")
    if "f->first_statement ? NULL : PR_GetString (f->s_name)" not in bind:
        errs.append("PR_BindQuakeBuiltins does not pass a #0 function's name")
    if "f->first_statement = -PR_BuiltinNumber (pr_quake_rerelease[e].func);" not in bind:
        errs.append("PR_BindQuakeBuiltins does not point the function at its slot")
    num = function(pr, "static int PR_BuiltinNumber (builtin_t func)")
    if "for (i = 1; i < pr_numbuiltins; i++)" not in num or "pr_builtin[i] == func" not in num:
        errs.append("PR_BuiltinNumber does not search the whole table")
    if not re.search(r"static void PR_BindQuakeABI \(void\)\s*\{\s*PR_RemapQuakeFields \(\);\s*PR_BindQuakeBuiltins \(\);",
                     src["abi"]):
        errs.append("PR_BindQuakeABI does not bind the rerelease's builtins")
    if "#ifndef H2W" not in pr[:pr.index("THE 2021 QUAKE RERELEASE'S BUILTINS")][-200:]:
        errs.append("the rerelease's builtins are not fenced from HexenWorld")
    if not re.search(r"#ifndef H2W\s*qboolean PR_InQuakeCode \(void\);\s*void PR_BindQuakeBuiltins \(void\);",
                     src["progs"]):
        errs.append("PR_BindQuakeBuiltins is not declared for Hexen II alone")
    if "Host_InitLocal ();" not in src["host"] or "crate::host_rules::Host_InitLocal();" not in src["svhost"]:
        errs.append("missing shared rule registration")
    for name in ("campaign", "horde"):
        if f'{name}: CvarC = CvarC::new(c"{name}", c"0", 0);' not in src["rules"]:
            errs.append(f"{name} is not Ironwail's (0, not archived)")
        if f"Cvar_RegisterVariable(&raw mut {name});" not in src["rules"]:
            errs.append(f"{name} is not registered")
    return errs


def check(cc, src, td):
    errs = source_checks(src)
    if errs:
        return "\n".join(errs)
    return run_harness(cc, src, td)


MUTANTS = [
    ("names match with case", "pr", "!q_strcasecmp (name, pr_quake_rerelease[i].name)",
     "!strcmp (name, pr_quake_rerelease[i].name)", 1),
    ("a function with locals binds by name", "pr", "first_statement == 0 && !parm_start && !locals && name",
     "first_statement == 0 && !parm_start && name", 1),
    ("a function with parameters binds by name", "pr", "first_statement == 0 && !parm_start && !locals && name",
     "first_statement == 0 && !locals && name", 1),
    ("a real function binds by name", "pr", "first_statement == 0 && !parm_start && !locals && name",
     "first_statement <= 0 && !parm_start && !locals && name", 1),
    ("#79 is plaque_draw", "pr", '{ "finaleFinished",\t\t79,\tPF_finaleFinished },', "", 1),
    ("#80 is rain_go", "pr", '{ "localsound",\t\t\t80,\tPF_localsound },', "", 1),
    ("#81 is particleexplosion", "pr", '{ "stof",\t\t\t81,\tPF_QuakeStof },', "", 1),
    ("#99 is matchAngleToSlope", "pr", '{ "checkextension",\t\t99,\tPF_checkextension },',
     '{ "checkextension",\t\t98,\tPF_checkextension },', 1),
    ("ex_bprint is unbound", "pr", '{ "ex_bprint",\t\t\t0,\tPF_bprint },', "", 1),
    ("ex_sprint goes to bprint", "pr", '{ "ex_sprint",\t\t\t0,\tPF_sprint },',
     '{ "ex_sprint",\t\t\t0,\tPF_bprint },', 1),
    ("ex_centerprint is unbound", "pr", '{ "ex_centerprint",\t\t0,\tPF_centerprint },', "", 1),
    ("ex_localsound is unbound", "pr", '{ "ex_localsound",\t\t0,\tPF_localsound },', "", 1),
    ("ex_walkpathtogoal is unbound", "pr", '{ "ex_walkpathtogoal",\t\t0,\tPF_walkpathtogoal },', "", 1),
    ("ex_draw_point is bound", "pr", '{ "ex_centerprint",', '{ "ex_draw_point",\t0,\tPF_bprint },\n\t{ "ex_centerprint",', 1),
    ("finaleFinished answers 1", "pr", "if (PF_QuakeOnly ())\n\t\tG_FLOAT(OFS_RETURN) = 0;\n}\n\n/* float(entity player)",
     "if (PF_QuakeOnly ())\n\t\tG_FLOAT(OFS_RETURN) = 1;\n}\n\n/* float(entity player)", 1),
    ("walkpathtogoal answers PATH_REACHED", "pr",
     "if (PF_QuakeOnly ())\n\t\tG_FLOAT(OFS_RETURN) = 0;\n}\n\n/* void(entity client, string sample)",
     "if (PF_QuakeOnly ())\n\t\tG_FLOAT(OFS_RETURN) = 1;\n}\n\n/* void(entity client, string sample)", 1),
    ("Hexen II reaches the rerelease's slots", "pr", "\tif (PF_QuakeProgs ())\n\t\treturn true;\n\tPR_RunError",
     "\treturn true;\n\tPR_RunError", 1),
    ("stof is not Quake-only", "pr", "\tif (PF_QuakeOnly ())\n\t\tPF_stof ();", "\tPF_stof ();", 1),
    ("localsound is not Quake-only", "pr", "\tif (!PF_QuakeOnly ())\n\t\treturn;\n\tentnum", "\tentnum", 1),
    ("localsound skips the precache", "pr", "if (!sample[0] || !PR_SoundPrecached (name))",
     "if (!sample[0])", 1),
    ("localsound plays an empty name", "pr", "if (!sample[0] || !PR_SoundPrecached (name))",
     "if (!PR_SoundPrecached (name))", 1),
    ("localsound ignores sound()'s choice", "pr", "name = PR_SoundToPlay (sample);", "name = sample;", 1),
    ("localsound lets quotes through", "pr", "*c == '_' || *c == '-' || *c == '.' || *c == '/'",
     "*c == '_' || *c == '-' || *c == '.' || *c == '/' || *c == '\"' || *c == ';' || *c == ' '", 1),
    ("localsound does not quote", "pr", 'va("play \\"%s\\"\\n", name)', 'va("play %s\\n", name)', 1),
    ("localsound lets ; through", "pr", "*c == '_' || *c == '-' || *c == '.' || *c == '/'",
     "*c == '_' || *c == '-' || *c == '.' || *c == '/' || *c == ';'", 1),
    ("localsound lets a space through", "pr", "*c == '_' || *c == '-' || *c == '.' || *c == '/'",
     "*c == '_' || *c == '-' || *c == '.' || *c == '/' || *c == ' '", 1),
    ("localsound to the world", "pr", "if (entnum < 1 || entnum > SV_MAXCLIENTS)\n\t{\n\t\tCon_Printf (\"tried to localsound",
     "if (entnum < 0 || entnum > SV_MAXCLIENTS)\n\t{\n\t\tCon_Printf (\"tried to localsound", 1),
    ("localsound past maxclients", "pr", "if (entnum < 1 || entnum > SV_MAXCLIENTS)\n\t{\n\t\tCon_Printf (\"tried to localsound",
     "if (entnum < 1 || entnum > SV_MAXCLIENTS + 1)\n\t{\n\t\tCon_Printf (\"tried to localsound", 1),
    ("localsound to an inactive client", "pr", "\tif (!client->active)\n\t\treturn;\n", "", 1),
    ("localsound to the wrong client", "pr", "client = &svs.clients[entnum - 1];", "client = &svs.clients[entnum];", 1),
    ("localsound is not play", "pr", 'va("play \\"%s\\"\\n", name)', 'va("playvol \\"%s\\"\\n", name)', 1),
    ("stof slot dropped", "pr", "\tPF_QuakeStof,\t\t// 135\n", "", 1),
    ("slots swapped", "pr", "\tPF_finaleFinished,\t// 131\n\tPF_CheckPlayerEXFlags,\t// 132",
     "\tPF_CheckPlayerEXFlags,\t// 131\n\tPF_finaleFinished,\t// 132", 1),
    ("binding skips the image", "abi", "\tPR_BindQuakeBuiltins ();\t/* the 2021 rerelease's (#1291) */\n", "", 1),
    ("binding never writes", "pr", "\t\tf->first_statement = -PR_BuiltinNumber (pr_quake_rerelease[e].func);\n", "", 1),
    ("binding passes a real function's name", "pr", "f->first_statement ? NULL : PR_GetString (f->s_name)",
     "PR_GetString (f->s_name)", 1),
    ("PR_BuiltinNumber misses the last slot", "pr", "for (i = 1; i < pr_numbuiltins; i++)",
     "for (i = 1; i < pr_numbuiltins - 1; i++)", 1),
    ("missing rules on h2ded", "svhost", "crate::host_rules::Host_InitLocal();", "", 1),
    ("missing rules on the client", "host", "Host_InitLocal ();", "", 1),
    ("horde missing", "rules", "Cvar_RegisterVariable(&raw mut horde);", "", 1),
    ("campaign archived", "rules", 'CvarC::new(c"campaign", c"0", 0);',
     'CvarC::new(c"campaign", c"0", CVAR_ARCHIVE);', 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:60], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


# --live: a Quake progs that calls each builtin, through h2ded.

LIVE_HC = r"""
void(string s) dprint = #25;
void(string a, string b, string c) dprint3 = #25;
string(float f) ftos = #26;
float() finale79 = #79;
float(string s) stof = #81;
float(string s) checkextension = #99;
float() ex_finaleFinished = #200;
float(entity e) ex_CheckPlayerEXFlags = #201;
float(float d, vector g) ex_walkpathtogoal = #202;
void(string a, string b, string c) ex_bprint = #203;
void(vector p, float c, float l, float d) ex_draw_point = #204;

void() main = {};
void() StartFrame = {};
void() PlayerPreThink = {};
void() PlayerPostThink = {};
void() ClientKill = {};
void() ClientConnect = {};
void() PutClientInServer = {};
void() ClientDisconnect = {};
void() SetNewParms = {};
void() SetChangeParms = {};

void() worldspawn =
{
	dprint3("RR stof ", ftos(stof("12.5")), "\n");
	dprint3("RR finale79 ", ftos(finale79()), "\n");
	dprint3("RR finale0 ", ftos(ex_finaleFinished()), "\n");
	dprint3("RR ext ", ftos(checkextension("EX_MOVETYPE_GIB")), "\n");
	dprint3("RR flags ", ftos(ex_CheckPlayerEXFlags(world)), "\n");
	dprint3("RR path ", ftos(ex_walkpathtogoal(8, '0 0 0')), "\n");
	ex_bprint("RR bprint ", "$qc_hello", "\n");
	dprint3("$qc_fmt", "Ranger", "the axe");
	dprint("\n");
	dprint("RR done\n");
};
"""

LIVE_EXPECT = [
    "Quake progs: 7 rerelease builtin(s) bound",	# 5 named (ex_draw_point stays unbound) + #79 #81 #99
    "RR stof  12.5", "RR finale79 0", "RR finale0 0", "RR ext 0", "RR flags 0", "RR path 0",
    "Ranger picked up the axe", "RR done",
]

OP_DONE, OP_STORE_V, OP_CALL0, OP_CALL8 = 0, 32, 51, 59


def quake_progs(dat):
    """hcc's progs, made a Quake one: crc 5927, the #200-#204 placeholders
    turned into #0 functions (hcc refuses `= #0'), and qcc's calling
    convention (hcc passes the first two arguments in the CALL's b and c,
    which the engine copies only for Hexen II code).  Jump-free functions
    only, which is all LIVE_HC has."""
    b = bytearray(dat)
    h = list(struct.unpack_from("<15i", b, 0))
    ofs_st, nst, ofs_fn, nfn = h[2], h[3], h[8], h[9]
    h[1] = 5927
    sts = [list(struct.unpack_from("<Hhhh", b, ofs_st + i * 8)) for i in range(nst)]
    funcs = [list(struct.unpack_from("<7i8B", b, ofs_fn + i * 36)) for i in range(nfn)]
    for f in funcs:
        if -204 <= f[0] <= -200:
            f[0:3] = [0, 0, 0]
            continue
        if f[0] <= 0:
            continue
        i, out = f[0], []
        while True:
            op, a, bb, c = sts[i]
            if op > 65 or op in (49, 50, 60, 61):
                sys.exit("--live: op %d at statement %d is a jump or Hexen II's" % (op, i))
            if OP_CALL0 < op <= OP_CALL8:
                out.append([OP_STORE_V, bb, 4, 0])
                if op - OP_CALL0 >= 2:
                    out.append([OP_STORE_V, c, 7, 0])
                out.append([op, a, 0, 0])
            else:
                out.append([op, a, bb, c])
            if op == OP_DONE:
                break
            i += 1
        f[0] = len(sts)
        sts += out
    blob = b"".join(struct.pack("<Hhhh", *s) for s in sts)
    h[2], h[3], h[8] = len(b), len(sts), len(b) + len(blob)
    b += blob + b"".join(struct.pack("<7i8B", *f) for f in funcs)
    struct.pack_into("<15i", b, 0, *h)
    return bytes(b)


def write_pak(path, files):
    data, ents = b"", []
    for name, body in files.items():
        ents.append((name.encode(), 12 + len(data), len(body)))
        data += body
    d = b"".join(struct.pack("<56sii", n, p, s) for n, p, s in ents)
    path.write_bytes(b"PACK" + struct.pack("<ii", 12 + len(data), len(d)) + data + d)


def live(h2ded, utils, basedir):
    defs = (ROOT / "tools/quake_rerelease_builtins/sysdefs.hc").read_text()
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        synth = td / "synth"
        subprocess.run([sys.executable, str(ROOT / "tools/mk-synth-testgame.py"), str(synth), "--utils", utils],
                       check=True, capture_output=True)
        src = td / "src"
        src.mkdir()
        (src / "sys.hc").write_text(defs)
        # Hexen II's entvars_t is larger than Quake's: pad to clear PR_LoadProgs' floor.
        (src / "pad.hc").write_text(".float " + ", ".join("pad%d" % i for i in range(320)) + ";\n")
        (src / "case.hc").write_text(LIVE_HC)
        (src / "progs.src").write_text("../progs.dat\n\nsys.hc\npad.hc\ncase.hc\n")
        subprocess.run([str(Path(utils) / "hcc"), "-src", str(src)], check=True, capture_output=True)
        quake = td / "quake"
        (quake / "id1").mkdir(parents=True)
        # Shaped as the rerelease's pak0 (E2M1 beside E1M1), which pure
        # Quake runs since #1291.
        write_pak(quake / "id1/PAK0.PAK", {
            "maps/e1m1.bsp": (synth / "data1/maps/synth1.bsp").read_bytes(),
            "maps/e2m1.bsp": (synth / "data1/maps/synth2.bsp").read_bytes(),
            "gfx/palette.lmp": (synth / "data1/gfx/palette.lmp").read_bytes(),
            "progs.dat": quake_progs((td / "progs.dat").read_bytes()),
        })
        with zipfile.ZipFile(quake / "QuakeEX.kpf", "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("localization/loc_english.txt", 'qc_hello = "Hello"\nqc_fmt = "{} picked up {1}"\n')
        (td / "user").mkdir()
        r = subprocess.run([h2ded, "-basedir", basedir, "-userdir", str(td / "user"),
                            "-quakemaps", str(quake / "id1/PAK0.PAK"), "-quakeprogs",
                            "+developer", "1", "+map", "e1m1", "+quit"],
                           capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
        out = r.stdout.decode("latin-1").replace("\r", "")
        lines = [l for l in out.split("\n")]
        missing = [w for w in LIVE_EXPECT if w not in lines]
        if missing:
            sys.exit("FAIL --live: missing %s\n%s" % (missing, out[-4000:]))
    print("PASS --live: a synthetic Quake progs calls each rerelease builtin through h2ded")


def main():
    if sys.argv[1:2] == ["--live"]:
        if len(sys.argv) != 5:
            sys.exit(__doc__)
        live(*sys.argv[2:5])
        return
    cc = os.environ.get("CC", "cc")
    srcs = {"pr": PR_CMDS.read_text(), "abi": ABI.read_text(), "progs": PROGS_H.read_text(),
            "rules": RULES.read_text(), "host": HOST.read_text(), "svhost": SV_HOST.read_text()}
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
    print("PASS the 2021 rerelease's builtins work in the Quake VM (#1291): %d mutants caught" % len(MUTANTS))


if __name__ == "__main__":
    main()
