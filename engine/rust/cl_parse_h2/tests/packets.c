/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared input streams and observations. Each executable links exactly
 * one decoder. Keep setjmp and every aborting host call on the C side. */
#include "quakedef.h"
#include "quake_stats.h"
#include <assert.h>
#include <setjmp.h>

extern jmp_buf parse_abort;
extern char failure[];
extern int quake_mode, poll_result, LastServerMessageSize;
extern cvar_t precache;
extern unsigned long long trace_hash;
extern unsigned trace_events;
static byte data[NET_MAXMESSAGE + 2], outgoing[64];
static unsigned packets;
static FILE *records;
static const char *group;
static void start(void) { SZ_Init(&net_message, data + 1, NET_MAXMESSAGE); }
#define B(x) MSG_WriteByte(&net_message, (x))
#define S(x) MSG_WriteShort(&net_message, (x))
#define L(x) MSG_WriteLong(&net_message, (x))
#define F(x) MSG_WriteFloat(&net_message, (x))
#define T(x) MSG_WriteString(&net_message, (x))
#define A(x) H2_WriteAngle(&net_message, (x), cl_protocol)

/* No pointers, padding, untouched build slots or uninitialized C temporary
 * flags in the comparison. Include previous pose and reference values, not
 * just the final rendered origin. */
static unsigned hash;
static void digest(const void *p, size_t size)
{
	const byte *v = p;
	while (size--) hash = (hash ^ *v++) * 16777619u;
}
#define HASH(v) digest(&(v), sizeof(v))
static void pose(const entity_t *e)
{
	HASH(e->baseline); HASH(e->forcelink); HASH(e->msgtime); HASH(e->frame);
	HASH(e->origin); HASH(e->angles); HASH(e->msg_origins); HASH(e->msg_angles);
	HASH(e->skinnum); HASH(e->effects); HASH(e->drawflags); HASH(e->abslight);
	HASH(e->scale); HASH(e->alpha); HASH(e->colorshade); HASH(e->syncbase);
	HASH(e->lerpflags); HASH(e->lerpfinish); HASH(e->movethinktime); HASH(e->movelerptime);
	int id = e->model ? (int)e->model->path_id : -1;
	HASH(id);
	int colors = e->colormap == vid.colormap ? 1 : e->colormap == globalcolormap ? 2 : !!e->colormap * 3;
	HASH(colors);
}
static void state(void)
{
	hash = 2166136261u;
	HASH(cl.v); HASH(cl.stats); HASH(cl.puzzle_pieces); HASH(cl.viewangles); HASH(cl.mvelocity);
	HASH(cl.punchangle); HASH(v_punchangles); HASH(cl.punchtime); HASH(cl.mtime);
	HASH(cl.viewheight); HASH(cl.crouch); HASH(cl.idealroll); HASH(cl.idealpitch);
	HASH(cl.onground); HASH(cl.inwater); HASH(cl.paused); HASH(cl.viewentity);
	HASH(cl.viewent.drawflags); HASH(cl.viewent.colorshade); HASH(cl.cdtrack); HASH(cl.looptrack);
	HASH(cl.midi_name); HASH(cl.mod_name); HASH(cl.levelname); HASH(cl.gametype); HASH(cl.maxclients);
	HASH(cl.info_mask); HASH(cl.info_mask2); HASH(cl.next_page_id); HASH(cl.num_ex_items);
	HASH(cl_lightstyle); HASH(vid.recalc_refdef); HASH(sv_kingofhill);
	HASH(cl.current_frame); HASH(cl.current_sequence); HASH(cl.last_frame); HASH(cl.last_sequence);
	HASH(cl.reference_frame); HASH(cl.need_build); HASH(cl.NumToRemove); HASH(cl.RemoveList);
	if (cl.scores && cl.maxclients > 0) HASH(cl.scores[0]);
	if (cl.ex_items) digest(cl.ex_items, MAX_ITEMS_EX * sizeof(*cl.ex_items));
	if (cl.model_precache[2]) { HASH(cl.model_precache[2]->ex_flags); HASH(cl.model_precache[2]->glow_settings); }
	for (int i = 0; i < MAX_INVENTORY_EX_PAGES; i++) {
		ex_inventory_page_t *page = &cl.ex_inventory[i];
		HASH(page->id); HASH(page->item_id); HASH(page->item_cnt);
		int next = page->next ? (int)(page->next - cl.ex_inventory) : -1;
		HASH(next);
	}
	for (int i = 0; i < 2; i++) {
		client_frames2_t *f = &cl.frames[i];
		HASH(f->count);
		for (int j = 0; j < f->count; j++) {
			entity_state2_t *s = &f->states[j];
			HASH(s->index);
			digest(s->origin, offsetof(entity_state2_t, alpha) - offsetof(entity_state2_t, origin) + 1);
		}
	}
	HASH(cl.num_entities); HASH(cl.num_statics);
	for (int i = 0; i < cl.num_entities && i < 12; i++) pose(&cl_entities[i]);
	if (cl.num_entities > 12) pose(&cl_entities[cl.num_entities - 1]);
	if (cl.num_statics) pose(&cl_static_entities[0]);
}
static unsigned wire(void)
{
	hash = 2166136261u;
	digest(net_message.data, net_message.cursize);
	return hash;
}

