/*
 * HexenWorld client clock and entity-lerp timebase.  GitHub #308.
 * C owns the state; cl_clock.rs supplies the clock and sample operations.
 *
 * On the Hexen II path cl.mtime[] is the server time stamped on every
 * message and CL_LerpPoint drags cl.time back into [mtime[1], mtime[0]+f].
 * HexenWorld messages carry no server time -- hwsv sends svc_time once, at
 * connect, and only for Siege -- so that scheme froze cl.time: 0 forever in
 * deathmatch and coop, and T+0.1 in Siege.  The original HexenWorld client
 * ran cl.time off realtime and never let the network pull it back.
 *
 * Here cl.time only ever moves forward, by CL_AdvanceTime, and every
 * received entity update (svc_packetentities / svc_deltapacketentities,
 * which hwsv writes in the same message as the svc_playerinfo records) is
 * stamped with that same clock.  Entities are drawn one update interval
 * behind the newest one: at the frame an update lands frac starts near 0
 * (the previous state) and reaches 1 (the newest) one interval later, and
 * holds there -- never extrapolates -- if the next update is late.
 */

#include "game_defs.h"

typedef struct hwcl_clock_s
{
	qboolean	update_pending;	/* an entity update arrived since the last latch */
	double		update_time;	/* cl.time when it arrived */
	/* svc_time minus cl.time.  The original client kept exactly this
	 * (cl_server_time_offset) and read it only for the Siege timelimit on
	 * the status bar.  Recording an offset rather than moving cl.mtime is
	 * what keeps a mid-session svc_time from stepping the clock. */
	double		server_time_offset;
} hwcl_clock_t;

extern void HWCL_ReadServerTime (hwcl_clock_t *clock, double now);
extern qboolean HWCL_LatchFrame (hwcl_clock_t *clock, double mtime[2],
		const int server_stats[MAX_CL_STATS], int stats[MAX_CL_STATS]);
extern void HWCL_ClockPushPose (vec3_t origins[2], vec3_t angles[2],
		const vec3_t origin, const vec3_t angle, qboolean new_update, qboolean reset);
extern float HWCL_ClockLerpFrac (double now, const double mtime[2], qboolean nolerp);
