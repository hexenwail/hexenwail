/* SPDX-License-Identifier: GPL-2.0-or-later
 * Each HW differential binary owns one isolated callback trace. The index
 * is the harness's actual event cursor, not a separate synthetic log. */
#include "vm_disposition.h"

static const char *fault_target, *first_error;
static size_t fault_cursor;

static int fault_at(const char *callback, size_t cursor)
{
	if (!fault_target)
		return 0;
	if (first_error)
		abort(); /* another callback after cancellation */
	if (strcmp(callback, fault_target))
		return 0;
	first_error = callback;
	fault_cursor = cursor;
	return 1;
}

/* Called by the C driver only after the entire Rust call returns. */
static void check_cancelled(int status, size_t cursor)
{
	if (!status || !first_error || strcmp(first_error, fault_target) || cursor != fault_cursor) {
		fprintf(stderr, "HW %s: status %d, first failure %s, continued %zu -> %zu\n",
			fault_target, status, first_error ? first_error : "none", fault_cursor, cursor);
		abort();
	}
	VM_CheckDisposition(first_error);
	fault_target = first_error = NULL;
}
