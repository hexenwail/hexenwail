/* diff_harness.c -- bit-for-bit C vs Rust differential oracle for gl_matrix.
 *
 * Compiles engine/h2shared/gl_matrix.c under C_* renamed symbols and links
 * directly against engine_rs (--features gl_matrix), running both side by side
 * across deterministic edge cases, 5,000 randomized transform steps, aliasing
 * tests, and forked Sys_Error overflow/underflow verification.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "gl_matrix.h"

/* Globals shared with the linked Rust gl_matrix module. */
int gl_clipcontrol_able = 0;

static int fatal_pipe_fd = -1;

void Sys_Error (const char *fmt, ...)
{
	char buf[256];
	va_list ap;
	int n;

	va_start (ap, fmt);
	n = vsnprintf (buf, sizeof(buf), fmt, ap);
	va_end (ap);
	if (fatal_pipe_fd >= 0)
	{
		size_t len = (n < 0) ? 0 : (size_t)n;
		if (len >= sizeof(buf))
			len = sizeof(buf) - 1;
		(void)!write (fatal_pipe_fd, buf, len);
		_exit (73);
	}
	fprintf (stderr, "unexpected Rust Sys_Error: %s\n", buf);
	_exit (99);
}

/* Compile the C reference oracle under C_* names in the same translation unit. */
static int c_gl_clipcontrol_able = 0;

static void C_Sys_Error (const char *fmt, ...)
{
	char buf[256];
	va_list ap;
	int n;

	va_start (ap, fmt);
	n = vsnprintf (buf, sizeof(buf), fmt, ap);
	va_end (ap);
	if (fatal_pipe_fd >= 0)
	{
		size_t len = (n < 0) ? 0 : (size_t)n;
		if (len >= sizeof(buf))
			len = sizeof(buf) - 1;
		(void)!write (fatal_pipe_fd, buf, len);
		_exit (73);
	}
	fprintf (stderr, "unexpected C Sys_Error: %s\n", buf);
	_exit (98);
}

#define __QUAKEDEFS_H
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define gl_clipcontrol_able	c_gl_clipcontrol_able
#define Sys_Error		C_Sys_Error
#define GL_MatrixMode		C_GL_MatrixMode
#define GL_LoadIdentity		C_GL_LoadIdentity
#define GL_PushMatrix		C_GL_PushMatrix
#define GL_PopMatrix		C_GL_PopMatrix
#define GL_Translatef		C_GL_Translatef
#define GL_Rotatef		C_GL_Rotatef
#define GL_Scalef		C_GL_Scalef
#define GL_Ortho		C_GL_Ortho
#define GL_Frustum		C_GL_Frustum
#define GL_LoadMatrixf		C_GL_LoadMatrixf
#define GL_GetModelview		C_GL_GetModelview
#define GL_GetProjection	C_GL_GetProjection
#define GL_GetMVP		C_GL_GetMVP
#define Mat4_Identity		C_Mat4_Identity
#define Mat4_Multiply		C_Mat4_Multiply
#define Mat4_Copy		C_Mat4_Copy
#define Mat4_ApplyTranslation	C_Mat4_ApplyTranslation
#define Mat4_ApplyScale		C_Mat4_ApplyScale
#define Mat4_Transpose4x3	C_Mat4_Transpose4x3

#include "../../../h2shared/gl_matrix.c"

#undef gl_clipcontrol_able
#undef Sys_Error
#undef GL_MatrixMode
#undef GL_LoadIdentity
#undef GL_PushMatrix
#undef GL_PopMatrix
#undef GL_Translatef
#undef GL_Rotatef
#undef GL_Scalef
#undef GL_Ortho
#undef GL_Frustum
#undef GL_LoadMatrixf
#undef GL_GetModelview
#undef GL_GetProjection
#undef GL_GetMVP
#undef Mat4_Identity
#undef Mat4_Multiply
#undef Mat4_Copy
#undef Mat4_ApplyTranslation
#undef Mat4_ApplyScale
#undef Mat4_Transpose4x3

static uint32_t rng_state = 0x12345678u;

static uint32_t next_u32 (void)
{
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x;
	return x;
}

static float next_f32 (float lo, float hi)
{
	double t = (double)next_u32 () / 4294967295.0;
	return (float)(lo + t * (hi - lo));
}

static double next_f64 (double lo, double hi)
{
	double t = (double)next_u32 () / 4294967295.0;
	return lo + t * (hi - lo);
}

