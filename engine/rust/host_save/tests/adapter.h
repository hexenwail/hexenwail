/* SPDX-License-Identifier: GPL-2.0-or-later */
double old_svtime = 12.125;
#ifndef SERVERONLY
void Host_Reconnect_f(void) { puts("reconnect"); }
#endif

/* Log the actual VM token and the cursor returned to the savegame parser. */
const char *engine_parse(const char *block);
const char *COM_Parse(const char *block)
{
	const char *start = engine_parse(block);
	printf("token %td [%s]\n", start ? start-block : (ptrdiff_t)-1, com_token);
	return start;
}
