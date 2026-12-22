/*
 * quake_stats.h -- the stats Quake's status bar reads, and how a Quake
 * player's entity fills them (#997)
 *
 * Hexen II's svc_clientdata carries Hexen II's player state: mana, the
 * class stats, the artifact counts.  It has no slot for Quake's ammo, the
 * current-ammo counter or Quake's item bits.  So when the server runs
 * Quake's player code it sends these as svc_updatestat, on the reliable
 * channel and only when a value changes -- QuakeWorld's SV_UpdateClientStats
 * scheme.  Every Hexen II client already parses svc_updatestat into
 * cl.stats[], on every protocol from 18 up.
 *
 * The indices are Quake's own (Ironwail Quake/quakedef.h), plus STAT_ITEMS
 * at QuakeWorld's 15 -- the same index engine/hexenworld/shared/quakedef.h
 * uses -- because NetQuake sent items inside svc_clientdata.  STAT_QUAKEHUD
 * is ours: a server that sends it as 1 runs Quake's player code, so the
 * client draws Quake's HUD (sbar_quake.c) and reads svc_intermission and
 * svc_finale in Quake's format.  cl.stats[] is cleared with the rest of cl
 * on every server signon, so a Hexen II map that follows never inherits it.
 *
 * Values are cut to the width Quake's protocol 15 gave them (health a short,
 * ammo a byte) so the HUD shows exactly what Quake's would.
 *
 * Header-only and engine-free, so engine/tests/quake_stats_test.c can pin
 * the mapping without the engine.
 */
#ifndef H2_QUAKE_STATS_H
#define H2_QUAKE_STATS_H

#include <stdint.h>
#include <string.h>

#define	STAT_HEALTH		0
#define	STAT_AMMO		3
#define	STAT_SHELLS		6
#define	STAT_NAILS		7
#define	STAT_ROCKETS		8
#define	STAT_CELLS		9
#define	STAT_ACTIVEWEAPON	10
#define	STAT_ITEMS		15
#define	STAT_QUAKEHUD		31

/* STAT_QUAKEHUD's values.  The bar is Quake's in both; what differs is
 * whose world sends the intermission.  On Hexen II's maps (-quakeplayer,
 * #1174) Hexen II's gamecode does, in Hexen II's format, with Hexen II's
 * screens. */
#define	QHUD_QUAKE		1	/* Quake's player code on Quake's maps */
#define	QHUD_HEXEN2_WORLD	2	/* the Quake player on Hexen II's maps */

/* The Quake player's fields and the one global that reaches the HUD.
 * serverflags carries the episode sigils, which Quake folds into items
 * bits 28..31 (Ironwail SV_WriteClientdataToMessage). */
typedef struct
{
	float	health;
	float	currentammo;
	float	ammo_shells, ammo_nails, ammo_rockets, ammo_cells;
	float	weapon;
	float	items;
	float	serverflags;
	int	hexen2_world;	/* the Quake player on Hexen II's maps */
} qstat_source_t;

#define	QSTAT_COUNT	9

/* Send order, and the stat each computed value lands in.  A function, not
 * a table, so a TU that includes this for the indices alone has nothing
 * unused to warn about. */
static inline int QStat_Index (int i)
{
	static const int index[QSTAT_COUNT] =
	{
		STAT_QUAKEHUD,	/* first, so the HUD switches before the values it shows arrive */
		STAT_HEALTH,
		STAT_AMMO,
		STAT_SHELLS,
		STAT_NAILS,
		STAT_ROCKETS,
		STAT_CELLS,
		STAT_ACTIVEWEAPON,
		STAT_ITEMS
	};

	return (i >= 0 && i < QSTAT_COUNT) ? index[i] : -1;
}

/* C leaves float-to-int undefined outside int's range and for NaN; QuakeC
 * floats can be anything. */
static inline int QStat_Int (float f)
{
	uint32_t bits, magnitude;

	/* -ffast-math can discard floating-point NaN checks. Compare the
	 * binary32 magnitude with 2^31 and infinity before casting (#1586). */
	memcpy (&bits, &f, sizeof bits);
	magnitude = bits & 0x7fffffffu;
	if (magnitude >= 0x4f000000u)
	{
		if (magnitude > 0x7f800000u)
			return 0;
		return (bits >> 31) ? INT32_MIN : INT32_MAX;
	}
	return (int) f;
}

static inline int QStat_Byte (float f)
{
	return (int)((unsigned int) QStat_Int (f) & 0xff);
}

static inline int QStat_Short (float f)
{
	unsigned int	u = (unsigned int) QStat_Int (f) & 0xffff;

	return u >= 0x8000 ? (int) u - 0x10000 : (int) u;
}

static inline void QStat_Compute (const qstat_source_t *s, int out[QSTAT_COUNT])
{
	unsigned int	items = (unsigned int) QStat_Int (s->items)
			      | ((unsigned int) QStat_Int (s->serverflags) << 28);

	out[0] = s->hexen2_world ? QHUD_HEXEN2_WORLD : QHUD_QUAKE;
	out[1] = QStat_Short (s->health);
	out[2] = QStat_Byte (s->currentammo);
	out[3] = QStat_Byte (s->ammo_shells);
	out[4] = QStat_Byte (s->ammo_nails);
	out[5] = QStat_Byte (s->ammo_rockets);
	out[6] = QStat_Byte (s->ammo_cells);
	/* Quake wrote a byte here, which turns the axe (4096) into 0; nothing
	 * reads the axe from it, so the full value costs nothing and keeps the
	 * stat meaningful for anything else that reads it. */
	out[7] = QStat_Int (s->weapon);
	out[8] = (int) items;
}

#endif	/* H2_QUAKE_STATS_H */
