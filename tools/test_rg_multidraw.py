#!/usr/bin/env python3
"""RG_MultiDrawIndexed records a multi-draw as one draw and its runs (#340 P6h).

glMultiDrawElements draws every run with one state. The second non-empty
run starts a group including the first command; later runs append in order.
A run may join only while its draw is still the segment's last and the list
has room; otherwise it is recorded whole. Each run is checked against the
element buffer as RG_DrawIndexed checks its one.

The function is lifted from rg_frame.c and run against a fake RGF_DrawIndexed
that records into an array, can end a segment, or drop a draw, with
RGF_MAX_RUNS shrunk so the full-list fallback is reachable.  Cases: runs join
their draw in order; an empty run draws nothing; a run past the element
buffer is noted and dropped while the rest join; a dropped first draw leaves
the next run to be recorded whole; a misaligned offset is recorded whole
(where RG_DrawIndexed notes it); a full list falls back to whole draws; a
segment that ends while a run is recorded whole starts a new draw for the
runs after it.
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FRAME = ROOT / "engine/h2shared/rg_frame.c"

PRELUDE = r'''
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef int qboolean;
typedef uint32_t Uint32;
typedef uint64_t Uint64;
typedef int GLsizei;
typedef unsigned int GLenum;
#define GL_TRIANGLES 4
#define GL_UNSIGNED_INT 0x1405
#define GL_UNSIGNED_SHORT 0x1403

typedef struct { Uint32 first_index, count, run0, nruns; int id; } rgdraw_t;
typedef struct { Uint32 first, count; } rgrun_t;
#define RGF_MAX_RUNS 6
static rgrun_t rgf_runs[RGF_MAX_RUNS];
static int rgf_numruns, rgf_frame_runs;
static unsigned int rgf_segment = 1;
static int rgf_numdraws;
static unsigned long rgf_dropped;
static int notes;
static void RG_NoteUnhandled (const char *what) { (void) what; notes++; }

/* the fake: records whole draws; ib of 1000 indices; can drop or end a segment */
static rgdraw_t draws[64];
static rgdraw_t *rgf_draws = draws;
static int drop_next, end_segment_at, whole;
static rgdraw_t *RGF_DrawIndexed (GLenum mode, GLsizei count, GLenum type, const void *indices,
				  GLsizei instances, Uint32 *ib_count, Uint32 *index_size,
				  const unsigned int *stream)
{
	Uint32	isz = (type == GL_UNSIGNED_INT) ? 4 : 2;
	rgdraw_t *d;

	(void) mode; (void) instances;
	assert(!stream);
	whole++;
	if (end_segment_at && whole == end_segment_at)
	{
		end_segment_at = 0;
		rgf_segment++;
		rgf_numdraws = 0;
		rgf_numruns = 0;
	}
	if (drop_next || (uintptr_t) indices % isz)
	{
		drop_next = 0;
		if ((uintptr_t) indices % isz)
			notes++;
		return NULL;
	}
	d = &draws[rgf_numdraws++];
	memset (d, 0, sizeof(*d));
	d->first_index = (Uint32)((uintptr_t) indices / isz);
	d->count = (Uint32) count;
	d->id = whole;
	*ib_count = 1000;
	*index_size = isz;
	return d;
}
'''

HARNESS = r'''
static int failures;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL line %d: %s\n", __LINE__, what); failures++; } } while (0)
#define OFS(i) ((const void *)(uintptr_t)((i) * 4))

static void reset (void)
{
	rgf_numdraws = rgf_numruns = rgf_frame_runs = whole = notes = 0;
	rgf_dropped = 0;
	drop_next = end_segment_at = 0;
}

int main (void)
{
	{
		GLsizei c[3] = { 6, 9, 3 };
		const void *o[3] = { OFS (0), OFS (30), OFS (90) };
		reset ();
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 3);
		CHECK (whole == 1 && rgf_numdraws == 1, "three runs: one draw recorded");
		CHECK (draws[0].first_index == 0 && draws[0].count == 6, "the draw is the first run");
		CHECK (draws[0].nruns == 3 && draws[0].run0 == 0, "one group includes the first draw");
		CHECK (rgf_runs[0].first == 0 && rgf_runs[0].count == 6 && rgf_runs[1].first == 30 &&
		       rgf_runs[1].count == 9 && rgf_runs[2].first == 90 && rgf_runs[2].count == 3,
		       "in order, first index and count each");
		CHECK (rgf_frame_runs == 2, "counted");
	}
	{
		GLsizei c[4] = { 0, 6, -1, 3 };
		const void *o[4] = { OFS (0), OFS (12), OFS (24), OFS (36) };
		reset ();
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 4);
		CHECK (whole == 1 && draws[0].first_index == 12 && draws[0].nruns == 2 && rgf_runs[1].first == 36,
		       "empty runs draw nothing, and the first non-empty one is the draw");
	}
	{
		GLsizei c[3] = { 6, 50, 3 };
		const void *o[3] = { OFS (0), OFS (990), OFS (100) };
		reset ();
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 3);
		CHECK (notes == 1 && rgf_dropped == 1, "a run past the element buffer is noted and dropped");
		CHECK (draws[0].nruns == 2 && rgf_runs[1].first == 100, "and the rest still join");
	}
	{
		GLsizei c[3] = { 6, 6, 6 };
		const void *o[3] = { OFS (0), OFS (10), OFS (20) };
		reset ();
		drop_next = 1;
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 3);
		CHECK (whole == 2 && rgf_numdraws == 1 && draws[0].first_index == 10 && draws[0].nruns == 2,
		       "a dropped first draw: the next run is recorded whole, the third joins it");
	}
	{
		/* a fallback that ends a segment and then records nothing: the old
		 * draw is gone with its segment, so the next run is recorded whole */
		GLsizei c[3] = { 6, 6, 6 };
		const void *o[3] = { OFS (0), (const void *)(uintptr_t) 42, OFS (20) };
		reset ();
		end_segment_at = 2;	/* the misaligned run's fallback */
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 3);
		CHECK (whole == 3 && rgf_numdraws == 1 && draws[0].first_index == 20 && draws[0].nruns == 0,
		       "the first draw went with its segment: the third run is recorded whole, not joined to it");
	}
	{
		GLsizei c[3] = { 6, 6, 6 };
		const void *o[3] = { OFS (0), (const void *)(uintptr_t) 42, OFS (20) };
		reset ();
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 3);
		CHECK (whole == 2 && notes == 1, "a misaligned run is recorded whole, where RG_DrawIndexed notes it");
		CHECK (rgf_numdraws == 1 && draws[0].nruns == 2 && rgf_runs[1].first == 20,
		       "and, recording nothing, leaves the first draw for the runs after it");
	}
	{
		GLsizei c[10];
		const void *o[10];
		int i;
		for (i = 0; i < 10; i++)
		{
			c[i] = 3;
			o[i] = OFS (i * 10);
		}
		reset ();
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 10);
		CHECK (draws[0].nruns == RGF_MAX_RUNS && rgf_numruns == RGF_MAX_RUNS,
		       "the list fills: the first draw takes as many runs as it holds");
		CHECK (whole == 1 + (10 - RGF_MAX_RUNS), "then each run is recorded whole");
		reset ();
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 5);
		RG_MultiDrawIndexed (GL_TRIANGLES, c + 5, GL_UNSIGNED_INT, o + 5, 2);
		CHECK (whole == 3 && rgf_numruns == 5 && !draws[1].nruns && draws[2].first_index == 60,
		       "one remaining slot cannot start a two-command group");
	}
	{
		GLsizei c[4] = { 6, 6, 6, 6 };
		const void *o[4] = { OFS (0), OFS (10), OFS (20), OFS (30) };
		/* the second whole record ends a segment: rgf_numdraws and the run
		 * list reset under it, so the runs after join the new draw */
		reset ();
		RG_MultiDrawIndexed (GL_TRIANGLES, c, GL_UNSIGNED_INT, o, 1);
		end_segment_at = 2;	/* the second call's first record */
		RG_MultiDrawIndexed (GL_TRIANGLES, c + 1, GL_UNSIGNED_INT, o + 1, 3);
		CHECK (rgf_numdraws == 1 && draws[0].first_index == 10 && draws[0].nruns == 3 && draws[0].run0 == 0,
		       "a segment ended while recording: the new draw takes the runs after it, from the list's start");
	}
	if (failures)
		return 1;
	puts ("ok");
	return 0;
}
'''


def function(text, head_rx, what):
    m = re.search(head_rx, text, flags=re.M)
    if not m:
        raise AssertionError("cannot find " + what)
    brace = text.index("{", m.end())
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[m.start():end]


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    try:
        frame = FRAME.read_text()
        fn = function(frame, r"^static qboolean RGF_AppendRun \(", "RGF_AppendRun") + "\n"
        fn += function(frame, r"^void RG_MultiDrawIndexed \(", "RG_MultiDrawIndexed")
    except AssertionError as e:
        sys.exit("FAIL: cannot lift RG_MultiDrawIndexed: %s" % e)
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "h.c"
        c.write_text(PRELUDE + fn + HARNESS)
        exe = Path(td) / "h"
        r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: RG_MultiDrawIndexed does not build against the harness:\n" + r.stderr[-3000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or "ok" not in r.stdout:
            sys.exit("FAIL: RG_MultiDrawIndexed records a multi-draw wrongly:\n" + r.stdout[-3000:])
    print("PASS RG_MultiDrawIndexed records a multi-draw as one draw and its runs: runs join in order, empty "
          "ones draw nothing, one past the buffer is dropped, a dropped or misaligned run is recorded whole, a "
          "full list and an ended segment fall back to new draws (#340 P6h)")


if __name__ == "__main__":
    main()
