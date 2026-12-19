#!/usr/bin/env python3
"""Which Quake to play when both the original and the 2021 rerelease are found (#1191).

Ironwail asks with a message box at every launch when its store search finds
both (Quake/steam.c ChooseQuakeFlavor, called from common.c COM_InitBaseDir),
unless -prefremaster, -remaster or -remastered, or -preforiginal or
-original, names one.  Hexenwail's Quake modes start from Mods > Quake, which
has no message box, so the question is that menu's: asked the first time it
opens with both found, kept as quake_flavor in quakepath.cfg, and changed
later on the menu's Version row.  Ironwail's switches still decide for the run.
Which pak0 each flavour takes is tools/test_quake_store.py's; this test runs
the rest:

  - fs_quake_flavor and fs_quake_flavor_value, compiled from quakefs.rs
    with rustc against a stubbed command line and cvar: Ironwail's switches
    in Ironwail's order, then quake_flavor, in any case, anything else being
    "not asked yet";
  - the Quake modes menu, compiled from menu.c (quakemode_t through
    M_QuakeModes_Key) against stubs for the filesystem, cvars and drawing,
    and driven with keys: the question appears only when both are found, no
    answer is kept and no switch decides; Remastered is its default, as the
    message box's return key is; Esc leaves without an answer; the answer
    and quake_path both survive a rewrite of quakepath.cfg and a restart;
    the Version row toggles the flavour, shows only with both found, and
    is fixed while a switch decides; a typo is refused; everything drawn
    fits the 320x200 menu;
  - quakefs.rs passes the flavour to quakestore::pick, records what the
    probe found for the menu, and says on the console when it played the
    original without asking;
  - the two flavours never share a folder, as Ironwail keeps them apart:
    fs_quake_flavor_subdir and fs_quake_flavor_userdir, compiled from
    quakefs.rs against a real temporary userdir, move a Quake mode's
    userdir half to <userdir>/.rerelease/<mode> only with the rerelease
    mounted, take the gamedir along where it was the original's folder (the
    Windows and browser layout), and leave the original's <userdir>/<mode>,
    which every mode used before #1291, where it was.

Every check also runs against mutants of quakefs.rs and menu.c, and each
must be caught.  Needs rustc and cc.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
QUAKEFS = ROOT / "engine/rust/src/quakefs.rs"
STORE = ROOT / "engine/rust/src/quakestore.rs"
MENU = ROOT / "engine/hexen2/menu.c"
QUAKEFS_H = ROOT / "engine/h2shared/quakefs.h"
USAGE = ROOT / "USAGE.md"


def function(text, signature):
    tail = r"[^{]*\{" if "fn " in signature else r"[^{;]*\{"
    start = re.search(re.escape(signature) + tail, text).start()
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


# ------------------------------------------------- the Rust half: the choice

RUST_MAIN = r"""
#![allow(dead_code, non_snake_case, static_mut_refs)]
use core::ffi::{c_char, c_int, CStr};
use std::io::BufRead;

mod quakestore {
    use core::ffi::c_int;
@CONSTS@
}

static mut ARGS: Vec<std::ffi::CString> = Vec::new();
static mut CVAR: Vec<u8> = Vec::new();

unsafe fn COM_CheckParm(p: *const c_char) -> c_int {
    let want = CStr::from_ptr(p);
    for (i, a) in ARGS.iter().enumerate() {
        if a.as_c_str() == want {
            return i as c_int + 1;
        }
    }
    0
}

unsafe fn Cvar_VariableString(name: *const c_char) -> *const c_char {
    assert_eq!(CStr::from_ptr(name).to_bytes(), b"quake_flavor");
    CVAR.as_ptr().cast()
}

@FUNCS@

fn main() {
    // each line: the command line's switches, space separated, then "|",
    // then quake_flavor's value
    for line in std::io::stdin().lock().lines() {
        let line = line.unwrap();
        let (args, cvar) = line.split_once('|').unwrap();
        unsafe {
            ARGS = args.split_whitespace().map(|a| std::ffi::CString::new(a).unwrap()).collect();
            CVAR = cvar.as_bytes().to_vec();
            CVAR.push(0);
            let mut fixed = false;
            let f = fs_quake_flavor(&mut fixed);
            println!("{} {}", f, fixed as i32);
        }
    }
}
"""

ASK, ORIGINAL, REMASTERED = 0, 1, 2

# (switches, quake_flavor) -> (flavor, fixed by a switch)
RUST_CASES = [
    ("", "", (ASK, 0)),
    ("", "remastered", (REMASTERED, 0)),
    ("", "original", (ORIGINAL, 0)),
    ("", "Remastered", (REMASTERED, 0)),
    ("", "ORIGINAL", (ORIGINAL, 0)),
    ("", "remaster", (ASK, 0)),
    ("", "original ", (ASK, 0)),
    ("", "1", (ASK, 0)),
    ("-remastered", "", (REMASTERED, 1)),
    ("-remaster", "original", (REMASTERED, 1)),
    ("-prefremaster", "original", (REMASTERED, 1)),
    ("-original", "remastered", (ORIGINAL, 1)),
    ("-preforiginal", "", (ORIGINAL, 1)),
    # Ironwail tests the remastered switches first
    ("-original -remastered", "", (REMASTERED, 1)),
    ("-preforiginal -prefremaster", "original", (REMASTERED, 1)),
    ("-game quake-pure -steam", "original", (ORIGINAL, 0)),
    ("-REMASTERED", "", (ASK, 0)),
]


def run_rust(rs, store, td, tag):
    consts = "\n".join("    " + m for m in re.findall(r"pub const FLAVOR_\w+: c_int = \d+;", store))
    try:
        funcs = function(rs, "unsafe fn fs_quake_flavor(fixed: &mut bool) -> c_int") + "\n" + \
            function(rs, "fn fs_quake_flavor_value(value: &[u8]) -> c_int")
    except (AttributeError, ValueError) as e:
        return "fs_quake_flavor not found: %s" % e
    src = Path(td) / ("flavor_%s.rs" % tag)
    exe = Path(td) / ("flavor_%s" % tag)
    src.write_text(RUST_MAIN.replace("@CONSTS@", consts).replace("@FUNCS@", funcs))
    r = subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "rustc failed:\n" + r.stdout + r.stderr
    stdin = "".join("%s|%s\n" % (a, v) for a, v, _ in RUST_CASES)
    r = subprocess.run([str(exe)], input=stdin, capture_output=True, text=True)
    if r.returncode:
        return "fs_quake_flavor crashed: " + r.stderr
    got = [tuple(int(x) for x in line.split()) for line in r.stdout.splitlines()]
    errs = ["fs_quake_flavor with %r and quake_flavor %r: (flavor, fixed) %s, want %s" % (a, v, g, want)
            for (a, v, want), g in zip(RUST_CASES, got) if g != want]
    if len(got) != len(RUST_CASES):
        errs.append("fs_quake_flavor answered %d of %d cases" % (len(got), len(RUST_CASES)))
    return "\n".join(errs) or None


# ------------------------------------- the Rust half: one folder per flavour

USERDIR_MAIN = r"""
#![allow(dead_code, non_snake_case, static_mut_refs, non_upper_case_globals)]
use core::ffi::{c_char, c_int, CStr};
use std::ffi::CString;

