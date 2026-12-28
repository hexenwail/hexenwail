/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Exercise the real client and inspect state at the two host callback boundaries.
 */
#include "quakedef.h"
#include <assert.h>
#include <setjmp.h>

client_state_t cl;
cvar_t oem;
double realtime;
static int loads;
static jmp_buf abort_frame;
static char message[128];
const struct {
	const int *oem;
	const double *time, *realtime;
	int *intermission, *completed, *index, *flags;
	const char **picture;
	int *lasting, *next;
} Intermission_Fields = {
	&oem.integer, &cl.time, &realtime, &cl.intermission, &cl.completed_time,
	&cl.message_index, &cl.intermission_flags, &cl.intermission_pic,
	&cl.lasting_time, &cl.intermission_next
};
extern int CL_TrySetupIntermission(int num);
void CL_SetupIntermission(int num)
{
	if (CL_TrySetupIntermission(num)) {
		assert(*message);
		longjmp(abort_frame, 1);
	}
}

static void screen(int number, int start, int message, int flags, const char *pic, int next)
{
	assert(cl.intermission == number && cl.completed_time == start);
	assert(cl.message_index == message && cl.intermission_flags == flags);
	assert(pic ? cl.intermission_pic && !strcmp(cl.intermission_pic, pic) : !cl.intermission_pic);
	assert(cl.lasting_time == (next ? 15 : 0) && cl.intermission_next == next);
	assert(cl.quake_finale);
}

void Host_LoadStrings(void)
{
	screen(12, 123, 561, INTERMISSION_NOT_CONNECTED | INTERMISSION_NO_MENUS, "gfx/end-3.lmp", 0);
	loads++;
}

char *va(const char *format, ...)
{
	va_list args;
	va_start(args, format);
	vsnprintf(message, sizeof(message), format, args);
	va_end(args);
	return message;
}

void Host_RecordError(const char *text)
{
	assert(!strcmp(text, "CL_SetupIntermission: Bad intermission number 255"));
	screen(255, -4, Q_MAXINT, 0, NULL, 0);
}

int main(void)
{
	const int finale = INTERMISSION_PRINT_DELAY | INTERMISSION_PRINT_WHITE;
	cl.time = 42.75;
	realtime = 123.875;
	cl.quake_finale = true;
	CL_SetupIntermission(1);
	screen(1, 42, 395, 0, "gfx/meso.lmp", 0);
	oem.integer = -1;
	CL_SetupIntermission(1);
	screen(9, 42, 391, INTERMISSION_PRINT_WHITE, "gfx/castle.lmp", 0);
	CL_SetupIntermission(2);
	screen(2, 42, 396, 0, "gfx/egypt.lmp", 0);
	oem.integer = 0;
	CL_SetupIntermission(3);
	screen(3, 42, 397, 0, "gfx/roman.lmp", 0);
	CL_SetupIntermission(4);
	screen(4, 42, 398, 0, "gfx/castle.lmp", 0);
	CL_SetupIntermission(5);
	screen(5, 42, 408, 0, "gfx/castle.lmp", 0);
	CL_SetupIntermission(6);
	screen(6, 42, 392, finale | INTERMISSION_PRINT_TOP, "gfx/end-1.lmp", 7);
	cl.time += 15;
	CL_SetupIntermission(cl.intermission_next);
	screen(7, 57, 393, finale | INTERMISSION_PRINT_TOP, "gfx/end-2.lmp", 8);
	cl.time += 15;
	CL_SetupIntermission(cl.intermission_next);
	screen(8, 72, 394, finale | INTERMISSION_PRINT_TOPMOST, "gfx/end-3.lmp", 0);
	CL_SetupIntermission(9);
	screen(9, 72, 391, INTERMISSION_PRINT_WHITE, "gfx/castle.lmp", 0);
	CL_SetupIntermission(10);
	screen(10, 72, 538, 0, "gfx/mpend.lmp", 0);
	CL_SetupIntermission(11);
	screen(11, 72, 545, 0, "gfx/mpmid.lmp", 0);
	CL_SetupIntermission(6);
	assert(!loads);
	CL_SetupIntermission(12);
	assert(loads == 1);
	CL_SetupIntermission(7);
	cl.time = -4.625;
	if (!setjmp(abort_frame)) {
		CL_SetupIntermission(255);
		abort();
	}
	assert(loads == 1);
	return 0;
}
