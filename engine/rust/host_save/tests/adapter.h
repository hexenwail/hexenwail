/* SPDX-License-Identifier: GPL-2.0-or-later */
static double old_svtime = 12.125;
static int LoadGamestate(const char *, const char *, int);
static void RestoreClients(int);
#ifndef SERVERONLY
static void Host_Reconnect_f(void) { puts("reconnect"); }
#endif

/* Log the actual VM token and the cursor returned to the savegame parser. */
static const char *save_token(const char *block)
{
	const char *start = COM_Parse(block);
	printf("token %td [%s]\n", start ? start-block : (ptrdiff_t)-1, com_token);
	return start;
}
#define COM_Parse save_token