static int parse(void)
{
	switch (setjmp(parse_abort)) {
	case 0: CL_ParseServerMessage(); return 0;
	case 1: return 1;
	case 2: return 2;
	case 3: return 3;
	default: abort();
	}
}

static int run(void)
{
	const int size = net_message.cursize;
	const unsigned input = wire();
	data[0] = 0xa5;
	data[size + 1] = 0x5a;
	trace_events = 0;
	trace_hash = 14695981039346656037ULL;
	const int status = parse();
	assert(net_message.data == data + 1 && net_message.cursize == size && wire() == input);
	assert(data[0] == 0xa5 && data[size + 1] == 0x5a);
	state();
	fprintf(records, "%s %u %d %08x %d %d %d %d %d %d %08x %u %016llx\n",
	        group, ++packets, size, input, status, msg_readcount, msg_badread,
	        cl_protocol, cls.signon, LastServerMessageSize, hash, trace_events, trace_hash);
	return status;
}
static void valid(void)
{
	assert(!run());
	assert(msg_readcount == net_message.cursize);
}
#define PACKET(...) do { byte bytes_[] = {__VA_ARGS__}; start(); SZ_Write(&net_message, bytes_, sizeof(bytes_)); } while (0)
#define GOOD(...) do { PACKET(__VA_ARGS__); valid(); } while (0)
#define BAD(code, ...) do { PACKET(__VA_ARGS__); assert(run() == (code)); } while (0)

static void info(int protocol, int old, int demo, int with_models)
{
	cls.demoplayback = demo;
	cls.signon = 0;
	start();
	B(svc_print); T("\002\nVERSION banner");
	B(svc_serverinfo); L(protocol); B(2);
	if (old) { T("ros"); B(0); B(0); }
	else { B(GAME_DEATHMATCH); if (protocol > 18) S(99); T("Courtyard"); }
	T("maps/courtyard.bsp");
	if (with_models) { T("torch.mdl"); T("player.mdl"); }
	B(0);
	if (with_models) T("sample.wav");
	B(0);
	if (protocol >= 21) {
#ifdef GLQUAKE
		if (with_models) { T("torch.mdl"); S(112); F(1); F(2); F(3); F(0.5); }
#endif
		B(0); B(3); T("overridden"); B(41); T("new"); B(0);
	}
	B(svc_cdtrack); B(4); B(2); B(svc_midi_name); T("map");
	valid();
	assert(!strcmp(cl.levelname, old ? "ros" : "Courtyard"));
}

/* The #579 packet fixtures from test_demo_update_inv_tail.py. Only the
 * modern stream ends in a page mask. Both are followed by signon 3. */