static void assert_bits_eq (const char *label, const float *c_buf, const float *r_buf, size_t count)
{
	size_t i;

	for (i = 0; i < count; i++)
	{
		uint32_t cb, rb;
		memcpy (&cb, &c_buf[i], sizeof(cb));
		memcpy (&rb, &r_buf[i], sizeof(rb));
		if (cb != rb)
		{
			fprintf (stderr,
				"FAIL %s[%zu]: C=%.9g (0x%08x) != Rust=%.9g (0x%08x)\n",
				label, i, c_buf[i], cb, r_buf[i], rb);
			exit (1);
		}
	}
}

static void check_stacks_eq (const char *ctx)
{
	float c_mv[16], r_mv[16];
	float c_pr[16], r_pr[16];
	float c_mvp[16], r_mvp[16];

	C_GL_GetModelview (c_mv);
	GL_GetModelview (r_mv);
	assert_bits_eq (ctx, c_mv, r_mv, 16);

	C_GL_GetProjection (c_pr);
	GL_GetProjection (r_pr);
	assert_bits_eq (ctx, c_pr, r_pr, 16);

	C_GL_GetMVP (c_mvp);
	GL_GetMVP (r_mvp);
	assert_bits_eq (ctx, c_mvp, r_mvp, 16);
}

static void set_clipcontrol (int v)
{
	c_gl_clipcontrol_able = v;
	gl_clipcontrol_able = v;
}

static void both_mode (int mode)
{
	C_GL_MatrixMode (mode);
	GL_MatrixMode (mode);
}

static void both_identity (void)
{
	C_GL_LoadIdentity ();
	GL_LoadIdentity ();
}

static void both_push (void)
{
	C_GL_PushMatrix ();
	GL_PushMatrix ();
}

static void both_pop (void)
{
	C_GL_PopMatrix ();
	GL_PopMatrix ();
}

static void both_load (const float *m)
{
	C_GL_LoadMatrixf (m);
	GL_LoadMatrixf (m);
}

static void both_translate (float x, float y, float z)
{
	C_GL_Translatef (x, y, z);
	GL_Translatef (x, y, z);
}

static void both_rotate (float angle, float x, float y, float z)
{
	C_GL_Rotatef (angle, x, y, z);
	GL_Rotatef (angle, x, y, z);
}

static void both_scale (float x, float y, float z)
{
	C_GL_Scalef (x, y, z);
	GL_Scalef (x, y, z);
}

static void both_ortho (double l, double r, double b, double t, double n, double f)
{
	C_GL_Ortho (l, r, b, t, n, f);
	GL_Ortho (l, r, b, t, n, f);
}

static void both_frustum (double l, double r, double b, double t, double n, double f)
{
	C_GL_Frustum (l, r, b, t, n, f);
	GL_Frustum (l, r, b, t, n, f);
}

static void run_fatal_case (const char *name, void (*fn)(void), const char *expected)
{
	int fds[2];
	pid_t pid;
	char msg[256];
	ssize_t n;
	int status = 0;

	if (pipe (fds) != 0)
	{
		perror ("pipe");
		exit (2);
	}
	fflush (NULL);
	pid = fork ();
	if (pid < 0)
	{
		perror ("fork");
		exit (2);
	}
	if (pid == 0)
	{
		close (fds[0]);
		fatal_pipe_fd = fds[1];
		fn ();
		_exit (0);
	}
	close (fds[1]);
	memset (msg, 0, sizeof(msg));
	n = read (fds[0], msg, sizeof(msg) - 1);
	close (fds[0]);
	if (waitpid (pid, &status, 0) < 0)
	{
		perror ("waitpid");
		exit (2);
	}
	if (!WIFEXITED (status) || WEXITSTATUS (status) != 73)
	{
		fprintf (stderr, "FAIL fatal %s: status=%d (expected exit 73), msg='%s'\n",
			name, status, msg);
		exit (1);
	}
	if (n <= 0 || strcmp (msg, expected) != 0)
	{
		fprintf (stderr, "FAIL fatal %s: got '%s', expected '%s'\n",
			name, msg, expected);
		exit (1);
	}
}

