/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <unistd.h>
#ifndef CLIENT
#define SERVERONLY
#endif
#ifdef HWSV
#define H2W
#endif
#include "process.h"

_Noreturn void run_process(const char *name)
{
	/* Keep the byte stream, including atexit output, separate from libtest. */
	alarm(10);
	assert(dup2(STDERR_FILENO, STDOUT_FILENO) == STDOUT_FILENO);
	run(name);
}
