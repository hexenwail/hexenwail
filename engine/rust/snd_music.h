/* SPDX-License-Identifier: GPL-2.0-or-later
 * Resumable music selection and fill. A request is zeroed before use; the
 * engine runs one action, then hands its result back to the same request. */
#ifndef HW_SND_MUSIC_H
#define HW_SND_MUSIC_H

#define MIDIDRIVER_MID (1U << 31)
typedef struct {
	unsigned type;
	int available;
	const char *ext;
} hw_music_handler_t;

enum { BGM_DIRECT, BGM_NAMED, BGM_RIP, BGM_QUAKE, BGM_PACK, BGM_MENU };
enum { BGM_MISS, BGM_PROBE, BGM_OPEN, BGM_UNHANDLED };
typedef struct {
	int kind, track, external, portal;
	const char *name, *extension;
	int ndirs;
	char subdirs[8][64];
	int handler, folder, stage, best, best_folder, second;
	unsigned priority, type;
	char path[64];
} hw_music_search_t;
int hw_bgm_search(hw_music_search_t *, const hw_music_handler_t *, int count, unsigned path_id);

enum { BGM_REMAP = 10, BGM_DISC, BGM_NO_HANDLERS, BGM_DISABLED, BGM_SKIP };
int hw_bgm_track(int quake, int remapped, int disc, int registered, int external, int pack);
int hw_bgm_portal(unsigned portals, int disconnected, unsigned map);

enum { BGM_NONE, BGM_MIDI, BGM_CD, BGM_MP3 };
enum { BGM_DONE, BGM_STOP_DISC, BGM_STOP_PLAYER, BGM_TRY_NAME, BGM_TRY_TRACK, BGM_FAILED };
typedef struct {
	int mode, have_name, track, stage;
} hw_music_map_t;
int hw_bgm_mode(const char *type);
int hw_bgm_map(hw_music_map_t *, int playing);
int hw_bgm_startup(int *state, int mode, int external, float volume, int update);
int hw_bgm_loop(int loop, const char *argument);

enum { BGM_CLOSE, BGM_PAUSE, BGM_RESUME };
int hw_bgm_control(int command, int status, int *startup, int *rawend);

#define BGM_READ_BYTES 16384
enum { BGM_FILLED = 0, BGM_REWIND = -1, BGM_FINISH = -2, BGM_BAD_FORMAT = -3,
       BGM_READ_ERROR = -4, BGM_SEEK_ERROR = -5, BGM_REPEAT_EOF = -6 };
typedef struct {
	int rate, width, channels, speed, status, looping;
	unsigned type;
	float music, midi;
	int requested, rewound;
} hw_music_fill_t;
int hw_bgm_next(hw_music_fill_t *, portable_samplepair_t *, int *end, int painted,
		int result, const byte *data);
#endif