static void fatal_c_mv_underflow (void)
{
	C_GL_MatrixMode (GL_MAT_MODELVIEW);
	C_GL_PopMatrix ();
}
static void fatal_r_mv_underflow (void)
{
	GL_MatrixMode (GL_MAT_MODELVIEW);
	GL_PopMatrix ();
}
static void fatal_c_proj_underflow (void)
{
	C_GL_MatrixMode (GL_MAT_PROJECTION);
	C_GL_PopMatrix ();
}
static void fatal_r_proj_underflow (void)
{
	GL_MatrixMode (GL_MAT_PROJECTION);
	GL_PopMatrix ();
}
static void fatal_c_mv_overflow (void)
{
	int i;
	C_GL_MatrixMode (GL_MAT_MODELVIEW);
	for (i = 0; i < 8; i++)
		C_GL_PushMatrix ();
}
static void fatal_r_mv_overflow (void)
{
	int i;
	GL_MatrixMode (GL_MAT_MODELVIEW);
	for (i = 0; i < 8; i++)
		GL_PushMatrix ();
}
static void fatal_c_proj_overflow (void)
{
	int i;
	C_GL_MatrixMode (GL_MAT_PROJECTION);
	for (i = 0; i < 8; i++)
		C_GL_PushMatrix ();
}
static void fatal_r_proj_overflow (void)
{
	int i;
	GL_MatrixMode (GL_MAT_PROJECTION);
	for (i = 0; i < 8; i++)
		GL_PushMatrix ();
}

static void test_mat4_utilities (void)
{
	float a[16], b[16], c_out[16], r_out[16];
	float c_a[16], r_a[16], c_b[16], r_b[16];
	float c_t[12], r_t[12];
	int trial, i;

	C_Mat4_Identity (c_out);
	Mat4_Identity (r_out);
	assert_bits_eq ("Mat4_Identity", c_out, r_out, 16);

	for (trial = 0; trial < 200; trial++)
	{
		for (i = 0; i < 16; i++)
		{
			a[i] = next_f32 (-50.0f, 50.0f);
			b[i] = next_f32 (-50.0f, 50.0f);
		}
		/* Disjoint copy & self-copy */
		C_Mat4_Copy (a, c_out);
		Mat4_Copy (a, r_out);
		assert_bits_eq ("Mat4_Copy", c_out, r_out, 16);
		Mat4_Copy (r_out, r_out);
		assert_bits_eq ("Mat4_Copy self", c_out, r_out, 16);

		/* Disjoint multiply */
		C_Mat4_Multiply (a, b, c_out);
		Mat4_Multiply (a, b, r_out);
		assert_bits_eq ("Mat4_Multiply", c_out, r_out, 16);

		/* Aliasing: out == a, out == b, out == a == b */
		memcpy (c_a, a, sizeof(a));
		memcpy (r_a, a, sizeof(a));
		C_Mat4_Multiply (c_a, b, c_a);
		Mat4_Multiply (r_a, b, r_a);
		assert_bits_eq ("Mat4_Multiply out==a", c_a, r_a, 16);

		memcpy (c_b, b, sizeof(b));
		memcpy (r_b, b, sizeof(b));
		C_Mat4_Multiply (a, c_b, c_b);
		Mat4_Multiply (a, r_b, r_b);
		assert_bits_eq ("Mat4_Multiply out==b", c_b, r_b, 16);

		memcpy (c_a, a, sizeof(a));
		memcpy (r_a, a, sizeof(a));
		C_Mat4_Multiply (c_a, c_a, c_a);
		Mat4_Multiply (r_a, r_a, r_a);
		assert_bits_eq ("Mat4_Multiply out==a==b", c_a, r_a, 16);

		/* In-place ApplyTranslation and ApplyScale */
		{
			float tx = next_f32 (-100.0f, 100.0f);
			float ty = next_f32 (-100.0f, 100.0f);
			float tz = next_f32 (-100.0f, 100.0f);
			memcpy (c_a, a, sizeof(a));
			memcpy (r_a, a, sizeof(a));
			C_Mat4_ApplyTranslation (c_a, tx, ty, tz);
			Mat4_ApplyTranslation (r_a, tx, ty, tz);
			assert_bits_eq ("Mat4_ApplyTranslation", c_a, r_a, 16);
			/* Verify m[15] unchanged */
			assert_bits_eq ("Mat4_ApplyTranslation w", &a[15], &r_a[15], 1);

			memcpy (c_a, a, sizeof(a));
			memcpy (r_a, a, sizeof(a));
			C_Mat4_ApplyScale (c_a, tx, ty, tz);
			Mat4_ApplyScale (r_a, tx, ty, tz);
			assert_bits_eq ("Mat4_ApplyScale", c_a, r_a, 16);
			/* Verify row 3 unchanged */
			assert_bits_eq ("Mat4_ApplyScale r3c0", &a[3], &r_a[3], 1);
			assert_bits_eq ("Mat4_ApplyScale r3c1", &a[7], &r_a[7], 1);
			assert_bits_eq ("Mat4_ApplyScale r3c2", &a[11], &r_a[11], 1);
		}

		/* Transpose4x3 disjoint and overlapping out == m */
		C_Mat4_Transpose4x3 (a, c_t);
		Mat4_Transpose4x3 (a, r_t);
		assert_bits_eq ("Mat4_Transpose4x3", c_t, r_t, 12);

		memcpy (r_a, a, sizeof(a));
		Mat4_Transpose4x3 (r_a, r_a);
		assert_bits_eq ("Mat4_Transpose4x3 alias", c_t, r_a, 12);
	}
}

