/* Packed projectile differential fixture. See the HexenWorld packed
 * projectiles step in .github/workflows/ci.yml for the Rust/C build. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef unsigned char byte;
typedef float vec3_t[3];

static byte message[8192];
static int message_size;
static int msg_readcount;
int msg_badread;
static int checks;
static int failures;

int MSG_ReadByte (void)
{
	if (msg_readcount + 1 > message_size)
	{
		msg_badread = 1;
		return -1;
	}
	return message[msg_readcount++];
}

#include "../engine/hexen2/cl_hw_projectiles.inc"
#define HWCL_ParseNails Original_ParseNails
#define HWCL_ParsePackedMissiles Original_ParsePackedMissiles
#include "../engine/rust/cl_entities_hw/tests/packed.c"
#undef HWCL_ParsePackedMissiles
#undef HWCL_ParseNails

static void check (int condition, const char *format, ...)
{
	va_list args;

	checks++;
	if (condition)
		return;
	failures++;
	fprintf (stderr, "FAIL: ");
	va_start (args, format);
	vfprintf (stderr, format, args);
	va_end (args);
	fputc ('\n', stderr);
}

#define CHECK(condition, ...) check ((condition), __VA_ARGS__)

static void reset_message (void)
{
	message_size = 0;
	msg_readcount = 0;
	msg_badread = 0;
	hwcl_num_packed_ravens = 0;
	hwcl_num_packed_missiles = 0;
	memset (hwcl_packed_ravens, 0, sizeof(hwcl_packed_ravens));
	memset (hwcl_packed_missiles, 0, sizeof(hwcl_packed_missiles));
}

static void put_byte (int value)
{
	message[message_size++] = (byte)value;
}

static void put_origin (int x, int y, int z, byte *bits)
{
	int packed_x = (x + 4096) >> 1;
	int packed_y = (y + 4096) >> 1;
	int packed_z = (z + 4096) >> 1;

	bits[0] = packed_x;
	bits[1] = (packed_x >> 8) | (packed_y << 4);
	bits[2] = packed_y >> 4;
	bits[3] = packed_z;
	bits[4] = packed_z >> 8;
}

static void put_raven (int x, int y, int z, int pitch, int yaw,
		int frame, int model)
{
	byte bits[6];
	int i;

	put_origin (x, y, z, bits);
	bits[4] |= ((pitch * 16 / 360) & 15) << 4;
	if (model == HWCL_RAVEN_MODEL)
		bits[5] = ((yaw * 32 / 360) & 31) | ((frame & 7) << 5);
	else
		bits[5] = (yaw * 256 / 360) & 255;
	for (i = 0; i < 6; i++)
		put_byte (bits[i]);
}

static void put_missile (int x, int y, int z, int type)
{
	byte bits[5];
	int i;

	put_origin (x, y, z, bits);
	bits[4] |= (type & 15) << 4;
	for (i = 0; i < 5; i++)
		put_byte (bits[i]);
}

static void test_zero_counts (void)
{
	reset_message ();
	put_byte (0);
	put_byte (0);
	put_byte (0x7e);
	HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);
	CHECK (!msg_badread, "zero-count ravens marked bad");
	CHECK (hwcl_num_packed_ravens == 0, "zero-count ravens stored %d",
		hwcl_num_packed_ravens);
	CHECK (msg_readcount == 2, "zero-count ravens consumed %d bytes", msg_readcount);
	CHECK (MSG_ReadByte () == 0x7e, "zero-count ravens consumed the next opcode");

	reset_message ();
	put_byte (0);
	put_byte (0x6d);
	HWCL_ReadPackedMissiles (hwcl_packed_missiles, &hwcl_num_packed_missiles);
	CHECK (!msg_badread, "zero-count missiles marked bad");
	CHECK (hwcl_num_packed_missiles == 0, "zero-count missiles stored %d",
		hwcl_num_packed_missiles);
	CHECK (msg_readcount == 1, "zero-count missiles consumed %d bytes", msg_readcount);
	CHECK (MSG_ReadByte () == 0x6d, "zero-count missiles consumed the next opcode");
}

static void test_both_raven_groups (void)
{
	reset_message ();
	put_byte (1);
	put_raven (-100, 202, 304, 90, 180, 5, HWCL_RAVEN_MODEL);
	put_byte (1);
	put_raven (400, -502, 604, 45, 270, 0, HWCL_RAVEN2_MODEL);
	put_byte (0x55);
	HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);

	CHECK (!msg_badread, "mixed raven groups marked bad");
	CHECK (hwcl_num_packed_ravens == 2, "mixed raven groups stored %d",
		hwcl_num_packed_ravens);
	CHECK (hwcl_packed_ravens[0].model == HWCL_RAVEN_MODEL,
		"first raven resolved to model group %d", hwcl_packed_ravens[0].model);
	CHECK (hwcl_packed_ravens[0].origin[0] == -100 &&
		hwcl_packed_ravens[0].origin[1] == 202 &&
		hwcl_packed_ravens[0].origin[2] == 304,
		"first raven origin did not round-trip");
	CHECK (hwcl_packed_ravens[0].angles[0] == 90 &&
		hwcl_packed_ravens[0].angles[1] == 180 &&
		hwcl_packed_ravens[0].frame == 5,
		"first raven pitch/yaw/frame did not round-trip");
	CHECK (hwcl_packed_ravens[1].model == HWCL_RAVEN2_MODEL &&
		hwcl_packed_ravens[1].angles[0] == 45 &&
		hwcl_packed_ravens[1].angles[1] == 270 &&
		hwcl_packed_ravens[1].frame == 0,
		"second raven pitch/yaw/frame did not round-trip");
	CHECK (MSG_ReadByte () == 0x55, "raven parser consumed the next opcode");
}

static void test_raven_capacity_and_overflow (void)
{
	int i;

	reset_message ();
	put_byte (HWCL_MAX_PACKED_RAVENS);
	for (i = 0; i < HWCL_MAX_PACKED_RAVENS; i++)
		put_raven (i * 2, 0, 0, 0, 0, i & 7, HWCL_RAVEN_MODEL);
	put_byte (0);
	put_byte (0x44);
	HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);
	CHECK (hwcl_num_packed_ravens == HWCL_MAX_PACKED_RAVENS,
		"maximum raven packet stored %d", hwcl_num_packed_ravens);
	CHECK (MSG_ReadByte () == 0x44, "maximum raven packet consumed the next opcode");

	reset_message ();
	put_byte (HWCL_MAX_PACKED_RAVENS);
	for (i = 0; i < HWCL_MAX_PACKED_RAVENS; i++)
		put_raven (i * 2, 0, 0, 0, 0, 0, HWCL_RAVEN_MODEL);
	put_byte (2);
	put_raven (100, 200, 300, 0, 0, 0, HWCL_RAVEN2_MODEL);
	put_raven (102, 202, 302, 0, 0, 0, HWCL_RAVEN2_MODEL);
	put_byte (0x43);
	HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);
	CHECK (hwcl_num_packed_ravens == HWCL_MAX_PACKED_RAVENS,
		"overflow raven packet stored %d", hwcl_num_packed_ravens);
	CHECK (MSG_ReadByte () == 0x43,
		"overflow raven packet failed to consume the second group");
}

static void test_raven_truncation_is_transactional (void)
{
	reset_message ();
	put_byte (1);
	put_raven (10, 20, 30, 0, 0, 0, HWCL_RAVEN_MODEL);
	put_byte (1);
	put_byte (1);
	put_byte (2);
	put_byte (3);
	put_byte (4);
	put_byte (5); /* one byte short */
	HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);
	CHECK (msg_badread, "truncated raven packet was accepted");
	CHECK (hwcl_num_packed_ravens == 0,
		"truncated raven packet committed %d records", hwcl_num_packed_ravens);
	CHECK (msg_readcount == message_size,
		"truncated raven packet stopped at %d of %d", msg_readcount, message_size);
}