static void inventory(void)
{
	static const char *const fixtures[] = {
		"31ffffffffffffffffff6400010a0a120d00000000000000000000000000000000000000"
		"000000000000000000000003006666663f00000000000000000000000000000000000000"
		"0000000000000000000000000000640028000000410000000000000000001903",
		"31ffffffffffffffffff640001120d0a0c00000000000000000000000000000000000000"
		"000000000000000000000003003333333f00000000000000000000000000000000000000"
		"00000000000000000000000000006400640000004100000000000000001903"
	};
	for (int demo = 0; demo <= 1; demo++) for (int old = 0; old <= 1; old++) {
		info(21, old, demo, 0);
		start();
		for (const char *h = fixtures[old]; *h; h += 2) {
			unsigned value;
			assert(sscanf(h, "%2x", &value) == 1);
			B(value);
		}
		assert(net_message.cursize == 104 - old);
		valid(); assert(cls.signon == 3);
		if (!old) { net_message.cursize -= 3; assert(run() == 1 && msg_badread); }
	}
	info(100, 0, 1, 0);
	BAD(1, 49,0,16); BAD(1, 49,0,17); BAD(1, 49,0,17,3,7); BAD(1, 49,0);
	assert(msg_badread && strstr(failure, "Bad server message"));
	start(); B(49); B(0);
	for (int i = 0; i < 24; i++) { B(17); B(1); B(0x80 | i); B(i + 1); }
	B(0); B(svc_signonnum); B(2);
	valid(); assert(cls.signon == 2 && cl.next_page_id == MAX_INVENTORY_EX_PAGES);
	for (int i = 0; i < 8; i++) {
		ex_inventory_page_t *page = &cl.ex_inventory[i];
		assert(page->id == i + 1 && page->item_id[0] == i + 1 && page->item_cnt[0] == i);
		assert(page->next == (i == 7 ? NULL : page + 1));
	}
	/* Nonzero high mask bit, retained id, and count-only update. */
	GOOD(49,0,8,128,0x85,91, 49,0,8,128,7, 1);
	assert(cl.ex_inventory->item_id[31] == 91 && cl.ex_inventory->item_cnt[31] == 7);
}

static void baseline(int cmd)
{
	B(cmd); if (cmd == svc_spawnbaseline) S(1);
	S(2); B(7); B(15); B(19); B(128); B(6); B(255);
	for (int i = 0; i < 3; i++) { S(i * -99); A(i * 45.25f); }
}
static void stream(int protocol, int js)
{
	svs.js_protocol19 = js;
	precache.integer = protocol & 1;
	cl_shownet.integer = protocol % 3;
	cls.forcetrack = -1;
	cls.demoseeking = false;
	sv.active = protocol == 18;
	realtime += 10;
	info(protocol, 0, js, 1);
	cl.time = 1.125;
	start(); B(svc_version); L(protocol); B(svc_time); F(12.75);
	B(svc_setangle); A(90.5); A(-45.75); A(0);
	B(svc_setangle_interpolate); A(-120.25); A(180); A(-391);
	B(svc_setview); S(31999); B(svc_setview); S(-1);
	B(svc_clientdata); S(0x7fff);
	for (int i = 0; i < 11; i++) B(128 + i);
	S(550);
	B(svc_lightstyle); B(255); T("2azz");
	B(svc_updatename); B(0); T("five");
	B(svc_updatefrags); B(0); S(-3);
	B(svc_updateclass); B(0); B(1);
	B(svc_updatecolors); B(0); B(0x32);
	B(svc_update_kingofhill); S(2);
	B(svc_signonnum); B(3);
	baseline(svc_spawnbaseline);
	valid();
	cl.need_build = 2;
	start(); B(svc_reference); B(1); B(9);
	B(255); B(0xcf); B(15 + (js || protocol == 100 ? 16 : 0)); S(1); S(2);
	B(17); B(99); B(7); B(8); B(9);
	for (int i = 0; i < 3; i++) { S(20 + i); A(i * -75.125f); }
	if (js) B(63);
	B(120); B(24);
	if (protocol == 100) B(63);
	B(128); B(3); B(128); B(7);
	B(48); B(0); B(47); B(2); B(10);
	valid();
	assert(cls.signon == SIGNONS && cl.frames[0].count == 3);
	cl_entities[1].forcelink = false;
	r_lerpmove.integer = true;
	GOOD(224,1,18, 48,1,3,0, 47,3,11, 47,4,11);
	assert(cl.frames[0].count == 2 && cl.frames[0].states[1].index == 7);
	start(); B(7); F(12.875); B(224); B(1); B(19); B(48); B(1); S(1); B(128); B(1);
	baseline(svc_spawnstatic);
	B(svc_spawnstaticsound); S(4); S(5); S(6);
	if (protocol == 18) B(1); else S(1);
	B(250); B(17); valid();
	start(); B(49); B(0xf0); L(0xfff800);
	for (int i = 0; i < 8; i++) T("long puzzle name");
	S(140); B(50); F(13.5); if (protocol != 18) { L(77); L(88); }
	if (protocol >= 21) B(0);
	B(1); valid();
	GOOD(40,0xf0,41,0x10,46,71, 24,1,24,0, 27,28, 19,23,42,43,56, 44,1,0,44,0,0, 52);
	start(); B(54); T("testmod"); B(55); T(""); B(55); T("storm");
	B(8); T("normal"); B(26); T("a\nb"); B(9); T("cmd\n"); B(32); B(6); B(9); B(36); T("music");
	valid(); cls.demoseeking = true; valid(); cls.demoseeking = false;
	BAD(1, 128,1,99); BAD(1, 129); BAD(1, 129,128); BAD(1, 129,4,1,255,255);
	if (!js && protocol != 100) BAD(1,129,128,16,1,42);
	if (js) {
		start(); B(10); F(1e18f); F(0); F(-1e20f); valid();
		BAD(1, 10,0,0,128,127,0,0,0,0,0,0,0,0);
	}
}

