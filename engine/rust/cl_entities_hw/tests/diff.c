/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "original.c"
#include <assert.h>

sizebuf_t net_message;
static hwcl_entity_state_t baselines[HWCL_MAX_ENTITIES], entities[HWCL_MAX_ENTITIES], players[HWCL_MAX_CLIENTS];
static int sequence;

static void packet (byte *wire, int length, int delta, int incoming)
{
	net_message.data = wire;
	net_message.cursize = length;
	hwcl_netchan.incoming_sequence = incoming;
	hwcl_server_state.clock = 0;
	MSG_BeginReading ();
	HWCL_ParsePacketEntities (delta);
	int count = msg_readcount, bad = msg_badread;
	MSG_BeginReading ();
	int stamp = HWCL_ReadPacketEntities (entities, baselines, &sequence, incoming, delta);
	assert (stamp == hwcl_server_state.clock && sequence == hwcl_entity_sequence);
	assert (count == msg_readcount && bad == (int)msg_badread);
	assert (!memcmp (entities, hwcl_server_state.entities, sizeof(entities)));
}

static void baseline (void)
{
	static byte wire[] = { 0,0, 44,1, 255,213,19,170,128,97, 8,0,32, 224,255,192, 64,0,224, 9 };
	int ids[] = { 0, 7, 511, 767, 768, -1 };
	net_message.data = wire;
	for (size_t i = 0; i < sizeof(ids)/sizeof(*ids); ++i) {
		wire[0] = ids[i];
		wire[1] = (unsigned short)ids[i] >> 8;
		for (size_t n = 0; n <= sizeof(wire); ++n) {
			net_message.cursize = n;
			MSG_BeginReading ();
			HWCL_ParseBaseline ();
			int count = msg_readcount, bad = msg_badread;
			MSG_BeginReading ();
			HWCL_ReadBaseline (baselines, 1);
			assert (count == msg_readcount && bad == (int)msg_badread);
			assert (!memcmp (baselines, hwcl_server_state.baselines, sizeof(baselines)));
		}
	}
}

static void frames (void)
{
	/* All extension fields, including 16-bit model, alpha then sound. */
	byte full[] = {7,0xbe, 0xff,0x1f, 45,1, 9,22,33,44, 11,22,33,44,
		8,0,32, 224,255,192, 64,0,224, 55,66,77, 99,1, 0,0, 9};
	byte update[] = {0, 7,32, 88, 0,0};
	byte remove[] = {1, 7,64, 0,0};
	sequence = hwcl_entity_sequence = -1;
	packet (update, sizeof(update), 1, 1);
	assert (sequence == -1 && hwcl_server_state.clock == 1);
	for (size_t i = 0; i <= sizeof(full); ++i)
		packet (full, i, 0, 256);
	assert (sequence == 256 && entities[7].alpha == 77 && entities[7].modelindex == 301);
	for (size_t i = 0; i < sizeof(update); ++i)
		packet (update, i, 1, 257);
	packet (update, sizeof(update), 1, 257);
	assert (entities[7].frame == 88 && entities[7].alpha == 77 && sequence == 257);
	update[3] = 99;
	packet (update, sizeof(update), 1, 258);
	assert (entities[7].frame == 88 && sequence == 257 && hwcl_server_state.clock == 1);
	packet (remove, sizeof(remove), 1, 259);
	assert (sequence == 259 && !entities[7].active);
}

static void player (void)
{
	static byte wire[64];
	net_message.data = wire;
	for (unsigned flags = 0; flags <= 65535; ++flags) {
		for (unsigned i = 3; i < sizeof(wire); ++i)
			wire[i] = i * 31 + flags;
		wire[0] = (flags % 13 == 0) ? 32 : (flags & 31);
		wire[1] = flags;
		wire[2] = flags >> 8;
		net_message.cursize = flags % 3 ? sizeof(wire) : flags % sizeof(wire);
		hwcl_entity_state_t old, discard = {0};
		MSG_BeginReading ();
		int index = HWCL_ParsePlayerInfo (&old);
		int count = msg_readcount, bad = msg_badread;
		MSG_BeginReading ();
		assert (HWCL_ReadPlayer (players, &discard) == index);
		assert (count == msg_readcount && bad == (int)msg_badread);
		assert (!memcmp (&discard, &old, sizeof(old)));
		assert (!memcmp (players, hwcl_server_state.players, sizeof(players)));
	}
}

int main (void)
{
	baseline ();
	frames ();
	player ();
	puts ("HW entities: C parity on baselines, delta sequences, removes, truncations and 65536 player flag words");
	return 0;
}