@CONSTS@
@GAMES@
const MAX_OSPATH: usize = 4096;
const MAKEPATH_USERBASE: c_int = 3;

extern "C" {
    #[link_name = "snprintf"]
    fn q_snprintf(buf: *mut c_char, n: usize, fmt: *const c_char, ...) -> c_int;
    fn strlen(s: *const c_char) -> usize;
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
}

static mut USERBASE: Vec<u8> = Vec::new();
static mut FS_GAMEDIR: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
static mut FS_USERDIR: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
static mut FS_QUAKE_RERELEASE: bool = false;

unsafe fn q_strlcpy(dst: *mut c_char, src: *const c_char, n: usize) -> usize {
    let s = CStr::from_ptr(src).to_bytes();
    let c = s.len().min(n - 1);
    core::ptr::copy_nonoverlapping(s.as_ptr().cast(), dst, c);
    *dst.add(c) = 0;
    s.len()
}

unsafe fn FS_MakePath_BUF(base: c_int, err: *mut c_int, buf: *mut c_char, siz: usize, name: *const c_char) -> *mut c_char {
    assert_eq!(base, MAKEPATH_USERBASE);
    let p = format!("{}/{}", String::from_utf8_lossy(&USERBASE), CStr::from_ptr(name).to_string_lossy());
    if p.len() >= siz { *err = 1; return buf; }
    let c = CString::new(p).unwrap();
    q_strlcpy(buf, c.as_ptr(), siz);
    buf
}

unsafe fn Sys_mkdir(path: *const c_char, _crash: c_int) -> c_int {
    match std::fs::create_dir(CStr::from_ptr(path).to_str().unwrap()) {
        Ok(()) => 0,
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => 0,
        Err(_) => -1,
    }
}

unsafe fn FS_QuakeModeForGame(dir: *const c_char) -> c_int {
    let d = CStr::from_ptr(dir);
    for (name, m) in FS_QUAKE_GAMES {
        if name.to_bytes().eq_ignore_ascii_case(d.to_bytes()) { return m; }
    }
    FS_QUAKE_NONE
}

@FUNCS@

fn set(buf: &mut [c_char; MAX_OSPATH], s: &str) {
    let c = CString::new(s).unwrap();
    unsafe { q_strlcpy(buf.as_mut_ptr(), c.as_ptr(), MAX_OSPATH); }
}
fn get(buf: &[c_char; MAX_OSPATH]) -> String {
    unsafe { CStr::from_ptr(buf.as_ptr()) }.to_string_lossy().into_owned()
}

