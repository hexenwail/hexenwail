/* Ordered H2 tick traces from the separate host.c bodies (#1662). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double host_frametime;
static float qc_time;
static struct { float *frametime; } sv_globals = { &qc_time };
static struct { int paused; } sv;
static struct { int maxclients; } svs;
static int toggle_pause, in_menu;
static const char *expected;

static void Event (char op)
{
	printf(" %c(%a,%a)", op, host_frametime, qc_time);
	if (strchr("CARP", op) && qc_time != (float)host_frametime)
	{
		fprintf(stderr, "stale QC frametime at %c\n", op);
		exit(1);
	}
	if (*expected != op)
	{
		fprintf(stderr, "unexpected %c, expected remainder '%s'\n", op, expected);
		exit(1);
	}
	expected++;
}

static void SV_ClearDatagram (void) { Event('C'); }
static void SV_CheckForNewClients (void) { Event('A'); }
static void SV_RunClients (void)
{
	Event('R');
	if (toggle_pause)
		sv.paused = !sv.paused;
}
static void SV_Physics (void) { Event('P'); }
static void SV_UpdateQuakeStats (void) { Event('U'); }
static void SV_SendClientMessagesQuake (void) { Event('S'); }
#ifndef SERVERONLY
enum { key_game, key_menu };
static int Key_GetDest (void) { Event('K'); return in_menu ? key_menu : key_game; }
static void SV_QuakeTeleportGates (void) { Event('G'); }
static void SV_QuakeFixturesFrame (void) { Event('F'); }
static void SV_EntTrace (void) { Event('T'); }
static void Host_CheckAutosave (void) { Event('B'); }
#endif

#ifdef VM_CALLBACKS
#include "vm_disposition.h"
static char failure;
static int SV_TryRunClients (void) { SV_RunClients (); return failure == 'R'; }
static int Phys_TryPhysics (void) { SV_Physics (); return failure == 'P'; }
#endif

#include "host_serverframe.h"

static void Frame (int hz, int clients, int menu, int paused, int toggle,
		   const char *trace, float last_step)
{
	double restored = 1.0 / hz;
#if defined(FPS_20) && !defined(SERVERONLY)
	restored = (float)restored;
#endif

	printf("%dHz clients=%d menu=%d paused=%d toggle=%d:", hz, clients, menu, paused, toggle);
	host_frametime = 1.0 / hz;
	qc_time = -1;
	svs.maxclients = clients;
	in_menu = menu;
	sv.paused = paused;
	toggle_pause = toggle;
	expected = trace;
#ifdef VM_CALLBACKS
	if (Host_TryServerFrame () != !!failure)
		exit(1);
	if (failure)
		VM_CheckDisposition (failure == 'R' ? "client command" : "physics");
#else
	Host_ServerFrame ();
#endif
	putchar('\n');
	if (*expected || qc_time != last_step || host_frametime != restored)
	{
		fprintf(stderr, "incomplete trace or wrong final frame times: %s\n", trace);
		exit(1);
	}
}

int main (void)
{
#ifdef VM_CALLBACKS
#ifdef FPS_20
	const float step = 0.05f;
#else
	const float step = 0.1f;
#endif
	failure = 'R';
	Frame(10, 2, 0, 0, 0, "CAR", step);
	failure = 'P';
#ifdef SERVERONLY
	Frame(10, 2, 0, 0, 0, "CARP", step);
#else
	Frame(10, 2, 0, 0, 0, "CARGP", step);
#endif
	failure = 0;
#endif
#ifdef SERVERONLY
	Frame(20, 1, 1, 0, 0, "CARPUS", 0.05f);
	Frame(20, 1, 0, 1, 0, "CARUS", 0.05f);
	Frame(20, 2, 0, 0, 0, "CARPUS", 0.05f);
	Frame(20, 2, 0, 1, 0, "CARUS", 0.05f);
	Frame(40, 2, 0, 1, 1, "CARPUS", 0.025f);
#elif defined(FPS_20)
	Frame(100, 1, 0, 0, 0, "CAUSB", 0.01f);
	Frame(20, 1, 1, 0, 0, "CARKUSB", 0.05f);
	Frame(10, 1, 0, 0, 0, "CARKGPFTRKGPFTUSB", 0.05f);
	Frame(10, 2, 1, 1, 0, "CARRUSB", 0.05f);
	Frame(10, 2, 1, 0, 1, "CARRGPFTUSB", 0.05f);
	Frame(12, 2, 0, 0, 0, "CARGPFTRGPFTUSB", (float)(1.0f / 12 - 0.05));
#else
	Frame(72, 1, 0, 0, 0, "CARKGPFTUSB", 1.0f / 72);
	Frame(72, 1, 1, 0, 0, "CARKUSB", 1.0f / 72);
	Frame(72, 1, 0, 1, 0, "CARUSB", 1.0f / 72);
	Frame(72, 2, 1, 0, 0, "CARGPFTUSB", 1.0f / 72);
	Frame(72, 2, 1, 1, 0, "CARUSB", 1.0f / 72);
	Frame(100, 2, 0, 0, 1, "CARUSB", 0.01f);
#endif
	return 0;
}