static void commands(void)
{
	cl_shownet.integer = 0;
	/* Unsigned packed ids, both overflow bits and the uncompressed range. */
	GOOD(6,15,200,32,255,255,255, 1,0,2,0,3,0, 16,255,255, 53,0,128, 1,0,2,0,3,0);
	GOOD(6,16,255,124,2,1, 1,0,2,0,3,0, 57,255,124,255, 58,255,124,2, 1,0,2,0,3,0);
	BAD(1,6,16,0,125,2,1); BAD(1,58,0,125,2); BAD(1,6,0,0,0);
	for (int i = 0; i < 6; i++) {
		const int cmd[] = {18,34,38,39,45,21}, len[] = {11,34,13,11,12,18};
		start(); B(cmd[i]); for (int j = 0; j < len[i]; j++) B(j + 21); B(1); valid();
	}
	GOOD(3,31,1,0,0,0, 26,'a','\n','b',0, 30, 31,'x',0, 33, 1);
	GOOD(3,31,2,0,0,0, 26,'a','\n','b',0, 30,7, 1);
	PACKET(31,'x',0); run(); /* Wrong gamecode: reject before reading the text. */
	BAD(1,33);
	quake_mode = FS_QUAKE_MAPS;
	GOOD(31,'q',0);
	quake_mode = 0;
	GOOD(48,1,255,124); BAD(1,48,1,0,125); BAD(1,48,1,255,255);
	BAD(1,22,255,255); BAD(1,20,255,255); BAD(1,25,1);
	BAD(1,4,17,0,0,0); BAD(1,13,16); BAD(1,14,16); BAD(1,17,16); BAD(1,37,16);
	BAD(2,3,32); BAD(2,12); BAD(3,2); BAD(1,1,0); BAD(1,35); BAD(1,7,1,2);
	GOOD(11,17,0,0,0); GOOD(11,19,0,0,0,17);
	for (int i = 0; i < 2; i++) { cls.demoplayback = i; GOOD(11,19,0,0,0,1,0,0,0,0); }
	cls.demoplayback = false;
	sv.active = false;
	for (int i = -1; i <= 2; i++) if (i) {
		poll_result = i;
		BAD(1,11,19,0,0,0,1,0,0,'a',0,'b',0,0,0);
	}
	BAD(1,11,19,0,0,0,1,0,0,'a',0,'m','i','s','s','i','n','g',0,0,0);
}

