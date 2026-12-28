/*
 * quake_tent_test.c -- temp-entity sounds from the game that raised them
 * (#1213, the per-source rule of #1168)
 *
 * The client plays a temp entity's sound itself, so it has to be told which
 * game's code raised it.  The server sends the type of a temp entity
 * Quake's code wrote as QUAKE_TENT_BASE + type (quake_tent.h) and the client
 * plays Quake's copy ("quake:" name) for those.  This pins:
 *
 * The mapping. The Rust temporary_effects replay exercises the actual client
 * decoder, source-specific samples, fallback, truncation and stream cursor.
 *
 * scripts/check-rust-pr-network.sh checks actual server bytes, including
 * buffer changes and the Quake mode guard.
 *
 * Usage: ./quake_tent_test
 */
#include <stdio.h>

#include "quake_tent.h"

static int failures;

#define CHECK(cond, what) do { if (!(cond)) { printf ("FAIL: %s\n", what); failures++; } } while (0)

static void TestMapping (void)
{
	static const int sounding[] = { 0, 1, 3, 4, 7, 8 };
	int	type, i, quake, moved;

	for (type = 0; type < 256; type++)
	{
		moved = 0;
		for (i = 0; i < (int)(sizeof(sounding) / sizeof(sounding[0])); i++)
			moved |= (type == sounding[i]);
		if (moved)
		{
			CHECK (QuakeTEnt_ToWire (type) == QUAKE_TENT_BASE + type, "a sounding type moves up");
			CHECK (QuakeTEnt_FromWire (QuakeTEnt_ToWire (type), &quake) == type && quake,
			       "the client maps a moved type back and knows it is Quake's");
		}
		else
			CHECK (QuakeTEnt_ToWire (type) == type, "every other type is sent as it is");
		if (type < QUAKE_TENT_BASE)
			CHECK (QuakeTEnt_FromWire (type, &quake) == type && !quake,
			       "every type Hexen II's code sends reads as Hexen II's");
	}
	CHECK (QUAKE_TENT_BASE > 33, "the moved ids are above every id Hexen II's client parses (TE_LIGHT_PULSE 33)");
	CHECK (QUAKE_TENT_BASE + 8 < 256, "the moved ids fit the type byte");
	CHECK (QuakeTEnt_FromWire (QUAKE_TENT_BASE + 2, &quake) == QUAKE_TENT_BASE + 2 && !quake,
	       "only the moved ids are unmapped");
	CHECK (QTE_SPIKE == 0 && QTE_SUPERSPIKE == 1 && QTE_EXPLOSION == 3 && QTE_TAREXPLOSION == 4 &&
	       QTE_WIZSPIKE == 7 && QTE_KNIGHTSPIKE == 8, "Quake's ids (Ironwail Quake/protocol.h)");
}

int main (void)
{
	TestMapping ();
	if (failures)
	{
		printf ("%d failure(s)\n", failures);
		return 1;
	}
	printf ("quake_tent_test: all checks passed\n");
	return 0;
}