static void test_directed_stack_and_transforms (void)
{
	float custom[16];
	int i;

	/* Initial zeroed BSS state */
	check_stacks_eq ("initial BSS");

	/* Non-standard mode values map to modelview just like C */
	both_mode (-1);
	both_identity ();
	both_translate (1.0f, 2.0f, 3.0f);
	check_stacks_eq ("mode -1");

	both_mode (2);
	both_translate (4.0f, 5.0f, 6.0f);
	check_stacks_eq ("mode 2");

	/* Zero-axis rotation must be an exact no-op */
	both_mode (GL_MAT_MODELVIEW);
	for (i = 0; i < 16; i++)
		custom[i] = (float)(i + 1) * 0.375f;
	both_load (custom);
	both_rotate (45.0f, 0.0f, 0.0f, 0.0f);
	both_rotate (-123.4f, -0.0f, 0.0f, -0.0f);
	check_stacks_eq ("zero-axis rotate no-op");

	/* Cardinal & unnormalized rotations */
	both_rotate (90.0f, 1.0f, 0.0f, 0.0f);
	both_rotate (-90.0f, 0.0f, 0.0f, 1.0f);
	both_rotate (137.25f, 3.0f, -4.0f, 12.0f);
	both_rotate (-720.5f, 1e-6f, -2e-6f, 3e-6f);
	check_stacks_eq ("rotations");

	/* GL_Scalef on non-affine matrix (verifies row 3 IS scaled) */
	both_load (custom);
	both_scale (1.0f, -1.0f, 2.5f);
	check_stacks_eq ("GL_Scalef non-affine");

	/* GL_Translatef on non-affine matrix (verifies m[15] IS updated) */
	both_load (custom);
	both_translate (-12.5f, 7.25f, 3.5f);
	check_stacks_eq ("GL_Translatef non-affine");

	/* GL_Ortho */
	both_mode (GL_MAT_PROJECTION);
	both_identity ();
	both_ortho (0.0, 640.0, 480.0, 0.0, -99999.0, 99999.0);
	check_stacks_eq ("GL_Ortho HUD");
	both_ortho (-10.5, 25.25, -7.75, 19.5, 0.1, 100.0);
	check_stacks_eq ("GL_Ortho chained");

	/* GL_Frustum: forward-Z (0), reversed-Z (1), truthy non-1 (2) */
	for (i = 0; i <= 2; i++)
	{
		set_clipcontrol (i);
		both_mode (GL_MAT_PROJECTION);
		both_identity ();
		both_frustum (-4.0, 4.0, -3.0, 3.0, 4.0, 16384.0);
		check_stacks_eq ("GL_Frustum standard");
		both_frustum (-2.5, 5.75, -1.25, 3.5, 4.0, 262144.0);
		check_stacks_eq ("GL_Frustum chained asymmetric");
	}

	/* Full stack depth 0..7 independently on modelview and projection */
	both_mode (GL_MAT_MODELVIEW);
	both_identity ();
	for (i = 0; i < 7; i++)
	{
		both_push ();
		both_translate ((float)(i + 1), (float)(-i * 2), (float)(i * 3));
		both_rotate ((float)(i * 23 + 11), 1.0f, 2.0f, 3.0f);
		check_stacks_eq ("mv push depth");
	}
	both_mode (GL_MAT_PROJECTION);
	both_identity ();
	for (i = 0; i < 7; i++)
	{
		set_clipcontrol (i & 1);
		both_push ();
		both_frustum (-3.0 - i, 3.0 + i, -2.0, 2.0, 4.0, 4096.0 * (i + 1));
		check_stacks_eq ("proj push depth");
	}
	for (i = 0; i < 7; i++)
	{
		both_pop ();
		check_stacks_eq ("proj pop depth");
	}
	both_mode (GL_MAT_MODELVIEW);
	for (i = 0; i < 7; i++)
	{
		both_pop ();
		check_stacks_eq ("mv pop depth");
	}
}

