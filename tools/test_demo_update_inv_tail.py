#!/usr/bin/env python3
"""A protocol-21 demo reads svc_update_inv the way it was written (#579).

On protocol 21 (and 100) the server ends every svc_update_inv with the
extended-inventory pages: at least one test byte, 0x00 when nothing changed.
The demo recorder writes net_message verbatim, so a demo recorded from such a
server has that byte.  The client skipped the pages whenever
cls.demoplayback was set, so playback of every demo it recorded on Storm over
Thyrion (the mod that auto-selects protocol 21) stopped one byte short at the
first svc_update_inv and read the tail byte as a command:

    Illegible server message: 0 (0x00) at offset 1825
      previous message: svc_update_inv (49) at offset 1724, 101 bytes

The skip was there for SoT's own menu.dem / t9.dem, which are labelled
protocol 21 but come from a pre-release 1.14 server: no gametype byte in the
serverinfo, no svc_mod_name/svc_skybox, and no extended-inventory tail.
Reading the tail in those gives "Bad server message".  So whether the tail is
there is a property of the stream, and CL_ParseServerInfo already detects
the pre-release layout (old_format); the flag it sets now decides.

This compiles the real code out of engine/hexen2/cl_parse.c -- the serverinfo
gametype guard and the whole `case svc_update_inv:` -- against stubs and feeds
it the bytes of both kinds of demo, cut from real recordings: a courtyard demo
recorded by this engine (102-byte svc_update_inv) and SoT's menu.dem
(101 bytes).  Each must leave the read cursor exactly on the next command,
during playback and live alike.

It also feeds svc_update_inv messages that end inside the page block.  Past
the end MSG_ReadByte returns -1, which has the page continue bit, so a page
loop that ignores msg_badread never stops and a truncated demo hung the
client.  The case must stop by itself with msg_badread set, so the parser
raises "Bad server message".  And a message with more continue bits than
there are pages must stay inside cl.ex_inventory.
"""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CL_PARSE = ROOT / "engine/hexen2/cl_parse.c"
QUAKEDEF = ROOT / "engine/hexen2/quakedef.h"
errors = []

src = CL_PARSE.read_text()


def cut(text, start, end):
    try:
        a = text.index(start)
        b = text.index(end, a)
    except ValueError:
        raise SystemExit(f"FAIL: cl_parse.c no longer has {start!r} ... {end!r}")
    return text[a:b]


# Take the body of CL_ParseServerInfo's gametype block, stopping at its
# outer brace rather than the unrelated title printing that follows it.
gametype = cut(src, "int peek_byte = MSG_ReadByte ();", "\n\t}\n")
# The svc_update_inv case, up to the next case label.
update_inv = cut(src, "\t\tcase svc_update_inv:", "\t\tcase svc_mod_name:")

flag = re.search(r"^static qboolean\s+(cl_\w+);", src, re.M)
if not flag or flag.group(1) not in gametype or flag.group(1) not in update_inv:
    errors.append("the extended-inventory read must be keyed on a file-scope flag that "
                  "CL_ParseServerInfo's gametype guard sets")
if re.search(r"demoplayback", re.sub(r"/\*.*?\*/|//[^\n]*", " ", update_inv, flags=re.S)):
    errors.append("svc_update_inv must not depend on cls.demoplayback: a demo holds "
                  "exactly the bytes the live game parsed")

defines = "\n".join(
    m.group(0) for m in re.finditer(r"^#define\s+MAX_INVENTORY_EX(?:_PAGES)?\s+\d+", QUAKEDEF.read_text(), re.M))
inventory = CL_PARSE.with_name("cl_inventory.h").read_text()
fields = sorted((set(re.findall(r"cl\.v\.(\w+)", update_inv + inventory)) - {"member"}) |
                set(re.findall(r"READ_COUNT \(SC1_\w+, (\w+),", inventory)))

