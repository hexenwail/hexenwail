#!/usr/bin/env python3
"""HexenWorld holds an attack or jump press until a move packet carries it
(GitHub #659).

CL_GetButtonBits reads in_attack and in_jump as `state & 3`, the key's level
(bit 0) or a press since the last sample (bit 1), and clears bit 1 as it
reads.  HWCL_SendCmd returns early when the netchan is choked, so the bits
sampled on that tick were dropped with it: a key pressed and released
inside a choked window was up again by the next sample and never reached
the server.  Same class as #570 (an impulse sampled on a choked tick).

CL_GetButtonBits now also reports which bits a press set (`edges`), and
HWCL_SendCmd keeps those in hwcl_held_buttons until a packet carrying them
has left (HWNetchan_Transmit returned true), as hwcl_held_impulse does.
Only the press is held: the level in `buttons` is this tick's, so a key
released inside the window goes out released.  CL_Muzzle_Attack still fires
from CL_GetButtonBits, at the sample, so a held-over bit does not fire it
again.  Hexen II's own path (CL_SendMove) passes NULL and has no rate gate:
it sends every sample.

This links the registered Rust button callbacks and CL_GetButtonBits from
cl_buttons.rs with the real HWCL_SendCmd out of cl_hw.c (with the real
cl_hw_predict.inc for the command ring), against a stub netchan that records
the current usercmd's buttons for every packet, and checks:

  * an attack tap and a jump tap inside a choked window reach the server
    once, on the first packet after it, under the sequence the ring records;
  * CL_Muzzle_Attack fires once for that tap;
  * a key held into the window and released inside it goes out released,
    and fires no muzzle after the release (the level is not held);
  * a key pressed inside the window and released after it is not sent
    again after the release;
  * a tap between two unchoked ticks goes out once;
  * a packet the netchan refuses (overflow) or crowds out (#652) keeps the
    press held;
  * crouch is level only and is never held over;
  * a press sampled while not connected is dropped;
  * over a long random key sequence, CL_GetButtonBits returns exactly the
    pre-#659 bits and muzzle calls, with edges or NULL, and edges is always
    a subset of the bits (Hexen II's path is unchanged);

and pins the wiring (source checks): the declaration, the reset with the
ring in HWCL_Disconnect, HWCL_Changing and HWCL_ParseServerData, CL_SendCmd
sampling once and passing the edges, and CL_SendMove passing NULL.

Every run also applies a list of mutations in memory and requires each to
be caught by a check (a mutant that no longer compiles counts as missed),
plus a control that must still pass, so a check that has gone
blind fails here.  The first mutation is the pre-#659 code.

Needs python3, rustc and a C compiler; compatibility.yml.

  python3 tools/test_hw_tap_hold.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import argparse
import sys
import tempfile

from hw_prediction_fixture import prediction_lib

ROOT = Path(__file__).resolve().parents[1]
CLHW = ROOT / "engine/hexen2/cl_hw.c"
CLIN = ROOT / "engine/hexen2/cl_input.c"
BUTTONS = ROOT / "engine/rust/src/cl_buttons.rs"
CLMAIN = ROOT / "engine/hexen2/cl_main.c"
INC = ROOT / "engine/hexen2/cl_hw_predict.inc"

PRELUDE = r'''
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
typedef unsigned char byte;
typedef float vec_t;
typedef vec_t vec3_t[3];
#define VectorCopy(a,b)		((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorSubtract(a,b,c)	((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define VectorClear(a)		((a)[0] = (a)[1] = (a)[2] = 0)
#define VectorLength(a)		sqrt ((a)[0] * (a)[0] + (a)[1] * (a)[1] + (a)[2] * (a)[2])
'''

RUST_BUTTONS = r'''
mod cmd {
    use core::ffi::c_char;
    extern "C" {
        pub fn Cmd_Argv(index: i32) -> *const c_char;
        pub fn Cmd_Argc() -> i32;
        pub fn Cmd_AddCommand(name: *const c_char, callback: Option<unsafe extern "C" fn()>);
    }
}
mod cvar {
    #[repr(C)] pub struct CvarC { pub integer: i32, pub value: f32 }
    extern "C" { pub fn Cvar_SetQuick(var: *mut CvarC, value: *const core::ffi::c_char); }
}
#[no_mangle]
unsafe extern "C" fn test_button(bit: i32) -> *mut Button {
    match bit { 1 => &raw mut ATTACK, 2 => &raw mut JUMP, _ => &raw mut CROUCH }
}
'''

# What KeyDown/KeyUp/CL_GetButtonBits and HWCL_SendCmd reach outside
# themselves, stubbed.  The netchan records the current command's buttons
# for each packet that leaves.
STUBS = r'''
typedef struct { int down[2]; int state; } kbutton_t;
extern kbutton_t *test_button(int bit);
#define in_attack (*test_button(1))
#define in_jump (*test_button(2))
#define in_crouch (*test_button(4))
extern kbutton_t in_forward;
extern int info_up;
extern int CL_GetButtonBits(int *edges), CL_GetImpulse(void), CL_MouseLookActive(void);
extern float CL_KeyState(kbutton_t *button);
extern void CL_InitButtons(void);
static char argv1[16];
const char *Cmd_Argv(int i) { (void)i; return argv1; }
int Cmd_Argc(void) { return *argv1 ? 2 : 1; }
static int muzzle, warnings, drift, dest;
void CON_Printf(unsigned flags, const char *fmt, ...) { (void)flags; (void)fmt; warnings++; }
void CL_Muzzle_Attack(void) { muzzle++; }
int Key_GetDest(void) { return dest; }
void V_StartPitchDrift(void) { drift++; }
typedef struct { int integer; float value; } test_cvar;
test_cvar freelook, lookspring = {1, 1}, cl_mwheelpitch = {5, 5};
static float pitch;
float *const cl_wheel_pitch = &pitch;
void Cvar_SetQuick(test_cvar *v, const char *s) { v->integer = atoi(s); }
static const char *names[39];
static void (*bindings[39])(void);
static int registered;
void Cmd_AddCommand(const char *name, void (*fn)(void)) {
    if (registered >= 39) abort();
    names[registered] = name;
    bindings[registered++] = fn;
}
static void command(const char *name, int key) {
    if (key) snprintf(argv1, sizeof(argv1), "%d", key);
    else argv1[0] = 0;
    for (int i = 0; i < registered; i++)
        if (!strcmp(name, names[i])) { bindings[i](); return; }
    abort();
}

typedef struct { vec3_t viewangles; float forwardmove, sidemove, upmove; byte lightlevel; } usercmd_t;
typedef struct { byte *data; int maxsize; int cursize; } sizebuf_t;
typedef struct { int outgoing_sequence; } stub_netchan_t;
enum { hwcl_disconnected, hwcl_connecting, hwcl_connected };
#define HW_CLC_MOVE 3

static struct { vec3_t viewangles; } cl;
static double host_frametime = 1.0 / 72;
static int hwcl_state = hwcl_connected;
static int hwcl_protocol = 1;
static stub_netchan_t hwcl_netchan;
static hwcl_predict_t hwcl_pred;
static hwcl_usercmd_t hwcl_cmd_history[3];
static qboolean hwcl_have_cmd_history;
static int hwcl_held_impulse;
static int hwcl_held_buttons;

static int can_packet = 1;	/* HWNetchan_CanPacket */
static int refuse = 0;		/* overflow: nothing sent, sequence kept */
static int crowd = 0;		/* the reliable part crowds the move out */
#define MAXPK 64
static int pending[3], npending;
static int pk_buttons[MAXPK], pk_seq[MAXPK], npk;

static qboolean HWNetchan_CanPacket (const stub_netchan_t *c) { (void)c; return can_packet; }
static void SZ_Init (sizebuf_t *b, byte *d, int n) { b->data = d; b->maxsize = n; b->cursize = 0; }
static void MSG_WriteByte (sizebuf_t *b, int v) { if (b->cursize < b->maxsize) b->data[b->cursize++] = (byte)v; }
static void HWCL_WriteUsercmd (sizebuf_t *b, const hwcl_usercmd_t *cmd, qboolean last)
{
	(void)b; (void)last;
	/* the increment inside the test: GCC 16's -Warray-bounds takes an
	 * unbounded npending++ to wrap to INT_MIN and fails the -Werror build */
	if (npending < 3)
		pending[npending++] = cmd->buttons;
}
/* As net_chan.c: overflow sends nothing and leaves the sequence; a reliable
 * part that leaves no room spends the sequence without the move. */
static qboolean HWNetchan_Transmit (stub_netchan_t *c, int len, byte *data)
{
	(void)len; (void)data;
	npending = 0;
	if (refuse)
		return false;
	if (crowd)
	{
		c->outgoing_sequence++;
		return false;
	}
	if (npk < MAXPK)
	{
		pk_buttons[npk] = pending[2];
		pk_seq[npk] = c->outgoing_sequence;
		npk++;
	}
	c->outgoing_sequence++;
	return true;
}
'''

HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL line %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

/* The pre-#659 CL_GetButtonBits, for the equivalence check. */
static int ref_bits (kbutton_t *a, kbutton_t *j, kbutton_t *c, int *muz)
{
	int bits = 0;

	if (a->state & 3)
	{
		bits |= 1;
		(*muz)++;
	}
	a->state &= ~2;
	if (j->state & 3)
		bits |= 2;
	j->state &= ~2;
	if (c->state & 1)
		bits |= 4;
	return bits;
}

static void press (kbutton_t *b, int key) {
    command(b == &in_attack ? "+attack" : b == &in_jump ? "+jump" : "+crouch", key);
}
static void release (kbutton_t *b, int key) {
    command(b == &in_attack ? "-attack" : b == &in_jump ? "-jump" : "-crouch", key);
}

static void reset (void)
{
	memset (&in_attack, 0, sizeof(in_attack));
	memset (&in_jump, 0, sizeof(in_jump));
	memset (&in_crouch, 0, sizeof(in_crouch));
	muzzle = 0;
	hwcl_state = hwcl_connected;
	hwcl_netchan.outgoing_sequence = 1;
	HWCL_PredReset (&hwcl_pred);
	memset (hwcl_cmd_history, 0, sizeof(hwcl_cmd_history));
	hwcl_have_cmd_history = false;
	hwcl_held_impulse = 0;
	hwcl_held_buttons = 0;
	can_packet = 1;
	refuse = 0;
	crowd = 0;
	npending = 0;
	npk = 0;
}

/* CL_SendCmd's HexenWorld branch: sample once, hand both to HWCL_SendCmd. */
static void tick (void)
{
	usercmd_t c;
	int buttons, edges;

	memset (&c, 0, sizeof(c));
	c.forwardmove = 200;
	buttons = CL_GetButtonBits (&edges);
	HWCL_SendCmd (&c, buttons, edges, 0);
}

static int packets_with (int bit)
{
	int i, n = 0;

	for (i = 0; i < npk; i++)
		if (pk_buttons[i] & bit)
			n++;
	return n;
}

static int ring_with (int bit, int *seq)
{
	int age, n = 0;

	for (age = 0; age < hwcl_pred.count; age++)
	{
		const hwcl_pred_cmd_t *c = &hwcl_pred.ring[age];
		if (c->cmd.buttons & bit)
		{
			n++;
			*seq = c->sequence;
		}
	}
	return n;
}

static void tap_in_choke (kbutton_t *b, int bit, const char *what)
{
	int seq = -1;

	reset ();
	tick ();
	can_packet = 0;
	tick ();
	press (b, 32);
	release (b, 32);
	tick ();
	tick ();
	CHECK (npk == 1, "%s: choked ticks send nothing (%d packets)", what, npk);
	can_packet = 1;
	tick ();
	tick ();
	tick ();
	CHECK (packets_with (bit) == 1, "%s: a tap inside a choked window reaches the server once (%d)", what, packets_with (bit));
	CHECK (npk == 4 && (pk_buttons[1] & bit), "%s: on the first packet after the choke", what);
	CHECK (ring_with (bit, &seq) == 1 && npk >= 2 && seq == pk_seq[1],
		"%s: the ring records it once, under the sequence it left with (%d, seq %d)", what, ring_with (bit, &seq), seq);
}

int main (void)
{
	int seq = -1;
	int i, m;
	unsigned rng = 12345;

	CL_InitButtons();
	command("+forward", 30); command("+forward", 30); command("+forward", 31);
	command("+forward", 32); command("-forward", 30); command("-forward", 32);
	CHECK(warnings == 1 && CL_KeyState(&in_forward) == 0.5f && CL_KeyState(&in_forward) == 1,
	      "repeat and third binding must not dislodge the second holder");
	command("-forward", 31); command("+forward", 30);
	CHECK(CL_KeyState(&in_forward) == 0.75f, "release and repress");
	command("-forward", 0);
	CHECK(CL_KeyState(&in_forward) == 0, "bare release clears all holders");
	command("+forward", 30); command("-forward", 30);
	CHECK(CL_KeyState(&in_forward) == 0.25f && CL_KeyState(&in_forward) == 0, "tap");
	command("impulse", 17);
	CHECK(CL_GetImpulse() == 17 && CL_GetImpulse() == 0, "one-shot impulse");
	command("+mlook", 0); command("+mlook", 37); command("-mlook", 37);
	CHECK(freelook.integer && CL_MouseLookActive() && !drift, "bare mlook migrates to freelook");
	command("-mlook", 0);
	CHECK(!freelook.integer && !CL_MouseLookActive() && drift == 1, "mlook release starts drift");
	command("-lookup", 30); command("-lookup", 203);
	CHECK(pitch == -5, "only wheel releases bank pitch");
	for (i = 0; i < 24; i++) command("-lookdown", 204);
	CHECK(pitch == 90, "wheel pitch saturates");
	dest = 1;
	command("-lookup", 203); command("+crouch", 38); command("+infoplaque", 39);
	CHECK(pitch == 90 && !info_up && !CL_GetButtonBits(NULL), "menu input is ignored");
	dest = 0;
	command("+crouch", 38); command("+infoplaque", 39);
	CHECK(info_up && CL_GetButtonBits(NULL) == 4, "game accepts crouch and plaque");
	dest = 1;
	command("-crouch", 38); command("-infoplaque", 39);
	CHECK(!info_up && !CL_GetButtonBits(NULL), "menu still releases held actions");
	dest = 0;

	/* A, B: taps inside a choked window. */
	tap_in_choke (&in_attack, 1, "attack");
	CHECK (muzzle == 1, "attack: the muzzle fires once for the tap (%d)", muzzle);
	tap_in_choke (&in_jump, 2, "jump");
	CHECK (muzzle == 0, "jump: no muzzle (%d)", muzzle);

	/* C: held into the window, released inside it: goes out released. */
	reset ();
	press (&in_attack, 32);
	tick ();
	can_packet = 0;
	tick ();
	tick ();
	release (&in_attack, 32);
	m = muzzle;
	tick ();
	can_packet = 1;
	tick ();
	tick ();
	CHECK (npk == 3 && (pk_buttons[0] & 1) && !(pk_buttons[1] & 1) && !(pk_buttons[2] & 1),
		"a key released inside the window goes out released (%d %d %d)",
		pk_buttons[0], npk > 1 ? pk_buttons[1] : -1, npk > 2 ? pk_buttons[2] : -1);
	CHECK (muzzle == m, "no muzzle after the release (%d, then %d)", m, muzzle);

	/* D: pressed inside the window, released after it: not sent again. */
	reset ();
	tick ();
	can_packet = 0;
	press (&in_attack, 32);
	tick ();
	tick ();
	can_packet = 1;
	tick ();
	tick ();
	release (&in_attack, 32);
	tick ();
	tick ();
	CHECK (npk == 5 && packets_with (1) == 2 && (pk_buttons[1] & 1) && (pk_buttons[2] & 1),
		"a press inside the window is held while the key is (%d packets, %d with attack)", npk, packets_with (1));
	CHECK (npk == 5 && !(pk_buttons[3] & 1) && !(pk_buttons[4] & 1), "and not sent after the release");

	/* E: unchoked tap between two ticks. */
	reset ();
	tick ();
	press (&in_attack, 32);
	release (&in_attack, 32);
	tick ();
	tick ();
	CHECK (npk == 3 && packets_with (1) == 1 && (pk_buttons[1] & 1), "an unchoked tap goes out once, on its tick");
	CHECK (muzzle == 1, "and fires the muzzle once (%d)", muzzle);

	/* F: overflow refuses the packet: still held. */
	reset ();
	tick ();
	refuse = 1;
	press (&in_jump, 32);
	release (&in_jump, 32);
	tick ();
	refuse = 0;
	tick ();
	tick ();
	CHECK (npk == 3 && packets_with (2) == 1 && (pk_buttons[1] & 2), "a tap in a refused packet goes on the next one, once (%d)", packets_with (2));

	/* G: the reliable part crowds the move out (#652): still held. */
	reset ();
	tick ();
	crowd = 1;
	press (&in_attack, 32);
	release (&in_attack, 32);
	tick ();
	crowd = 0;
	tick ();
	tick ();
	CHECK (npk == 3 && packets_with (1) == 1 && (pk_buttons[1] & 1), "a tap crowded out goes on the next packet, once (%d)", packets_with (1));
	CHECK (ring_with (1, &seq) == 1 && seq == pk_seq[1], "and is recorded once, under the sequence it left with (seq %d)", seq);
	CHECK (muzzle == 1, "and fires the muzzle once (%d)", muzzle);

	/* H: crouch is level only: never held over. */
	reset ();
	tick ();
	can_packet = 0;
	press (&in_crouch, 32);
	tick ();
	release (&in_crouch, 32);
	tick ();
	can_packet = 1;
	tick ();
	CHECK (npk == 2 && packets_with (4) == 0, "crouch released inside the window goes out released (%d)", packets_with (4));

	/* I: sampled while not connected: dropped. */
	reset ();
	hwcl_state = hwcl_connecting;
	press (&in_attack, 32);
	release (&in_attack, 32);
	tick ();
	hwcl_state = hwcl_connected;
	tick ();
	tick ();
	CHECK (packets_with (1) == 0, "a press from before the connection is not sent (%d)", packets_with (1));

	/* J: CL_GetButtonBits is the pre-#659 function plus edges, with or
	 * without the pointer.  Two keys per button so KeyUp's matching runs. */
	for (m = 0; m < 2; m++)
	{
		kbutton_t ra, rj, rc;
		int rmuz = 0;

		memset (&in_attack, 0, sizeof(in_attack));
		memset (&in_jump, 0, sizeof(in_jump));
		memset (&in_crouch, 0, sizeof(in_crouch));
		muzzle = 0;
		for (i = 0; i < 4000; i++)
		{
			kbutton_t *bs[3] = {&in_attack, &in_jump, &in_crouch};
			int r, bits, rb, edges = -1;

			rng = rng * 1103515245u + 12345u;
			r = (int)((rng >> 16) & 15);
			if (r < 12)
			{
				if (r & 1)
					release (bs[r % 3], 30 + (r >> 2 & 1));
				else
					press (bs[r % 3], 30 + (r >> 2 & 1));
				continue;
			}
			ra = in_attack;
			rj = in_jump;
			rc = in_crouch;
			bits = CL_GetButtonBits (m ? &edges : NULL);
			rb = ref_bits (&ra, &rj, &rc, &rmuz);
			CHECK (bits == rb, "step %d: bits %d, pre-#659 %d", i, bits, rb);
			CHECK (ra.state == in_attack.state && rj.state == in_jump.state && rc.state == in_crouch.state,
				"step %d: CL_GetButtonBits leaves the key state as pre-#659", i);
			CHECK (!m || (edges >= 0 && (edges & ~bits) == 0 && (edges & ~3) == 0), "step %d: edges %d not within bits %d", i, edges, bits);
			if (failures)
				break;
		}
		CHECK (muzzle == rmuz, "muzzle calls %d, pre-#659 %d", muzzle, rmuz);
	}

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def usercmd_typedef(src):
    m = re.search(r"^typedef struct\n\{\n\tvec3_t angles;\n.*?^\} hwcl_usercmd_t;", src, re.S | re.M)
    if not m:
        raise ValueError("hwcl_usercmd_t typedef not found in cl_hw.c")
    return m.group(0) + "\n"


def source_checks(s):
    errs = []
    if "\nstatic int hwcl_held_buttons;\n" not in s["clhw"]:
        errs.append("cl_hw.c must declare static int hwcl_held_buttons")
    try:
        for fn in ("HWCL_Disconnect", "HWCL_Changing", "HWCL_ParseServerData"):
            body = function_body(s["clhw"], fn)
            if not re.search(r"HWCL_PredReset \(&hwcl_pred\);\n(?:\t.*\n)*?\thwcl_held_buttons = 0;\n", body):
                errs.append("%s must drop the held presses with the ring" % fn)
        send = function_body(s["clmain"], "CL_SendCmd")
        if send.count("CL_GetButtonBits (") != 1 or "buttons = CL_GetButtonBits (&edges);" not in send:
            errs.append("CL_SendCmd must sample the buttons and their edges exactly once")
        if "HWCL_SendCmd (&cmd, buttons, edges, impulse);" not in send:
            errs.append("CL_SendCmd must hand the edges to HWCL_SendCmd")
        move = function_body(s["clin"], "CL_SendMove")
        if move.count("CL_GetButtonBits (") != 1 or "bits = CL_GetButtonBits (NULL);" not in move:
            errs.append("CL_SendMove (Hexen II) must sample the buttons once, without edges")
    except ValueError as e:
        errs.append(str(e))
    return errs


def run_fixture(cc, s, inc, td):
    """Returns None on pass, else the failure text."""
    try:
        src = (PRELUDE + usercmd_typedef(s["clhw"]) + inc + STUBS
               + function_body(s["clhw"], "HWCL_SendCmd") + HARNESS)
    except ValueError as e:
        return str(e)
    c = Path(td) / "t.c"
    exe = Path(td) / "t"
    c.write_text(src)
    obj = Path(td) / "buttons.o"
    r = subprocess.run(["rustc", "--edition=2021", "--crate-type=lib", "--emit=obj", "-O",
                        "-Cpanic=abort", "-o", obj, "-"], input=RUST_BUTTONS + s["buttons"],
                       capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-variable", "-o", str(exe), str(c), obj, *prediction_lib(td), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return r.stdout[-3000:]
    return None


def check(cc, s, inc, td):
    errs = source_checks(s)
    if errs:
        return "\n".join(errs)
    return run_fixture(cc, s, inc, td)


HOLD = "\thwcl_held_buttons |= edges;\n"
CHOKE = "\tif (!HWNetchan_CanPacket (&hwcl_netchan))\n\t{\n\t\tHWCL_PredChoke (&hwcl_pred);\n\t\treturn;\n\t}\n"
CLEAR = "\t\thwcl_held_impulse = 0;\n\t\thwcl_held_buttons = 0;\n\t}\n"
SENT = "\tcurrent.buttons = buttons | hwcl_held_buttons;\n"
CONNECTED = "\tif (hwcl_state != hwcl_connected || hwcl_protocol == 0)\n\t\treturn;\n"

# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("pre-#659: the sampled buttons go straight into the command", "clhw",
     SENT, "\tcurrent.buttons = buttons;\n", 1),
    ("the level is held, not just the press", "clhw",
     HOLD, "\thwcl_held_buttons |= buttons | edges;\n", 1),
    ("edges carry the level", "buttons",
     "ATTACK.state & PRESS != 0", "ATTACK.state & (DOWN | PRESS) != 0", 1),
    ("jump presses are not reported", "buttons",
     "if JUMP.state & PRESS != 0 { pressed |= 2; }", "", 1),
    ("the press bit is left set until sent (fires the muzzle again)", "buttons",
     "ATTACK.state &= !PRESS;", "", 1),
    ("the muzzle fires for a held-over bit", "clhw",
     SENT, SENT + "\tif (hwcl_held_buttons & 1)\n\t\tCL_Muzzle_Attack ();\n", 1),
    ("the choke drops the held presses", "clhw",
     "\t\tHWCL_PredChoke (&hwcl_pred);\n\t\treturn;\n",
     "\t\tHWCL_PredChoke (&hwcl_pred);\n\t\thwcl_held_buttons = 0;\n\t\treturn;\n", 1),
    ("cleared even when the move did not go out", "clhw",
     "\telse\n\t\tHWCL_PredChoke (&hwcl_pred);\n\n",
     "\telse\n\t{\n\t\tHWCL_PredChoke (&hwcl_pred);\n\t\thwcl_held_buttons = 0;\n\t}\n\n", 1),
    ("never cleared after a send", "clhw",
     CLEAR, "\t\thwcl_held_impulse = 0;\n\t}\n", 1),
    ("held while not connected", "clhw",
     CONNECTED + "\t/* CL_GetImpulse", HOLD + CONNECTED + "\t/* CL_GetImpulse", 1),
    ("HWCL_Disconnect keeps the held presses", "clhw",
     "\thwcl_held_buttons = 0;\n\thwcl_local_movetype", "\thwcl_local_movetype", 1),
    ("HWCL_Changing keeps the held presses", "clhw",
     "\thwcl_held_buttons = 0;\n\tcls.state = ca_connected;", "\tcls.state = ca_connected;", 1),
    ("HWCL_ParseServerData keeps the held presses", "clhw",
     "\thwcl_held_buttons = 0;\n\thwcl_model_count = 1;", "\thwcl_model_count = 1;", 1),
    ("CL_SendCmd drops the edges", "clmain",
     "\t\tHWCL_SendCmd (&cmd, buttons, edges, impulse);", "\t\tHWCL_SendCmd (&cmd, buttons, 0, impulse);", 1),
    ("CL_SendMove asks for edges it never uses", "clin",
     "\tbits = CL_GetButtonBits (NULL);\n", "\tbits = CL_GetButtonBits (&i);\n", 1),
]

CONTROLS = [
    ("a comment in HWCL_SendCmd", "clhw", CHOKE, "\t/* control */\n" + CHOKE, 1),
]


def apply(srcs, which, old, new, count):
    s = srcs[which]
    if s.count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d" % (old[:60], s.count(old), count))
    out = dict(srcs)
    out[which] = s.replace(old, new)
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--no-mutants", action="store_true", help="run only the regression cases")
    args = parser.parse_args()
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    srcs = {"clhw": CLHW.read_text(), "clin": CLIN.read_text(), "clmain": CLMAIN.read_text()}
    srcs["buttons"] = BUTTONS.read_text()
    inc = INC.read_text()
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, inc, td)
        if err:
            sys.exit("FAIL: HexenWorld tap hold (#659):\n" + err)
        if args.no_mutants:
            return
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            err = check(cc, m, inc, td)
            # A mutant that no longer compiles proves nothing about the checks.
            if err is None or err.startswith("does not build"):
                blind.append(name + ("" if err is None else " (does not build)"))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            err = check(cc, m, inc, td)
            if err:
                sys.exit("FAIL: control %s fails:\n%s" % (name, err))
    print("PASS HexenWorld holds an attack or jump press until a packet carries it (#659): %d mutants caught, %d controls pass"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