static void test_missile_capacity_overflow_and_truncation (void)
{
	int i;

	reset_message ();
	put_byte (HWCL_MAX_PACKED_MISSILES);
	for (i = 0; i < HWCL_MAX_PACKED_MISSILES; i++)
		put_missile (i * 2, -i * 2, 100, i == 0 ? 1 : 2);
	put_byte (0x32);
	HWCL_ReadPackedMissiles (hwcl_packed_missiles, &hwcl_num_packed_missiles);
	CHECK (hwcl_num_packed_missiles == HWCL_MAX_PACKED_MISSILES,
		"maximum missile packet stored %d", hwcl_num_packed_missiles);
	CHECK (hwcl_packed_missiles[0].type == 1 &&
		hwcl_packed_missiles[1].type == 2,
		"missile types were not preserved");
	CHECK (hwcl_packed_missiles[1].origin[0] == 2 &&
		hwcl_packed_missiles[1].origin[1] == -2 &&
		hwcl_packed_missiles[1].origin[2] == 100,
		"missile origin did not round-trip");
	CHECK (MSG_ReadByte () == 0x32, "maximum missile packet consumed next opcode");

	reset_message ();
	put_byte (HWCL_MAX_PACKED_MISSILES + 1);
	for (i = 0; i < HWCL_MAX_PACKED_MISSILES + 1; i++)
		put_missile (i * 2, 0, 0, 2);
	put_byte (0x31);
	HWCL_ReadPackedMissiles (hwcl_packed_missiles, &hwcl_num_packed_missiles);
	CHECK (hwcl_num_packed_missiles == HWCL_MAX_PACKED_MISSILES,
		"overflow missile packet stored %d", hwcl_num_packed_missiles);
	CHECK (MSG_ReadByte () == 0x31,
		"overflow missile packet failed to consume every record");

	reset_message ();
	put_byte (2);
	put_missile (10, 20, 30, 1);
	put_byte (1);
	put_byte (2);
	put_byte (3);
	put_byte (4); /* one byte short */
	HWCL_ReadPackedMissiles (hwcl_packed_missiles, &hwcl_num_packed_missiles);
	CHECK (msg_badread, "truncated missile packet was accepted");
	CHECK (hwcl_num_packed_missiles == 0,
		"truncated missile packet committed %d records", hwcl_num_packed_missiles);
	CHECK (msg_readcount == message_size,
		"truncated missile packet stopped at %d of %d", msg_readcount, message_size);
}