static void limits(void)
{
	/* Both sorted frames fit independently. Their disjoint union doesn't.
	 * Also check that a full build frame drops the delta but not the pose. */
	cls.demoplayback = true;
	info(19, 0, 1, 0);
	cl.num_entities = MAX_EDICTS;
	cl.need_build = 1;
	cl.reference_frame = 1;
	const int cap = MAX_CLIENT_STATES * 2;
	cl.frames[0].count = cap;
	cl.frames[1].count = MAX_EDICTS - cap;
	for (int i = 0; i < MAX_EDICTS; i++)
		cl.frames[i < cap ? 0 : 1].states[i % cap].index = i;
	GOOD(svc_reference,2,1);
	assert(cl.frames[0].count == cap && cl.frames[0].states[cap - 1].index == cap - 1);
	cl.frames[1].count = cap;
	GOOD(U_SIGNAL | U_FRAME,1,78);
	assert(cl.frames[1].count == cap && cl_entities[1].frame == 78);
	start(); B(svc_clear_edicts); B(255);
	for (int i = 0; i < 255; i++) S(i+1);
	B(svc_nop);
	valid();
	assert(cl.NumToRemove == 255 && cl.RemoveList[254] == 255);
	cl.num_statics = MAX_STATIC_ENTITIES;
	cls.signon = SIGNONS;
	start(); baseline(svc_spawnstatic); B(svc_nop); valid();
	BAD(1,svc_spawnstatic,255,255);
	GOOD(svc_spawnstaticsound,0,0,0,0,0,0,255,255,255,255);
	/* Classic stream without a maps/ marker; level name is the first
	 * string. An empty playlist must still advance the demo. */
	GOOD(11,19,0,0,0,1,'a',0,0,0);
	assert(!strcmp(cl.levelname, "a"));
}

/* Full run, inventory prefix only, or prefix plus the Rust-only bad item. */
void ParseTest_Run(FILE *out, int mode)
{
	static byte colors[VID_GRADES * 256];
	vid.colormap = colors; bgmtype.string = "cd";
	SZ_Init(&cls.message, outgoing, sizeof(outgoing));
	records = out;
	group = "inventory";
	inventory();
	if (mode == 0) {
		static const char *const names[] = {"p18", "p19", "p20", "p21"};
		for (int i = 0; i < 4; i++) { group = names[i]; stream(18 + i, 0); }
		group = "js19"; stream(19, 1);
		group = "p100"; stream(100, 0);
		group = "commands"; commands();
		group = "limits"; limits();
		group = "baseline";
		/* H2 publishes a bad model but stops before the first byte field.
		 * With a valid model, missing bytes narrow to 255 in the renderer. */
		BAD(1, svc_spawnbaseline, 1,0, 0,8, 7,19);
		assert(msg_readcount == 5 && !msg_badread);
		BAD(1, svc_spawnbaseline, 1,0, 44,1, 7,19);
		assert(msg_badread && cl_entities[1].baseline.skin == 255);
		/* A failed float read leaves two bytes for the next coordinate. */
		svs.js_protocol19 = true;
		BAD(1, svc_spawnbaseline, 1,0, 2,0, 7,8,9,10,11,12, 8,0, 16,0);
		assert(msg_badread && cl_entities[1].baseline.origin[1] == 2);
	} else if (mode == 2) {
		group = "truncated-item";
		/* The C oracle would loop on the missing item terminator (id -1).
		 * Exercise this case only against the bounded decoder. */
		cls.demoplayback = true;
		BAD(1,11,21,0,0,0,1,0,0,'a',0,0,0,0,1,'x',0);
		assert(msg_badread && msg_readcount == net_message.cursize && strstr(failure, "Bad server message"));
	} else assert(mode == 1);
}