fn main() {
    // each line: userbase|basedir|gamedir|rerelease (0/1); prints the
    // gamedir and userdir paths afterwards
    for line in std::io::stdin().lines() {
        let line = line.unwrap();
        let f: Vec<&str> = line.split('|').collect();
        unsafe {
            USERBASE = f[0].as_bytes().to_vec();
            set(&mut FS_GAMEDIR, &format!("{}/{}", f[1], f[2]));
            set(&mut FS_USERDIR, &format!("{}/{}", f[0], f[2]));
            FS_QUAKE_RERELEASE = f[3] == "1";
            let d = CString::new(f[2]).unwrap();
            fs_quake_flavor_userdir(d.as_ptr());
            println!("{}|{}", get(&FS_GAMEDIR), get(&FS_USERDIR));
        }
    }
    // the pure rule, every mode and none, either flavour
    for m in [FS_QUAKE_NONE, FS_QUAKE_MAPS, FS_QUAKE_PROGS, FS_QUAKE_CROSS, FS_QUAKE_PLAYER] {
        for r in [false, true] {
            println!("subdir {} {} {}", m, r as i32,
                     fs_quake_flavor_subdir(m, r).map(|c| c.to_string_lossy().into_owned()).unwrap_or("-".into()));
        }
    }
}
"""


def run_userdir(rs, td, tag):
    try:
        consts = "\n".join(re.search(r"^const %s: c_int = \d+;" % n, rs, re.M).group(0)
                           for n in ("FS_QUAKE_NONE", "FS_QUAKE_MAPS", "FS_QUAKE_PROGS",
                                     "FS_QUAKE_CROSS", "FS_QUAKE_PLAYER"))
        games = re.search(r"const FS_QUAKE_GAMES: \[\(&CStr, c_int\); 4\] = \[.*?\];", rs, re.S).group(0)
        rdir = re.search(r"const FS_QUAKE_RERELEASE_DIR: &CStr = c\"[^\"]*\";", rs).group(0)
        funcs = rdir + "\n" + function(rs, "fn fs_quake_flavor_subdir(mode: c_int, rerelease: bool)") + "\n" + \
            function(rs, "unsafe fn fs_quake_flavor_userdir(dir: *const c_char)")
    except (AttributeError, ValueError) as e:
        return "the rerelease's userdir code not found: %s" % e
    src = Path(td) / ("userdir_%s.rs" % tag)
    exe = Path(td) / ("userdir_%s" % tag)
    src.write_text(USERDIR_MAIN.replace("@CONSTS@", consts).replace("@GAMES@", games)
                   .replace("@FUNCS@", funcs))
    r = subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "rustc failed:\n" + r.stdout + r.stderr
    root = Path(td) / ("dirs_%s" % tag)
    user, base = root / "user", root / "base"
    user.mkdir(parents=True)
    base.mkdir()
    # (userbase, basedir, gamedir, rerelease) -> (gamedir after, userdir after)
    cases = [
        # Linux and macOS: the userdir apart from the Hexen II folder
        ((user, base, "quake-pure", 0), (base / "quake-pure", user / "quake-pure")),
        ((user, base, "quake-pure", 1), (base / "quake-pure", user / ".rerelease/quake-pure")),
        ((user, base, "quake-maps", 1), (base / "quake-maps", user / ".rerelease/quake-maps")),
        ((user, base, "quake-cross", 1), (base / "quake-cross", user / ".rerelease/quake-cross")),
        ((user, base, "quake-player", 1), (base / "quake-player", user / ".rerelease/quake-player")),
        # a mod, or data1, never moves, whatever is mounted
        ((user, base, "portals", 1), (base / "portals", user / "portals")),
        ((user, base, "data1", 1), (base / "data1", user / "data1")),
        # Windows and the browser: the userdir is the Hexen II folder
        ((base, base, "quake-pure", 1), (base / ".rerelease/quake-pure", base / ".rerelease/quake-pure")),
        ((base, base, "quake-pure", 0), (base / "quake-pure", base / "quake-pure")),
    ]
    stdin = "".join("%s|%s|%s|%d\n" % c for c, _ in cases)
    r = subprocess.run([str(exe)], input=stdin, capture_output=True, text=True)
    if r.returncode:
        return "fs_quake_flavor_userdir crashed: " + r.stderr
    lines = r.stdout.splitlines()
    errs = []
    for (c, (want_g, want_u)), line in zip(cases, lines):
        got = tuple(line.split("|"))
        if got != (str(want_g), str(want_u)):
            errs.append("gamedir %s, rerelease %d, userdir %s: (gamedir, userdir) %s, want %s"
                        % (c[2], c[3], c[0].name, got, (str(want_g), str(want_u))))
    for d in (user / ".rerelease/quake-pure", user / ".rerelease/quake-maps", base / ".rerelease/quake-pure"):
        if not d.is_dir():
            errs.append("%s was not created" % d.relative_to(root))
    if (user / "quake-pure").exists() or (user / ".rerelease/portals").exists():
        errs.append("fs_quake_flavor_userdir created a folder the rerelease does not use")
    want_sub = {(m, r): (".rerelease" if m and r else "-") for m in range(5) for r in (0, 1)}
    for line in lines[len(cases):]:
        _, m, r, sub = line.split()
        if want_sub.get((int(m), int(r))) != sub:
            errs.append("fs_quake_flavor_subdir(mode %s, rerelease %s) = %s" % (m, r, sub))
    if len(lines) != len(cases) + 10:
        errs.append("fs_quake_flavor_userdir answered %d lines, want %d" % (len(lines), len(cases) + 10))
    return "\n".join(errs) or None


# ------------------------------------------------ the C half: Mods > Quake

MENU_PRELUDE = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <unistd.h>
typedef int qboolean;
#define true 1
#define false 0
#define MAX_OSPATH 4096
#define CVAR_NONE 0
#define q_min(a, b) ((a) < (b) ? (a) : (b))
#define q_strcasecmp strcasecmp
#define q_strncasecmp strncasecmp

/* the keys */
enum { K_ENTER = 13, K_ESCAPE = 27, K_BACKSPACE = 127, K_UPARROW = 128, K_DOWNARROW, K_LEFTARROW,
       K_RIGHTARROW, K_CTRL, K_GP_A, K_GP_B };

/* cvars, as cvar.c keeps them: Cvar_Set runs the callback */
struct cvar_s;
typedef void (*cvarcallback_t) (struct cvar_s *);
typedef struct cvar_s
{
	const char	*name;
	const char	*string;
	unsigned int	flags;
	float		value;
	int		integer;
	cvarcallback_t	callback;
} cvar_t;
static cvar_t	*cvars[4];
static int	numcvars;
static void Cvar_RegisterVariable (cvar_t *v)
{
	v->string = strdup (v->string);
	cvars[numcvars++] = v;
}
static void Cvar_SetCallback (cvar_t *v, cvarcallback_t f) { v->callback = f; }
static void Cvar_Set (const char *name, const char *value)
{
	int	i;

	for (i = 0; i < numcvars; i++)
	{
		if (!strcmp (cvars[i]->name, name))
		{
			cvars[i]->string = strdup (value);
			if (cvars[i]->callback)
				cvars[i]->callback (cvars[i]);
			return;
		}
	}
	printf ("FAIL: Cvar_Set of unregistered %s\n", name);
	exit (1);
}

static size_t q_strlcpy (char *dst, const char *src, size_t size)
{
	size_t	n = strlen (src);

	if (size)
	{
		size_t	c = n < size - 1 ? n : size - 1;
		memcpy (dst, src, c);
		dst[c] = 0;
	}
	return n;
}

/* the userdir, where quakepath.cfg goes */
static char	userdir[1024];
#define FS_USERBASE 1
static void FS_MakePath_BUF (int base, int *err, char *buf, size_t size, const char *name)
{
	(void) base;
	if ((size_t) snprintf (buf, size, "%s/%s", userdir, name) >= size)
		*err = 1;
}
#define Sys_fopen fopen
#define Sys_rename rename
#define Sys_unlink unlink
static const char *FS_GetBasedir (void) { return "/games/hexen2"; }

static char	conbuf[512];
static void Con_Printf (const char *fmt, ...)
{
	va_list	ap;

	va_start (ap, fmt);
	vsnprintf (conbuf, sizeof(conbuf), fmt, ap);
	va_end (ap);
}

/* quakefs.rs, scripted: what the store search finds, and which switch */
#define FS_QUAKE_PROBE_OK		0
#define FS_QUAKE_PROBE_UNSET		1
#define FS_QUAKE_PROBE_MISSING		2
#define FS_QUAKE_PROBE_NOT_QUAKE	3
#define FS_QUAKE_PROBE_RERELEASE	4
#define FS_QUAKE_FROM_NONE		0
#define FS_QUAKE_FROM_PATH		1
#define FS_QUAKE_FROM_BASEDIR		2
#define FS_QUAKE_FROM_STEAM		3
#define FS_QUAKE_FROM_STEAM_RERELEASE	4
#define FS_QUAKE_FROM_GOG		5
#define FS_QUAKE_FROM_GOG_ENHANCED	6
#define FS_QUAKE_FROM_EPIC		7
@FLAVOR_DEFINES@
static int	sim_probe = FS_QUAKE_PROBE_OK;
static int	sim_found;		/* what a store search finds, FS_QUAKE_FOUND_* */
static int	sim_switch;		/* FS_QUAKE_FLAVOR_* a switch names, or ASK */
static int	last_found;
static int	probes;
static int FS_QuakeProbe (const char *setting, char *found, size_t size, int *registered)
{
	probes++;
	last_found = *setting ? 0 : sim_found;	/* a set quake_path searches no store */
	q_strlcpy (found, sim_probe == FS_QUAKE_PROBE_OK ? "/store/id1/PAK0.PAK" : "", size);
	*registered = 0;
	return sim_probe;
}
static int FS_QuakeFoundFrom (void) { return FS_QUAKE_FROM_STEAM; }
static int FS_QuakeFlavors (void) { return last_found; }
static cvar_t quake_flavor;
static int FS_QuakeFlavor (int *fixed)
{
	/* fs_quake_flavor's rules, which the Rust half of this test runs */
	if (fixed)
		*fixed = sim_switch != FS_QUAKE_FLAVOR_ASK;
	if (sim_switch != FS_QUAKE_FLAVOR_ASK)
		return sim_switch;
	if (!strcasecmp (quake_flavor.string, "remastered"))
		return FS_QUAKE_FLAVOR_REMASTERED;
	if (!strcasecmp (quake_flavor.string, "original"))
		return FS_QUAKE_FLAVOR_ORIGINAL;
	return FS_QUAKE_FLAVOR_ASK;
}
static int FS_QuakeRereleaseSupports (int mode) { (void) mode; return 1; }
static int FS_QuakeModeForGame (const char *g) { return g ? 1 : 0; }

/* the menu around it */
enum { key_game, key_menu };
enum { m_none, m_quakemodes };
enum { MGRAB_NONE, MGRAB_SLIDER };
static int	m_state, m_entersound, m_grab, menu_mouse_moved, menu_mouse_y;
static char	fs_gamedir_nopath[64] = "data1";
static double	realtime;
static int	mods_menu, main_menu;
static char	lastsound[64], cbuf[256];
static void Key_SetDest (int d) { (void) d; }
static qboolean Key_IsDown (int k) { (void) k; return false; }
static char *Sys_GetClipboardData (void) { return NULL; }
static void Z_Free (void *p) { free (p); }
static void M_Menu_Mods_f (void) { mods_menu++; m_state = m_none; }
static void M_Menu_Main_f (void) { main_menu++; m_state = m_none; }
static void S_LocalSound (const char *s) { q_strlcpy (lastsound, s, sizeof(lastsound)); }
static void Cbuf_AddText (const char *t) { strncat (cbuf, t, sizeof(cbuf) - strlen (cbuf) - 1); }
static char *va (const char *fmt, ...)
{
	static char	buf[256];
	va_list		ap;

	va_start (ap, fmt);
	vsnprintf (buf, sizeof(buf), fmt, ap);
	va_end (ap);
	return buf;
}
static int M_ScreenYToCanvasY (int y) { return y; }
static void M_HoverSound (int i) { (void) i; }
static void ScrollTitle (const char *n) { (void) n; }
static void Draw_SetCharacterAlpha (float a) { (void) a; }
static void M_DrawCharacter (int x, int y, int c) { (void) x; (void) y; (void) c; }

/* what a frame drew */
typedef struct { int x, y, white; char text[64]; } drawn_t;
static drawn_t	drawn[64];
static int	numdrawn;
static void M_Draw (int x, int y, const char *t, int white)
{
	if (numdrawn < 64)
	{
		drawn[numdrawn].x = x;
		drawn[numdrawn].y = y;
		drawn[numdrawn].white = white;
		q_strlcpy (drawn[numdrawn].text, t, sizeof(drawn[0].text));
		numdrawn++;
	}
}
static void M_Print (int x, int y, const char *t) { M_Draw (x, y, t, 0); }
static void M_PrintWhite (int x, int y, const char *t) { M_Draw (x, y, t, 1); }
"""