/* Compare complete pools (including untouched slots), counts and cursor at
 * every cut of a two-group packet and on either side of frame capacity. */
static void compare_readers (int nails, int used, int failed)
{
	hwcl_packed_raven_t ravens[HWCL_MAX_PACKED_RAVENS];
	hwcl_packed_missile_t missiles[HWCL_MAX_PACKED_MISSILES];
	int pos, bad, nr, nm;
	const int full = message_size;

	for (int cut = 1; cut <= full; cut++)
	{
		message_size = cut;
		for (int pass = 0; pass < 2; pass++)
		{
			msg_readcount = 1;
			msg_badread = failed;
			hwcl_num_packed_ravens = hwcl_num_packed_missiles = used;
			memset (hwcl_packed_ravens, 0x55, sizeof(ravens));
			memset (hwcl_packed_missiles, 0x55, sizeof(missiles));
			if (!pass)
			{
				if (nails) Original_ParseNails (); else Original_ParsePackedMissiles ();
				pos = msg_readcount;
				bad = msg_badread;
				nr = hwcl_num_packed_ravens;
				nm = hwcl_num_packed_missiles;
				memcpy (ravens, hwcl_packed_ravens, sizeof(ravens));
				memcpy (missiles, hwcl_packed_missiles, sizeof(missiles));
			}
			else
			{
				if (nails)
					HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);
				else
					HWCL_ReadPackedMissiles (hwcl_packed_missiles, &hwcl_num_packed_missiles);
				CHECK (pos == msg_readcount && bad == msg_badread &&
					nr == hwcl_num_packed_ravens && nm == hwcl_num_packed_missiles &&
					!memcmp (ravens, hwcl_packed_ravens, sizeof(ravens)) &&
					!memcmp (missiles, hwcl_packed_missiles, sizeof(missiles)),
					"wire mismatch nails=%d used=%d failed=%d cut=%d", nails, used, failed, cut);
			}
		}
	}
}

static void test_wire_cuts (void)
{
	for (int nails = 0; nails <= 1; nails++)
	{
		reset_message ();
		put_byte (0xaa);
		for (int group = 0; group <= nails; group++)
		{
			int count = nails ? 19 : 39;
			put_byte (count);
			for (int i = 0; i < count * (5 + nails); i++)
				put_byte (i * 73 + group * 13);
		}
		put_byte (0xbb);
		compare_readers (nails, 0, 0);
		compare_readers (nails, 31, 0);
		compare_readers (nails, 32, 0);
		compare_readers (nails, 3, 1);
	}
}

static void test_packed_models (void)
{
	extern void HWCL_ResolvePackedModels (const char names[][64], int count,
			void *const *precache, int *dirty, int slots[4], void **ravens, void **missiles);
	static void *precache[2048];
	void *ravens[2], *missiles[2];
	int slots[4] = {0}, dirty = 1;
	static const char names[2048][64] = {
		"models/ball.mdl", "maps/world.bsp", "models/ball.mdl.old",
		"MODELS/Ball.MDL", "", "models/ravproj.mdl", "models/newmmis.mdl",
		"models/ball.mdl", "models/vindsht1.mdl"
	};
	HWCL_ResolvePackedModels (names, 9, precache, &dirty, slots, ravens, missiles);
	check (!dirty && slots[2] == 3 && slots[0] == 5 && slots[3] == 6 && slots[1] == 8,
		"packed models: first match, case or slot order");
	dirty = 1;
	HWCL_ResolvePackedModels (names, 3, precache, &dirty, slots, ravens, missiles);
	check (!slots[0] && !slots[1] && !slots[2] && !slots[3],
		"packed models: reserved, partial or previous map match");
}

int main (void)
{
	test_packed_models ();
	test_zero_counts ();
	test_both_raven_groups ();
	test_raven_capacity_and_overflow ();
	test_raven_truncation_is_transactional ();
	test_missile_capacity_overflow_and_truncation ();
	test_wire_cuts ();

	printf ("hw_projectile_test: %d checks, %d failure(s)\n", checks, failures);
	return failures != 0;
}