HARNESS = r"""
#include <stdio.h>
#include <string.h>
typedef unsigned char byte;
typedef float vec3_t[3];
typedef int qboolean;
#define false 0
#define true 1
#include "protocol.h"
@DEFINES@
#define q_snprintf snprintf
static size_t q_strlcpy (char *d, const char *s, size_t n)
{
	size_t l = strlen (s);
	if (n) { size_t c = l < n - 1 ? l : n - 1; memcpy (d, s, c); d[c] = 0; }
	return l;
}
#define __thisfunc__ __func__

typedef struct ex_inventory_page_s {
	int id, item_id[32], item_cnt[32];
	struct ex_inventory_page_s *next;
} ex_inventory_page_t;
typedef struct { byte *data; int cursize; } sizebuf_t;

static struct { @FIELDS@ } clv_shape;
static struct {
	struct { @FIELDS@ } v;
	char levelname[40];
	int gametype;
	unsigned int info_mask, info_mask2;
	char puzzle_pieces[8][10];
	ex_inventory_page_t ex_inventory[MAX_INVENTORY_EX_PAGES];
	int next_page_id;
} cl;
static struct { qboolean demoplayback; } cls;
static int cl_protocol, sv_kingofhill, msg_readcount;
static qboolean msg_badread;
static int overreads;
static byte netbuf[4096];
static sizebuf_t net_message = { netbuf, 0 };
static qboolean @FLAG@;

static int MSG_ReadByte (void)
{
	if (msg_readcount + 1 > net_message.cursize)
	{
		/* The page loop continues on (test & 16), and -1 has that bit:
		 * read past the end, it never stops.  0 ends it, so the case
		 * still gets reported (msg_badread is the failure). */
		msg_badread = true;
		return (++overreads > 64) ? 0 : -1;
	}
	return net_message.data[msg_readcount++];
}
static int MSG_ReadShort (void)
{
	int c;
	if (msg_readcount + 2 > net_message.cursize) { msg_badread = true; return -1; }
	c = (short)(net_message.data[msg_readcount] | (net_message.data[msg_readcount + 1] << 8));
	msg_readcount += 2;
	return c;
}
static int MSG_ReadLong (void)
{
	int c;
	if (msg_readcount + 4 > net_message.cursize) { msg_badread = true; return -1; }
	memcpy (&c, net_message.data + msg_readcount, 4);
	msg_readcount += 4;
	return c;
}
static float MSG_ReadFloat (void)
{
	int c = MSG_ReadLong ();
	float f;
	memcpy (&f, &c, 4);
	return f;
}
static const char *MSG_ReadString (void)
{
	static char s[2048];
	int l = 0, c;
	do {
		c = MSG_ReadByte ();
		if (c == -1 || c == 0) break;
		s[l++] = c;
	} while (l < (int)sizeof (s) - 1);
	s[l] = 0;
	return s;
}
static void INV_UpdateExItem (ex_inventory_page_t *p, int a, int b, qboolean c) { (void)p; (void)a; (void)b; (void)c; }
#include "cl_inventory.h"
static void Sbar_Changed (void) {}
static void SB_InvChanged (void) {}

static void parse_serverinfo_tail (void)
{
	const char *str;
	int i;
	(void)str; (void)i;
@GAMETYPE@
}

static void parse_update_inv (void)
{
	int sc1, sc2, sc3 = 0, test, i, j;
	(void)j;
	switch (svc_update_inv)
	{
@UPDATE_INV@
	}
}

static void load (const byte *b, int n)
{
	memcpy (netbuf, b, n);
	net_message.cursize = n;
	msg_readcount = 0;
	msg_badread = false;
	overreads = 0;
}

static int bad;
#define CHECK(c, msg) do { if (!(c)) { printf ("FAIL %s%s\n", msg, msg_badread ? " (read past the end)" : ""); bad++; } } while (0)

/* What follows maxclients in each serverinfo, cut from the demos. */
static const byte si_conforming[] = "\x00" "Courtyard\x00" "maps/courtyard.bsp\x00";
static const byte si_prerelease[] = "ros\x00\x00\x00" "maps/keep_demo.bsp\x00";

/* The first svc_update_inv of each demo, followed by the command that comes
 * next in both (svc_signonnum 3).  pf_courtyard.dem, recorded by this engine
 * on protocol 21: block 3, offset 1724, 102 bytes.  sot/menu.dem: block 2,
 * offset 1669, 101 bytes.  Same fields; the courtyard one ends in the 0x00
 * page byte. */
static const char *inv_conforming =
	"31ffffffffffffffffff6400010a0a120d00000000000000000000000000000000000000"
	"000000000000000000000003006666663f00000000000000000000000000000000000000"
	"0000000000000000000000000000640028000000410000000000000000001903";
static const char *inv_prerelease =
	"31ffffffffffffffffff640001120d0a0c00000000000000000000000000000000000000"
	"000000000000000000000003003333333f00000000000000000000000000000000000000"
	"00000000000000000000000000006400640000004100000000000000001903";

static int unhex (const char *h, byte *out)
{
	int n = 0;
	for (; h[0] && h[1]; h += 2) { unsigned v; sscanf (h, "%2x", &v); out[n++] = (byte)v; }
	return n;
}

static void run (const char *name, const byte *si, int si_len, const char *inv_hex,
		 int inv_len, qboolean playback, const char *level)
{
	byte b[512];
	int n;
	char what[160];

	memset (&cl, 0, sizeof (cl));
	cl_protocol = PROTOCOL_UH2_114;
	cls.demoplayback = playback;
	@FLAG@ = !@FLAG@;	/* stale from the last map: the serverinfo must set it */

	load (si, si_len);
	parse_serverinfo_tail ();
	snprintf (what, sizeof (what), "%s%s: levelname '%s'", name, playback ? " demo" : " live", cl.levelname);
	CHECK (!strcmp (cl.levelname, level), what);

	n = unhex (inv_hex, b);
	CHECK (n == inv_len + 2, "fixture length");
	load (b, n);
	MSG_ReadByte ();			/* the svc byte, as CL_ParseServerMessage reads it */
	parse_update_inv ();
	snprintf (what, sizeof (what), "%s%s: svc_update_inv read %d of %d bytes, next byte 0x%02x (want svc_signonnum)",
		  name, playback ? " demo" : " live", msg_readcount, inv_len, msg_readcount < n ? b[msg_readcount] : 0xff);
	CHECK (!msg_badread && msg_readcount == inv_len && b[msg_readcount] == svc_signonnum, what);
	if (!msg_badread && msg_readcount == inv_len && b[msg_readcount] == svc_signonnum)
		printf ("ok   %s\n", what);
}

/* A message that ends inside the page block (a truncated demo, a cut packet).
 * MSG_ReadByte returns -1 past the end and -1 has the continue bit (16), so a
 * page loop that does not look at msg_badread never stops: the real
 * MSG_ReadByte has no cap, the client spins.  The case must stop by itself
 * (well under the stub's 64-read cap) and leave msg_badread set, which is what
 * CL_ParseServerMessage turns into "Bad server message". */
static void run_truncated (const char *name, const char *hex)
{
	byte b[512];
	int n;
	char what[200];

	memset (&cl, 0, sizeof (cl));
	cl_protocol = PROTOCOL_UH2_114;
	load (si_conforming, sizeof (si_conforming) - 1);
	parse_serverinfo_tail ();

	n = unhex (hex, b);
	load (b, n);
	MSG_ReadByte ();
	parse_update_inv ();
	snprintf (what, sizeof (what), "truncated, %s: %d reads past the end (%s), msg_badread %s",
		  name, overreads, overreads > 64 ? "hit the harness cap: would hang" : "stopped by itself",
		  msg_badread ? "set" : "NOT set");
	CHECK (msg_badread && overreads <= 64, what);
	if (msg_badread && overreads <= 64)
		printf ("ok   %s\n", what);
}

/* More continue bits than there are pages: the walk over cl.ex_inventory
 * must stay inside it and still read every byte. */
static void run_many_pages (void)
{
	byte b[512];
	int n = 0, k, inside = 1;
	char what[200];

	memset (&cl, 0, sizeof (cl));
	cl_protocol = PROTOCOL_UH2_114;
	load (si_conforming, sizeof (si_conforming) - 1);
	parse_serverinfo_tail ();

	b[n++] = svc_update_inv;
	b[n++] = 0;				/* no sc1/sc2 */
	for (k = 0; k < 3 * MAX_INVENTORY_EX_PAGES; k++)
	{
		b[n++] = 0x11;			/* sc3 low byte follows, continue */
		b[n++] = 0x01;			/* item 0 */
		b[n++] = 5;			/* count 5 */
	}
	b[n++] = 0x00;				/* last page */
	b[n++] = svc_signonnum;
	load (b, n);
	MSG_ReadByte ();
	parse_update_inv ();

	for (k = 0; k < MAX_INVENTORY_EX_PAGES; k++)
	{
		ex_inventory_page_t *nx = cl.ex_inventory[k].next;
		if (nx && (nx <= &cl.ex_inventory[k] || nx >= cl.ex_inventory + MAX_INVENTORY_EX_PAGES))
			inside = 0;
		if (cl.ex_inventory[k].item_cnt[0] != 5)
			inside = 0;
	}
	snprintf (what, sizeof (what), "%d pages sent into %d slots: read %d of %d bytes, pages %s, next_page_id %d",
		  3 * MAX_INVENTORY_EX_PAGES + 1, MAX_INVENTORY_EX_PAGES, msg_readcount, n - 1,
		  inside ? "stay inside cl.ex_inventory" : "LEAVE cl.ex_inventory", cl.next_page_id);
	CHECK (!msg_badread && msg_readcount == n - 1 && b[msg_readcount] == svc_signonnum
	       && inside && cl.next_page_id == MAX_INVENTORY_EX_PAGES, what);
	if (!msg_badread && msg_readcount == n - 1 && inside && cl.next_page_id == MAX_INVENTORY_EX_PAGES)
		printf ("ok   %s\n", what);
}

int main (void)
{
	int p;
	(void)clv_shape;
	for (p = 0; p < 2; p++)
	{
		run ("courtyard (protocol 21, this engine)", si_conforming, sizeof (si_conforming) - 1,
		     inv_conforming, 102, p, "Courtyard");
		run ("sot menu.dem (pre-release 1.14)", si_prerelease, sizeof (si_prerelease) - 1,
		     inv_prerelease, 101, p, "ros");
	}
	/* svc_update_inv, no sc1/sc2, then the pages */
	run_truncated ("ends right after a continue page byte", "310010");
	run_truncated ("ends before the page's sc3 byte", "310011");
	run_truncated ("ends inside the page's item bytes", "3100110307");
	run_truncated ("ends before the first page byte", "3100");
	run_truncated ("courtyard demo block cut at its last byte",
		"31ffffffffffffffffff6400010a0a120d00000000000000000000000000000000000000"
		"000000000000000000000003006666663f00000000000000000000000000000000000000"
		"0000000000000000000000000000640028000000410000000000000000");
	run_many_pages ();
	return bad != 0;
}
"""

# Still run the bytes through whatever the code is, so a regression shows what
# it does to a demo and not only which line moved.
flag_name = flag.group(1) if flag else "cl_unused_flag"
if True:
    code = (HARNESS.replace("@DEFINES@", defines)
            .replace("@FIELDS@", " ".join(f"float {f};" for f in fields))
            .replace("@FLAG@", flag_name)
            .replace("@GAMETYPE@", gametype)
            .replace("@UPDATE_INV@", update_inv))
    with tempfile.TemporaryDirectory() as tmp:
        c, exe = Path(tmp) / "t.c", Path(tmp) / "t"
        c.write_text(code)
        r = subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-Wall", "-Wno-unused",
                            "-I", str(ROOT / "engine/hexen2"), "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            errors.append("cl_parse.c's serverinfo/svc_update_inv code did not compile standalone:\n"
                          + r.stderr[-2500:])
        else:
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            sys.stdout.write(r.stdout)
            if r.returncode:
                errors.append("svc_update_inv does not read what the stream holds")

if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS protocol-21 demos read svc_update_inv as written, pre-release ones too (#579); "
      "a truncated page block stops on msg_badread instead of spinning")