static void test_randomized_fuzz (void)
{
	int mv_depth = 0;
	int proj_depth = 0;
	int mode = GL_MAT_MODELVIEW;
	int step;

	both_mode (GL_MAT_PROJECTION);
	both_identity ();
	both_mode (GL_MAT_MODELVIEW);
	both_identity ();

	for (step = 0; step < 5000; step++)
	{
		uint32_t op = next_u32 () % 11u;
		switch (op)
		{
		case 0:
			mode = (next_u32 () & 1u) ? GL_MAT_PROJECTION : GL_MAT_MODELVIEW;
			both_mode (mode);
			break;
		case 1:
			both_identity ();
			break;
		case 2:
			if ((mode == GL_MAT_PROJECTION ? proj_depth : mv_depth) < 7)
			{
				both_push ();
				if (mode == GL_MAT_PROJECTION)
					proj_depth++;
				else
					mv_depth++;
			}
			break;
		case 3:
			if ((mode == GL_MAT_PROJECTION ? proj_depth : mv_depth) > 0)
			{
				both_pop ();
				if (mode == GL_MAT_PROJECTION)
					proj_depth--;
				else
					mv_depth--;
			}
			break;
		case 4:
			both_translate (next_f32 (-20.0f, 20.0f),
				next_f32 (-20.0f, 20.0f), next_f32 (-20.0f, 20.0f));
			break;
		case 5:
			if ((next_u32 () % 10u) == 0u)
				both_rotate (next_f32 (-360.0f, 360.0f), 0.0f, 0.0f, 0.0f);
			else
				both_rotate (next_f32 (-360.0f, 360.0f),
					next_f32 (-5.0f, 5.0f), next_f32 (-5.0f, 5.0f),
					next_f32 (-5.0f, 5.0f));
			break;
		case 6:
			both_scale (next_f32 (-3.0f, 3.0f),
				next_f32 (-3.0f, 3.0f), next_f32 (-3.0f, 3.0f));
			break;
		case 7:
		{
			double l = next_f64 (-100.0, -1.0);
			double r = next_f64 (1.0, 100.0);
			double b = next_f64 (-100.0, -1.0);
			double t = next_f64 (1.0, 100.0);
			double n = next_f64 (-50.0, -0.5);
			double f = next_f64 (0.5, 50.0);
			both_ortho (l, r, b, t, n, f);
			break;
		}
		case 8:
		{
			double l = next_f64 (-10.0, -0.5);
			double r = next_f64 (0.5, 10.0);
			double b = next_f64 (-10.0, -0.5);
			double t = next_f64 (0.5, 10.0);
			double n = next_f64 (0.5, 8.0);
			double f = next_f64 (64.0, 262144.0);
			set_clipcontrol ((int)(next_u32 () % 3u));
			both_frustum (l, r, b, t, n, f);
			break;
		}
		case 9:
		{
			float m[16];
			int k;
			for (k = 0; k < 16; k++)
				m[k] = next_f32 (-4.0f, 4.0f);
			both_load (m);
			break;
		}
		default:
			/* Periodically re-normalize to identity to prevent float overflow to Inf/NaN */
			both_identity ();
			break;
		}
		check_stacks_eq ("fuzz");
	}

	/* Unwind both stacks back to depth 0 */
	both_mode (GL_MAT_MODELVIEW);
	while (mv_depth-- > 0)
		both_pop ();
	both_mode (GL_MAT_PROJECTION);
	while (proj_depth-- > 0)
		both_pop ();
	check_stacks_eq ("fuzz unwind");
}

int main (void)
{
	test_mat4_utilities ();
	test_directed_stack_and_transforms ();
	test_randomized_fuzz ();

	/* Verify all 4 fatal Sys_Error paths match C bit-for-bit in isolated children */
	run_fatal_case ("C mv underflow", fatal_c_mv_underflow,
		"GL_PopMatrix: modelview stack underflow");
	run_fatal_case ("Rust mv underflow", fatal_r_mv_underflow,
		"GL_PopMatrix: modelview stack underflow");
	run_fatal_case ("C proj underflow", fatal_c_proj_underflow,
		"GL_PopMatrix: projection stack underflow");
	run_fatal_case ("Rust proj underflow", fatal_r_proj_underflow,
		"GL_PopMatrix: projection stack underflow");
	run_fatal_case ("C mv overflow", fatal_c_mv_overflow,
		"GL_PushMatrix: modelview stack overflow");
	run_fatal_case ("Rust mv overflow", fatal_r_mv_overflow,
		"GL_PushMatrix: modelview stack overflow");
	run_fatal_case ("C proj overflow", fatal_c_proj_overflow,
		"GL_PushMatrix: projection stack overflow");
	run_fatal_case ("Rust proj overflow", fatal_r_proj_overflow,
		"GL_PushMatrix: projection stack overflow");

	printf ("PASS: gl_matrix C vs Rust differential oracle (19 exports, 5000 fuzz steps, 4 fatal paths)\n");
	return 0;
}
