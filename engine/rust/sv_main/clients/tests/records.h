/* SPDX-License-Identifier: GPL-2.0-or-later
 * One output stream per executable. Fold each field, then each tagged
 * case, including child exit status, into short batches. There is no
 * expected-value path here: only the Rust test reads the frozen file.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define BASIS UINT64_C(0xcbf29ce484222325)
static uint64_t result = BASIS, batch = BASIS;
static int batch_size, errors, cases_run;

static uint64_t mix (uint64_t h, uint64_t value)
{
	return (h ^ value) * UINT64_C(0x100000001b3);
}

static void out_bytes (const void *p, size_t n)
{
	const byte *b = p;
	uint64_t word;
	result = mix (result, n);
	while (n >= sizeof word) {
		memcpy (&word, b, sizeof word);
		result = mix (result, word);
		b += sizeof word;
		n -= sizeof word;
	}
	while (n--)
		result = mix (result, *b++);
}

static void out_int (int v) { out_bytes (&v, sizeof v); }

static void out_sizebuf (const sizebuf_t *sb)
{
	out_int (sb->cursize);
	out_int (sb->overflowed);
	out_int (sb->maxsize);
	out_bytes (sb->data, (size_t)(sb->cursize < 0 ? 0 : sb->cursize));
}

static void flush_batch (void)
{
	if (batch_size)
		printf ("%d %d %d %016llx\n", cases_run - batch_size, batch_size,
			errors, (unsigned long long)batch);
	batch_size = errors = 0;
	batch = BASIS;
}

static void record (uint64_t seed, int kind, int status, int limit)
{
	batch = mix (mix (mix (mix (batch, seed), kind), status), result);
	result = BASIS;
	errors += status != 0;
	cases_run++;
	if (++batch_size == limit)
		flush_batch ();
}

/* Forking preserves per-call statics and lets a fatal callback capture
 * its partial writes and terminate without unwinding through Rust. */
static int report_fd = -1;

static FUNC_NORETURN void finish_child (int status)
{
	if (write (report_fd, &result, sizeof result) != sizeof result)
		_exit (3);
	exit (status); /* also flushes libgcov */
}

static int isolated (void (*run)(void))
{
	int fd[2], status;
	pid_t pid;
	fflush (stdout);
	if (pipe (fd) || (pid = fork ()) < 0) {
		perror ("pipe/fork");
		exit (2);
	}
	if (!pid) {
		close (fd[0]);
		report_fd = fd[1];
		run ();
		finish_child (0);
	}
	close (fd[1]);
	ssize_t n = read (fd[0], &result, sizeof result);
	close (fd[0]);
	if (waitpid (pid, &status, 0) != pid || n != sizeof result ||
	    !WIFEXITED (status) || (WEXITSTATUS (status) != 0 && WEXITSTATUS (status) != 42)) {
		fprintf (stderr, "FAIL: case %d child did not report normally\n", cases_run);
		exit (2);
	}
	return WEXITSTATUS (status);
}
