/*
 * cl_hw_tent.inc -- HexenWorld svc_temp_entity (23) for the integrated client
 *
 * Textually included by cl_hw.c.  GitHub #213.
 *
 * The integrated client used to have no case for svc_temp_entity at all, so
 * HWCL_ParseServerMessage stopped reading the packet at the first one.  HW
 * gamecode sends 27 of its temp entities MULTICAST_PHS_R -- on the reliable
 * stream -- so whatever reliable data followed in that packet was acked and
 * lost for good, svc_update_inv included.  That is how an artifact icon
 * (the spawn-protection rook of #211) could stay on screen forever.
 *
 * The one hard requirement here is to consume every payload exactly as the
 * server wrote it.  The read layouts below are transcribed from the original
 * HexenWorld CL_ParseTEnt (engine/hexenworld/client/cl_tent.c, deleted in
 * 036a0b531, still in git) and cross-checked against the gamecode writers in
 * gamecode/hc/hw/.  scripts/hw_tent_test.c checks each layout against a byte
 * stream built the way those writers build it.
 *
 * Rust decodes HW payloads and checks fixed lengths. Shared layouts return
 * their H2 type for CL_ParseTEntType after the Rust frame has unwound.
 */

/* HexenWorld TE_* numbers (engine/hexenworld/shared/protocol.h), kept local
 * because several collide with the Hexen II client's own: 24 vs 62 for
 * TE_STREAM_LIGHTNING_SMALL, and 33 is TE_LIGHT_PULSE there but
 * TE_BIGGRENADE here. */
enum
{
	HWTE_SPIKE = 0, HWTE_SUPERSPIKE = 1, HWTE_GUNSHOT = 2, HWTE_EXPLOSION = 3,
	HWTE_TAREXPLOSION = 4, HWTE_LIGHTNING1 = 5, HWTE_LIGHTNING2 = 6,
	HWTE_WIZSPIKE = 7, HWTE_KNIGHTSPIKE = 8, HWTE_LIGHTNING3 = 9,
	HWTE_LAVASPLASH = 10, HWTE_TELEPORT = 11, HWTE_BLOOD = 12,
	HWTE_LIGHTNINGBLOOD = 13,
	HWTE_STREAM_CHAIN = 25, HWTE_STREAM_SUNSTAFF1 = 26,
	HWTE_STREAM_SUNSTAFF2 = 27, HWTE_STREAM_LIGHTNING = 28,
	HWTE_STREAM_COLORBEAM = 29, HWTE_STREAM_ICECHUNKS = 30,
	HWTE_STREAM_FAMINE = 32,
	HWTE_BIGGRENADE = 33, HWTE_CHUNK = 34, HWTE_HWBONEPOWER = 35,
	HWTE_HWBONEPOWER2 = 36, HWTE_METEORHIT = 37, HWTE_HWRAVENDIE = 38,
	HWTE_HWRAVENEXPLODE = 39, HWTE_XBOWHIT = 40, HWTE_CHUNK2 = 41,
	HWTE_ICEHIT = 42, HWTE_ICESTORM = 43, HWTE_HWMISSILEFLASH = 44,
	HWTE_SUNSTAFF_CHEAP = 45, HWTE_LIGHTNING_HAMMER = 46,
	HWTE_DRILLA_EXPLODE = 47, HWTE_DRILLA_DRILL = 48, HWTE_HWTELEPORT = 49,
	HWTE_SWORD_EXPLOSION = 50, HWTE_AXE_BOUNCE = 51, HWTE_AXE_EXPLODE = 52,
	HWTE_TIME_BOMB = 53, HWTE_FIREBALL = 54, HWTE_SUNSTAFF_POWER = 55,
	HWTE_PURIFY2_EXPLODE = 56, HWTE_PLAYER_DEATH = 57,
	HWTE_PURIFY1_EFFECT = 58, HWTE_TELEPORT_LINGER = 59,
	HWTE_LINE_EXPLOSION = 60, HWTE_METEOR_CRUSH = 61,
	HWTE_STREAM_LIGHTNING_SMALL = 62, HWTE_ACIDBALL = 63,
	HWTE_ACIDBLOB = 64, HWTE_FIREWALL = 65, HWTE_FIREWALL_IMPACT = 66,
	HWTE_HWBONERIC = 67, HWTE_POWERFLAME = 68, HWTE_BLOODRAIN = 69,
	HWTE_AXE = 70, HWTE_PURIFY2_MISSILE = 71, HWTE_SWORD_SHOT = 72,
	HWTE_ICESHOT = 73, HWTE_METEOR = 74, HWTE_LIGHTNINGBALL = 75,
	HWTE_MEGAMETEOR = 76, HWTE_CUBEBEAM = 77, HWTE_LIGHTNINGEXPLODE = 78,
	HWTE_ACID_BALL_FLY = 79, HWTE_ACID_BLOB_FLY = 80,
	HWTE_CHAINLIGHTNING = 81,
	HWTE_COUNT
};

/* Nonnegative routes are ready for CL_ParseTEntType. */
enum { HWTE_ROUTE_TABLE = -1, HWTE_ROUTE_IMPACT = -2, HWTE_ROUTE_BEAM = -3,
       HWTE_ROUTE_UNKNOWN = -4, HWTE_ROUTE_SKIP = -5 };
typedef struct { int wire, route, status, size, consumed; } hwte_result_t;

_Static_assert (HWTE_SUNSTAFF_CHEAP == 45 && HWTE_CHAINLIGHTNING == 81,
		"cl_tent.rs variable beams");

/* A nonzero count means an effect disagreed with its wire layout. */
static int hwte_size_mismatches;

#include "cl_hw_tent_fx.inc"

_Static_assert (HWTE_GUNSHOT == 2 && HWTE_TAREXPLOSION == 4 &&
		HWTE_BLOOD == 12 && HWTE_LIGHTNINGBLOOD == 13 && HWS_R_EXP3 == 3,
		"cl_tent.rs impact kinds");

/* A missing or unknown type leaves no reliable payload boundary. */
static qboolean HWCL_ParseTempEntity (void)
{
	const int allocs = hwcl_tent_allocs, streams = hwcl_tent_streams;
	hwte_result_t result = HWCL_ReadTempEntity (cl.time, rand, AngleVectors);

	if (result.route >= 0)
		CL_ParseTEntType (result.route);
	else if (result.route == HWTE_ROUTE_UNKNOWN)
	{
		if (result.wire >= 0)
			Con_DPrintf ("HexenWorld temp entity %d is not a HexenWorld type\n", result.wire);
		return false;
	}
	else if (result.route != HWTE_ROUTE_SKIP)
		Host_Propagate (result.status);
	if (result.route == HWTE_ROUTE_TABLE && !result.status)
	{
		if (result.consumed != result.size && !msg_badread)
		{
			hwte_size_mismatches++;
			Con_DPrintf ("HexenWorld temp entity %d read %d bytes, expected %d\n",
					result.wire, result.consumed, result.size);
		}
		if (developer.integer >= 2)
			Con_DPrintf ("HW tent %d: alloc'd %d, streams %d\n", result.wire,
					hwcl_tent_allocs - allocs, hwcl_tent_streams - streams);
	}
	return true;
}