MENU_MAIN = r"""
static int	fails;
#define CHECK(c, m) do { if (!(c)) { printf ("FAIL: %s\n", m); fails++; } } while (0)

static const drawn_t *find (const char *text)
{
	int	i;

	for (i = 0; i < numdrawn; i++)
		if (!strcmp (drawn[i].text, text))
			return &drawn[i];
	return NULL;
}

static void frame (void)
{
	int	i;

	numdrawn = 0;
	M_QuakeModes_Draw ();
	for (i = 0; i < numdrawn; i++)
	{
		if (drawn[i].x < 0 || drawn[i].x + 8 * (int) strlen (drawn[i].text) > 320 ||
		    drawn[i].y < 0 || drawn[i].y + 8 > 200)
		{
			printf ("FAIL: \"%s\" at %d,%d is off the menu\n", drawn[i].text, drawn[i].x, drawn[i].y);
			fails++;
		}
	}
}

static void press (int key) { M_QuakeModes_Key (key); }

static char *cfg (void)
{
	static char	buf[1024];
	char		path[1100];
	FILE		*f;
	size_t		n;

	snprintf (path, sizeof(path), "%s/quakepath.cfg", userdir);
	buf[0] = 0;
	if ((f = fopen (path, "r")))
	{
		n = fread (buf, 1, sizeof(buf) - 1, f);
		buf[n] = 0;
		fclose (f);
	}
	return buf;
}

/* a restart: the cvars back to their defaults, then quakepath.cfg read */
static void restart (void)
{
	quake_path.string = "";
	quake_flavor.string = "";
	quake_path.callback = quake_flavor.callback = NULL;
	QuakePath_Read ();
	Cvar_SetCallback (&quake_path, QuakePath_f);
	Cvar_SetCallback (&quake_flavor, QuakeFlavor_f);
}

int main (int argc, char **argv)
{
	const drawn_t	*d;
	int		i;

	q_strlcpy (userdir, argv[1], sizeof(userdir));
	(void) argc;
	M_QuakeModes_Init ();

	/* Both found, nothing kept: the question, Remastered first and chosen. */
	sim_found = FS_QUAKE_FOUND_ORIGINAL | FS_QUAKE_FOUND_RERELEASE;
	M_Menu_QuakeModes_f ();
	CHECK (quake_asking, "both found and not asked: no question");
	frame ();
	CHECK (find ("Which Quake version would") && find ("you like to play?"), "the question is not drawn");
	d = find ("Remastered");
	CHECK (d && d->white, "Remastered is not the default answer");
	d = find ("Original");
	CHECK (d && !d->white, "Original is highlighted with Remastered");
	CHECK (!find ("Quake data (id1 or PAK0.PAK):"), "the modes are drawn under the question");
	CHECK (find ("Remastered") && find ("Original") && find ("Remastered")->y < find ("Original")->y,
	       "Remastered is not first");

	/* Esc leaves without an answer, and the question comes back. */
	press (K_ESCAPE);
	CHECK (mods_menu == 1 && !quake_asking, "Esc on the question does not go back to Mods");
	CHECK (!quake_flavor.string[0], "Esc on the question kept an answer");
	M_Menu_QuakeModes_f ();
	CHECK (quake_asking, "the question does not come back after Esc");

	/* Enter on the default keeps Remastered, in quakepath.cfg. */
	press (K_ENTER);
	CHECK (!quake_asking, "Enter does not answer the question");
	CHECK (!strcmp (quake_flavor.string, "remastered"), "Enter on the default is not remastered");
	CHECK (strstr (cfg (), "quake_flavor \"remastered\"\n") != NULL, "the answer is not in quakepath.cfg");
	CHECK (m_state == m_quakemodes, "answering leaves the Quake modes menu");

	/* Kept: no question again, now or after a restart. */
	M_Menu_QuakeModes_f ();
	CHECK (!quake_asking, "asked again after an answer");
	restart ();
	CHECK (!strcmp (quake_flavor.string, "remastered"), "the answer does not survive a restart");
	M_Menu_QuakeModes_f ();
	CHECK (!quake_asking, "asked again after a restart");

	/* Down onto Original, Enter: original. */
	Cvar_Set ("quake_flavor", "");
	M_Menu_QuakeModes_f ();
	press (K_DOWNARROW);
	CHECK (quake_ask_cursor == 1, "down does not move to Original");
	press (K_ENTER);
	CHECK (!strcmp (quake_flavor.string, "original"), "Enter on Original is not original");

	/* The Version row: under the modes, the kept flavour, Enter flips it. */
	frame ();
	d = find ("Version");
	CHECK (d != NULL, "no Version row with both found");
	CHECK (find ("Original") && find ("Original")->white, "the Version row does not say Original");
	for (i = 0; i < 4; i++)
		press (K_DOWNARROW);
	CHECK (quake_cursor == QUAKE_VERSION_ROW, "down from the last mode does not reach Version");
	frame ();
	CHECK (find ("Version") && find ("Version")->white, "the Version row is not highlighted");
	CHECK (find ("Original or 2021 rerelease") != NULL, "the Version row has no description");
	press (K_ENTER);
	CHECK (!strcmp (quake_flavor.string, "remastered"), "Enter on Version does not switch to remastered");
	CHECK (m_state == m_quakemodes && !main_menu && !cbuf[0], "Enter on Version switches the game");
	press (K_LEFTARROW);
	CHECK (!strcmp (quake_flavor.string, "original"), "left on Version does not switch back");
	press (K_RIGHTARROW);
	CHECK (!strcmp (quake_flavor.string, "remastered"), "right on Version does not switch");
	frame ();
	CHECK (find ("Remastered") && find ("Remastered")->white, "the Version row does not follow");
	press (K_DOWNARROW);
	CHECK (quake_cursor == 0, "down from Version does not wrap to the data row");
	press (K_UPARROW);
	CHECK (quake_cursor == QUAKE_VERSION_ROW, "up from the data row does not wrap to Version");

	/* quake_path written: the flavour is kept beside it, and both read back. */
	probes = 0;
	Cvar_Set ("quake_path", "/q/id1");
	CHECK (strstr (cfg (), "quake_path \"/q/id1\"\n") && strstr (cfg (), "quake_flavor \"remastered\"\n"),
	       "writing quake_path drops quake_flavor");
	restart ();
	CHECK (!strcmp (quake_path.string, "/q/id1") && !strcmp (quake_flavor.string, "remastered"),
	       "quake_path and quake_flavor do not both survive a restart");

	/* A set quake_path searches no store: no question, no Version row. */
	Cvar_Set ("quake_flavor", "");
	M_Menu_QuakeModes_f ();
	CHECK (!quake_asking, "a set quake_path asks which flavour");
	frame ();
	CHECK (!find ("Version"), "a set quake_path shows the Version row");
	Cvar_Set ("quake_path", "");

	/* A typo is refused, not taken as not asked. */
	Cvar_Set ("quake_flavor", "original");
	conbuf[0] = 0;
	Cvar_Set ("quake_flavor", "orignal");
	CHECK (!strcmp (quake_flavor.string, "original"), "a typo in quake_flavor is kept");
	CHECK (strstr (conbuf, "quake_flavor") != NULL, "a typo in quake_flavor is refused silently");
	CHECK (strstr (cfg (), "quake_flavor \"original\"\n") != NULL, "a typo reached quakepath.cfg");
	Cvar_Set ("quake_flavor", "Remastered");
	CHECK (strstr (cfg (), "quake_flavor \"Remastered\"\n") != NULL, "a capital is refused");

	/* A switch decides: no question, a Version row that cannot change. */
	Cvar_Set ("quake_flavor", "");
	sim_switch = FS_QUAKE_FLAVOR_REMASTERED;
	M_Menu_QuakeModes_f ();
	CHECK (!quake_asking, "asked despite -remastered");
	frame ();
	CHECK (find ("Version") && find ("Remastered"), "the Version row does not show what -remastered chose");
	quake_cursor = QUAKE_MODES;
	press (K_DOWNARROW);
	CHECK (quake_cursor == 0, "the Version row is selectable while -remastered decides");
	quake_cursor = QUAKE_VERSION_ROW;
	press (K_ENTER);
	CHECK (!quake_flavor.string[0], "Enter on Version changes the flavour while -remastered decides");
	sim_switch = FS_QUAKE_FLAVOR_ASK;

	/* Only one flavour found: no question, no Version row. */
	for (i = FS_QUAKE_FOUND_ORIGINAL; i <= FS_QUAKE_FOUND_RERELEASE; i++)
	{
		sim_found = i;
		M_Menu_QuakeModes_f ();
		CHECK (!quake_asking, "asked with one flavour found");
		frame ();
		CHECK (!find ("Version"), "a Version row with one flavour found");
		quake_cursor = QUAKE_MODES;
		press (K_DOWNARROW);
		CHECK (quake_cursor == 0, "the Version row is selectable with one flavour found");
	}

	/* No Quake at all: typing where it is comes first, not the question. */
	sim_found = FS_QUAKE_FOUND_ORIGINAL | FS_QUAKE_FOUND_RERELEASE;
	sim_probe = FS_QUAKE_PROBE_UNSET;
	M_Menu_QuakeModes_f ();
	CHECK (quake_editing && !quake_asking, "no Quake found, yet the question");
	quake_editing = false;
	sim_probe = FS_QUAKE_PROBE_OK;

	/* The pointer: a click picks the answer under it, and nothing off them. */
	M_Menu_QuakeModes_f ();
	CHECK (quake_asking, "no question for the pointer");
	menu_mouse_y = M_QuakeRowY (2) + 3;
	CHECK (!M_QuakeModes_MousePress () && quake_ask_cursor == 1, "a click on Original does not pick it");
	menu_mouse_y = 20;
	CHECK (M_QuakeModes_MousePress () && quake_ask_cursor == 1, "a click off the answers acts");
	press (K_ENTER);
	CHECK (!strcmp (quake_flavor.string, "original"), "Enter after a click on Original");

	return fails != 0;
}
"""


