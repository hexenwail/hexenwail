/* SPDX-License-Identifier: GPL-2.0-or-later
 * HexenWorld entity reader fixtures. Copyright (C) 2026 Hexenwail contributors.
 * Derived from the cl_hw.c differential cases; see original.c for the readers.
 */
#include "original.c"
#include <assert.h>
#include <inttypes.h>

sizebuf_t net_message;

/* Fold every 32-bit word in ABI order (including the bits of each float).
 * memcpy avoids aliasing; native word values make the text endian independent. */
#define BASIS UINT64_C(14695981039346656037)
static uint64_t mix(uint64_t h, uint32_t word)
{
	return (h ^ word) * UINT64_C(1099511628211);
}

static uint64_t state(uint64_t h, const void *p, size_t bytes)
{
	const byte *data = p;
	for (size_t i = 0; i < bytes; i += 4) {
		uint32_t word;
		memcpy(&word, data + i, sizeof(word));
		h = mix(h, word);
	}
	return h;
}

#define TABLE(name) hwcl_server_state.name, sizeof(hwcl_server_state.name)

static void begin(byte *wire, int length)
{
	net_message.data = wire;
	net_message.cursize = length;
	MSG_BeginReading();
}

static void input(const char *kind, const byte *wire, int length)
{
	printf("%s ", kind);
	if (!length) putchar('-');
	for (int i = 0; i < length; ++i) printf("%02x", wire[i]);
}

static void baselines(void)
{
	byte wire[] = {0,0, 44,1, 255,213,19,170,128,97, 8,0,32, 224,255,192, 64,0,224, 9};
	int ids[] = {0, 7, 511, 767, 768, -1};
	for (size_t i = 0; i < sizeof(ids)/sizeof(*ids); ++i) {
		wire[0] = ids[i];
		wire[1] = (unsigned short)ids[i] >> 8;
		for (size_t n = 0; n <= sizeof(wire); ++n) {
			begin(wire, n);
			HWCL_ParseBaseline();
			input("baseline", wire, n);
			printf(" %d %d %016" PRIx64 "\n", msg_readcount, msg_badread,
			       state(BASIS, TABLE(baselines)));
		}
	}
	/* A static has the same fields without an entity number. Give the old
	 * numbered reader a synthetic zero slot and subtract the two ID bytes. */
	wire[0] = wire[1] = 0;
	for (size_t n = 2; n <= sizeof(wire); ++n) {
		begin(wire, n);
		HWCL_ParseBaseline();
		input("static", wire + 2, n - 2);
		printf(" %d %d %016" PRIx64 "\n", msg_readcount - 2, msg_badread,
		       state(BASIS, hwcl_server_state.baselines, sizeof(hwcl_entity_state_t)));
	}
}

static void packet(byte *wire, int length, int delta, int incoming)
{
	begin(wire, length);
	hwcl_netchan.incoming_sequence = incoming;
	hwcl_server_state.clock = 0;
	HWCL_ParsePacketEntities(delta);
	input(delta ? "delta" : "full", wire, length);
	printf(" %d %d %d %d %d %016" PRIx64 "\n", msg_readcount, msg_badread,
	       incoming, hwcl_entity_sequence, hwcl_server_state.clock,
	       state(BASIS, TABLE(entities)));
}

static void frames(void)
{
	byte full[] = {7,0xbe, 0xff,0x1f, 45,1, 9,22,33,44, 11,22,33,44,
		8,0,32, 224,255,192, 64,0,224, 55,66,77, 99,1, 0,0, 9};
	byte update[] = {0, 7,32, 88, 0,0};
	byte remove[] = {1, 7,64, 0,0};
	hwcl_entity_sequence = -1;
	packet(update, sizeof(update), 1, 1);
	assert(hwcl_entity_sequence == -1 && hwcl_server_state.clock == 1);
	for (size_t n = 0; n <= sizeof(full); ++n) packet(full, n, 0, 256);
	assert(hwcl_entity_sequence == 256 && hwcl_server_state.entities[7].alpha == 77 &&
	       hwcl_server_state.entities[7].modelindex == 301);
	for (size_t n = 0; n <= sizeof(update); ++n) packet(update, n, 1, 257);
	assert(hwcl_server_state.entities[7].frame == 88 && hwcl_server_state.entities[7].alpha == 77 &&
	       hwcl_entity_sequence == 257);
	update[3] = 99;
	packet(update, sizeof(update), 1, 258);
	assert(hwcl_server_state.entities[7].frame == 88 && hwcl_entity_sequence == 257 &&
	       hwcl_server_state.clock == 1);
	packet(remove, sizeof(remove), 1, 259);
	assert(hwcl_entity_sequence == 259 && !hwcl_server_state.entities[7].active);

	/* Slot 511 inherits a baseline; slot 0 takes a one-byte model. Try a stale
	 * removal then clear both with a new full frame, even on a short read. */
	byte multi[] = {255,1, 0,128,128,1,233, 0,0, 9};
	byte stale[] = {3, 255,65, 0,0};
	byte empty[] = {0,0};
	packet(multi, sizeof(multi), 0, 511);
	packet(stale, sizeof(stale), 1, 512);
	assert(hwcl_server_state.entities[511].modelindex == 300 && hwcl_server_state.entities[511].active);
	assert(hwcl_server_state.entities[0].modelindex == 233 && hwcl_entity_sequence == 511);
	packet(empty, 1, 0, 513);
	packet(empty, 2, 0, 514);
}

static uint64_t player(uint64_t h, byte *wire, int length, int directed)
{
	hwcl_entity_state_t discard;
	begin(wire, length);
	int slot = HWCL_ParsePlayerInfo(&discard);
	if (directed) {
		input("player", wire, length);
		printf(" %d %d %d ", msg_readcount, msg_badread, slot);
	}
	h = mix(mix(mix(h, slot), msg_readcount), msg_badread);
	h = state(h, &discard, sizeof(discard));
	return state(h, TABLE(players));
}

static void players(void)
{
	byte wire[64];
	for (unsigned start = 0; start < 65536; start += 256) {
		uint64_t h = BASIS;
		for (unsigned f = start; f < start + 256; ++f) {
			for (unsigned i = 3; i < sizeof(wire); ++i) wire[i] = i * 31 + f;
			wire[0] = f % 13 == 0 ? 32 : f & 31;
			wire[1] = f;
			wire[2] = f >> 8;
			h = player(h, wire, f % 3 ? sizeof(wire) : f % sizeof(wire), 0);
		}
		printf("flags %u %016" PRIx64 "\n", start, h);
	}
	/* Every truncation of a player with every optional command field, then
	 * a minimal update to the same player: model/skin persist, velocity resets. */
	wire[0] = 31;
	wire[11] = 255;
	for (int n = 0; n <= 48; ++n) {
		uint64_t h = player(BASIS, wire, n, 1);
		printf("%016" PRIx64 "\n", h);
	}
	wire[1] = wire[2] = 0;
	uint64_t h = player(BASIS, wire, 10, 1);
	printf("%016" PRIx64 "\n", h);
}

int main(void)
{
	baselines();
	frames();
	players();
	return 0;
}
