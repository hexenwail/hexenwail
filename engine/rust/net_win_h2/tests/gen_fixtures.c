/* SPDX-License-Identifier: GPL-2.0-or-later
 * Generator only. net_win.c, net_wins.c and the client's net_loop.c are
 * compiled as-is, without renamed symbols or the Rust target shims. */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include <assert.h>

#ifndef SERVERONLY
/* Unused dependencies of net_loop.c. Only its table entries are inspected. */
client_static_t cls;
server_t sv;
server_static_t svs;
cvar_t hostname;
void SZ_Clear(sizebuf_t *buf) { abort(); }
void SZ_Write(sizebuf_t *buf, const void *data, int length) { abort(); }
#endif

extern void run_scenario(const char *);
int main(int argc, char **argv)
{
	assert(argc == 2);
	run_scenario(argv[1]);
	return 0;
}