def run_menu(cc, menu, h, td, tag):
    start = menu.find("typedef struct\n{\n\tconst char\t*label;")
    try:
        key = function(menu, "static void M_QuakeModes_Key (int key)")
    except (AttributeError, ValueError):
        return "M_QuakeModes_Key not found"
    if start < 0:
        return "quakemode_t not found"
    chunk = menu[start:menu.index(key) + len(key)]
    defines = "\n".join(re.findall(r"#define\s+FS_QUAKE_(?:FOUND|FLAVOR)_\w+\s+\d+", h))
    src = Path(td) / ("menu_%s.c" % tag)
    exe = Path(td) / ("menu_%s" % tag)
    src.write_text(MENU_PRELUDE.replace("@FLAVOR_DEFINES@", defines) + chunk + MENU_MAIN)
    r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror", "-Wno-unused-function", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "menu compile failed:\n" + r.stdout + r.stderr
    userdir = Path(td) / ("user_%s" % tag)
    userdir.mkdir()
    r = subprocess.run([str(exe), str(userdir)], capture_output=True, text=True)
    if r.returncode:
        return (r.stdout + r.stderr) or "menu run failed"
    return None


# ----------------------------------------------------------- source checks

def source_checks(srcs):
    errs = []
    rs, menu, h, usage = srcs["rs"], srcs["menu"], srcs["h"], srcs["usage"]
    try:
        locate = function(rs, "unsafe fn fs_quake_locate(setting: *const c_char, out: &mut [c_char; MAX_OSPATH]) -> bool")
        unset = locate[:locate.index("FS_QUAKE_PATH_RELATIVE =>")]
        if not re.search(r"let flavor = fs_quake_flavor\(&mut fixed\);\s*let mut seen = 0;\s*"
                         r"FS_QUAKE_FROM = quakestore::pick\(&dirs\[\.\.count\], flavor, out, &mut seen\);\s*"
                         r"FS_QUAKE_FOUND = seen;", unset):
            errs.append("an unset quake_path does not pick by fs_quake_flavor, or forgets what it found")
        if "FS_QUAKE_FOUND = 0;" not in locate[:locate.index("match fs_quake_path_kind")]:
            errs.append("a set quake_path keeps the last store search's flavours")
        probe = function(rs, 'pub unsafe extern "C" fn FS_QuakeProbe(')
        if "FS_QUAKE_PROBE_FOUND = FS_QUAKE_FOUND;" not in probe:
            errs.append("FS_QuakeProbe does not record which flavours it found")
        if "FS_QUAKE_PROBE_FOUND as c_int" not in function(rs, 'pub unsafe extern "C" fn FS_QuakeFlavors()'):
            errs.append("FS_QuakeFlavors does not report the probe's flavours")
        flav = function(rs, 'pub unsafe extern "C" fn FS_QuakeFlavor(fixed: *mut c_int) -> c_int')
        if "let flavor = fs_quake_flavor(&mut f);" not in flav or "*fixed = f as c_int;" not in flav:
            errs.append("FS_QuakeFlavor is not fs_quake_flavor")
        opened = function(rs, "unsafe fn fs_quake_open(")
        if not re.search(r"if FS_QUAKE_FOUND == quakestore::FOUND_ORIGINAL \| quakestore::FOUND_RERELEASE\s*"
                         r"&& fs_quake_flavor\(&mut fixed\) == quakestore::FLAVOR_ASK\s*\{\s*CON_Printf\(\s*"
                         r"PRINT_NORMAL,\s*c\"The 2021 rerelease is installed too; Mods > Quake, quake_flavor "
                         r"or -remastered picks it\\n\"", opened):
            errs.append("Host_Game_f does not say it played the original without asking")
    except (AttributeError, ValueError) as e:
        errs.append("quakefs.rs: %s" % e)
    try:
        add = function(rs, "unsafe fn fs_add_game_directory(dir: *const c_char, base_fs: c_int)")
        if not re.search(r"\(&raw mut FS_USERDIR\)\.cast::<c_char>\(\),\s*MAX_OSPATH,\s*dir,\s*\);\s*"
                         r"fs_quake_flavor_userdir\(dir\);", add):
            errs.append("fs_add_game_directory does not move the rerelease's userdir half")
        if "FS_QUAKE_RERELEASE = fs_quake_set_rerelease(set);" not in function(rs, "unsafe fn fs_quake_install("):
            errs.append("mounting the Quake PAKs does not record whether they are the rerelease's")
        if "FS_QUAKE_RERELEASE = false;" not in function(rs, "unsafe fn fs_quake_unmount("):
            errs.append("unmounting the Quake PAKs keeps the rerelease's flag")
        if 'set.count > 0 && fs_quake_pack_has(set.pak[0], c"maps/e2m1.bsp")' not in \
                function(rs, "unsafe fn fs_quake_set_rerelease(set: &QuakePaks) -> bool"):
            errs.append("fs_quake_set_rerelease is not fs_quake_pak0_verdict's E2M1 test")
        game = function(rs, 'unsafe extern "C" fn Host_Game_f()')
        if not re.search(r"if fs_quake_flavor_subdir\(qmode, fs_quake_set_rerelease\(&qpaks\)\)\.is_none\(\) \{"
                         r"\s*q_snprintf\(", game):
            errs.append("game <mode> on the rerelease creates the original's folder")
    except (AttributeError, ValueError) as e:
        errs.append("quakefs.rs: %s" % e)
    for decl in ("int FS_QuakeFlavors (void);", "int FS_QuakeFlavor (int *fixed);"):
        if decl not in h:
            errs.append("quakefs.h does not declare %s" % decl)
    try:
        if "quake_flavors = FS_QuakeFlavors ();" not in function(menu, "static int M_QuakeProbe (void)"):
            errs.append("the menu probe forgets which flavours it found")
    except (AttributeError, ValueError) as e:
        errs.append("menu.c: %s" % e)
    for text in ("quake_flavor", "-remastered", "-original", "ChooseQuakeFlavor", "Version", ".rerelease"):
        if text not in usage:
            errs.append("USAGE.md does not mention %s" % text)
    return errs


def check(srcs, cc, td, tag):
    errs = source_checks(srcs)
    if errs:
        return "\n".join(errs)
    return run_rust(srcs["rs"], srcs["store"], td, tag) or run_userdir(srcs["rs"], td, tag) or \
        run_menu(cc, srcs["menu"], srcs["h"], td, tag)


MUTANTS = [
    # quakefs.rs: the choice
    ("-remastered is not a switch", "rs", 'c"-remaster", c"-remastered"]', 'c"-remaster"]', 1),
    ("-original is not a switch", "rs", '[c"-preforiginal", c"-original"]', '[c"-preforiginal"]', 1),
    ("-prefremaster is not a switch", "rs", '[c"-prefremaster", ', "[", 1),
    ("the original switches are tested first", "rs",
     "    for flag in [c\"-prefremaster\", c\"-remaster\", c\"-remastered\"] {\n"
     "        if COM_CheckParm(flag.as_ptr()) != 0 {\n            return quakestore::FLAVOR_REMASTERED;\n        }\n    }\n"
     "    for flag in [c\"-preforiginal\", c\"-original\"] {\n"
     "        if COM_CheckParm(flag.as_ptr()) != 0 {\n            return quakestore::FLAVOR_ORIGINAL;\n        }\n    }\n",
     "    for flag in [c\"-preforiginal\", c\"-original\"] {\n"
     "        if COM_CheckParm(flag.as_ptr()) != 0 {\n            return quakestore::FLAVOR_ORIGINAL;\n        }\n    }\n"
     "    for flag in [c\"-prefremaster\", c\"-remaster\", c\"-remastered\"] {\n"
     "        if COM_CheckParm(flag.as_ptr()) != 0 {\n            return quakestore::FLAVOR_REMASTERED;\n        }\n    }\n", 1),
    ("a switch does not say it decided", "rs", "    *fixed = true;\n", "    *fixed = false;\n", 1),
    ("the cvar says it decided", "rs", "    *fixed = false;\n    fs_quake_flavor_value(", "    fs_quake_flavor_value(", 1),
    ("quake_flavor is ignored", "rs",
     'fs_quake_flavor_value(CStr::from_ptr(Cvar_VariableString(c"quake_flavor".as_ptr())).to_bytes())',
     "quakestore::FLAVOR_ASK", 1),
    ("quake_flavor is case-sensitive", "rs",
     'value.eq_ignore_ascii_case(b"remastered")', 'value == b"remastered"', 1),
    ("an unknown quake_flavor is the original", "rs",
     "    } else {\n        quakestore::FLAVOR_ASK\n    }", "    } else {\n        quakestore::FLAVOR_ORIGINAL\n    }", 1),
    ("the hint shows after an answer", "rs",
     "&& fs_quake_flavor(&mut fixed) == quakestore::FLAVOR_ASK", "&& fs_quake_flavor(&mut fixed) != quakestore::FLAVOR_ASK", 1),
    ("a set quake_path keeps the store's flavours", "rs", "    FS_QUAKE_FOUND = 0;\n", "", 1),
    # quakefs.rs: one folder per flavour
    ("the original's folder moves too", "rs",
     "    if mode != FS_QUAKE_NONE && rerelease {", "    if mode != FS_QUAKE_NONE {", 1),
    ("a mod's folder moves under the rerelease", "rs",
     "    if mode != FS_QUAKE_NONE && rerelease {", "    if rerelease {", 1),
    ("the rerelease's folder is not hidden", "rs",
     'const FS_QUAKE_RERELEASE_DIR: &CStr = c".rerelease";', 'const FS_QUAKE_RERELEASE_DIR: &CStr = c"rerelease";', 1),
    ("the gamedir stays the original's folder where the userdir is the Hexen II folder", "rs",
     "    if strcmp((&raw const FS_GAMEDIR).cast::<c_char>(), (&raw const FS_USERDIR).cast::<c_char>()) == 0 {\n"
     "        q_strlcpy((&raw mut FS_GAMEDIR).cast::<c_char>(), path.as_ptr(), MAX_OSPATH);\n    }\n", "", 1),
    ("the gamedir always moves", "rs",
     "    if strcmp((&raw const FS_GAMEDIR).cast::<c_char>(), (&raw const FS_USERDIR).cast::<c_char>()) == 0 {\n",
     "    if true {\n", 1),
    ("the .rerelease folder is not created", "rs",
     "    Sys_mkdir(path.as_ptr(), 0);\n    let n = strlen(path.as_ptr());", "    let n = strlen(path.as_ptr());", 1),
    ("fs_add_game_directory keeps the original's folder", "rs", "    fs_quake_flavor_userdir(dir);\n", "", 1),
    ("the mount forgets it is the rerelease", "rs",
     "    FS_QUAKE_RERELEASE = fs_quake_set_rerelease(set);\n", "    FS_QUAKE_RERELEASE = false;\n", 1),
    ("unmounting keeps the rerelease flag", "rs", "    FS_QUAKE_RERELEASE = false;\n    FS_QUAKE_PAK[0] = 0;",
     "    FS_QUAKE_PAK[0] = 0;", 1),
    ("the rerelease is told by E1M1", "rs",
     'fs_quake_pack_has(set.pak[0], c"maps/e2m1.bsp")', 'fs_quake_pack_has(set.pak[0], c"maps/e1m1.bsp")', 1),
    ("game <mode> on the rerelease creates the original's folder", "rs",
     "        if fs_quake_flavor_subdir(qmode, fs_quake_set_rerelease(&qpaks)).is_none() {",
     "        if true {", 1),
    # menu.c: the question
    ("the question is never asked", "menu",
     "\tif (M_QuakeFlavorAsk ())\n\t{\n\t\tquake_asking = true;", "\tif (0)\n\t{\n\t\tquake_asking = true;", 1),
    ("asked again after an answer", "menu",
     "M_QuakeBothFound () && FS_QuakeFlavor (NULL) == FS_QUAKE_FLAVOR_ASK;", "M_QuakeBothFound ();", 1),
    ("asked with one flavour", "menu",
     "\treturn quake_flavors == (FS_QUAKE_FOUND_ORIGINAL | FS_QUAKE_FOUND_RERELEASE);", "\treturn quake_flavors != 0;", 1),
    ("the probe forgets the flavours", "menu", "\t\tquake_flavors = FS_QuakeFlavors ();\n", "", 1),
    ("Original is the default answer", "menu", "\t\tquake_ask_cursor = 0;\n", "\t\tquake_ask_cursor = 1;\n", 1),
    ("the answers are swapped", "menu",
     "{ FS_QUAKE_FLAVOR_REMASTERED, FS_QUAKE_FLAVOR_ORIGINAL }", "{ FS_QUAKE_FLAVOR_ORIGINAL, FS_QUAKE_FLAVOR_REMASTERED }", 1),
    ("Esc stays on a menu with no answer", "menu",
     "\t\tquake_asking = false;\n\t\tM_Menu_Mods_f ();\n", "\t\tquake_asking = false;\n", 1),
    ("Esc answers", "menu",
     "\t\tquake_asking = false;\n\t\tM_Menu_Mods_f ();\n",
     "\t\tquake_asking = false;\n\t\tM_QuakeFlavorSet (FS_QUAKE_FLAVOR_ORIGINAL);\n\t\tM_Menu_Mods_f ();\n", 1),
    ("the question is drawn over the modes", "menu",
     "\t\tM_QuakeAskDraw ();\n\t\treturn;\n", "\t\tM_QuakeAskDraw ();\n", 1),
    ("a click off the answers acts", "menu",
     "\t\tif (row < 0)\n\t\t\treturn true;\n\t\tquake_ask_cursor", "\t\tif (row < 0)\n\t\t\trow = 0;\n\t\tquake_ask_cursor", 1),
    # menu.c: kept in quakepath.cfg
    ("the answer is not written", "menu",
     "\t\t    \"quake_flavor \\\"%s\\\"\\n\", value, flavor);", "\t\t    \"quake_flavor \\\"%s\\\"\\n\", value, \"\");", 1),
    ("the answer is not read back", "menu",
     'QuakePath_ParseLine (line, "quake_flavor")', 'QuakePath_ParseLine (line, "quake_flavorx")', 1),
    ("writing quake_path drops the answer", "menu",
     "\tQuakePath_Write (var->string, quake_flavor.string);", "\tQuakePath_Write (var->string, \"\");", 1),
    ("a typo is accepted", "menu",
     "\tif (var->string[0] && q_strcasecmp (var->string, \"remastered\") &&",
     "\tif (0 && q_strcasecmp (var->string, \"remastered\") &&", 1),
    ("a typo is refused without saying so", "menu",
     "\t\tCon_Printf (\"quake_flavor is \\\"remastered\\\", \\\"original\\\" or \\\"\\\"\\n\");\n", "", 1),
    # menu.c: the Version row
    ("the Version row is never selectable", "menu",
     "\t\treturn M_QuakeFlavorChangeable ();", "\t\treturn false;", 1),
    ("the Version row ignores a switch", "menu",
     "\treturn M_QuakeBothFound () && !fixed;", "\treturn M_QuakeBothFound ();", 1),
    ("the Version row does not flip", "menu",
     "FS_QUAKE_FLAVOR_ORIGINAL : FS_QUAKE_FLAVOR_REMASTERED);", "FS_QUAKE_FLAVOR_REMASTERED : FS_QUAKE_FLAVOR_REMASTERED);", 1),
    ("the Version row ignores left and right", "menu",
     "(key == K_ENTER || key == K_GP_A || key == K_LEFTARROW || key == K_RIGHTARROW)",
     "(key == K_ENTER || key == K_GP_A)", 1),
    ("the Version row is drawn with one flavour", "menu",
     "\tif (M_QuakeBothFound ())\n\t{\n\t\tint\t\tfixed;", "\tif (1)\n\t{\n\t\tint\t\tfixed;", 1),
    ("the Version row runs off the bottom", "menu",
     "#define\tQUAKE_DESC_Y\t(QUAKE_LIST_Y + QUAKE_MODES * 10 + 22)",
     "#define\tQUAKE_DESC_Y\t(QUAKE_LIST_Y + QUAKE_MODES * 10 + 62)", 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:70], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


def main():
    srcs = {"rs": QUAKEFS.read_text(), "store": STORE.read_text(), "menu": MENU.read_text(),
            "h": QUAKEFS_H.read_text(), "usage": USAGE.read_text()}
    cc = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory() as td:
        err = check(srcs, cc, td, "real")
        if err:
            sys.exit("FAIL:\n" + err)
        if "--no-mutants" in sys.argv:
            print("PASS Mods > Quake asks which Quake to play (#1191), mutants skipped")
            return
        missed = []
        for i, (name, which, old, new, count) in enumerate(MUTANTS):
            if not check(apply(srcs, which, old, new, count), cc, td, "m%02d" % i):
                missed.append(name)
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS Mods > Quake asks which Quake to play (#1191): %d command lines, %d mutants caught"
          % (len(RUST_CASES), len(MUTANTS)))


if __name__ == "__main__":
    main()
