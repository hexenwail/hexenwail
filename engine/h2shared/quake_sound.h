/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * quake_sound.h -- which game a sound name belongs to (#997, #1168)
 *
 * Every sound comes from the game its source belongs to: Quake's gamecode
 * (pure Quake, Quake's monsters in crossover, the Quake player on Hexen II
 * maps) and the fixtures of a Quake map hear Quake's file, Hexen II's
 * gamecode hears Hexen II's, even where both games ship a file of the same
 * name (misc/secret.wav, plats/plat1.wav, ambience/drip1.wav, ...).  So one
 * map can need both copies of a name at once, and the server keeps them
 * apart in its precache list: a Quake-side sound is precached as
 * "quake:<name>", and the client reads that one from the Quake PAKs
 * (path_id 0) only.  A colon is in no pak or file name, so the private
 * name can never collide with a real one.
 *
 * Header-only and engine-free, so engine/tests/quake_sound_test.c can pin
 * the rule without the engine.
 */
#ifndef QUAKE_SOUND_H
#define QUAKE_SOUND_H

#include <stddef.h>
#include <string.h>

#define	QUAKE_SOUND_PREFIX	"quake:"
#define	QUAKE_SOUND_PREFIX_LEN	6

/* name is a Quake-side precache name */
static inline int QuakeSound_IsQuake (const char *name)
{
	return !strncmp (name, QUAKE_SOUND_PREFIX, QUAKE_SOUND_PREFIX_LEN);
}

/* the file under sound/ that name stands for */
static inline const char *QuakeSound_FileName (const char *name)
{
	return QuakeSound_IsQuake (name) ? name + QUAKE_SOUND_PREFIX_LEN : name;
}

/* Whether a sound asked for from Quake's side (quake_side) while a Quake PAK
 * is mounted takes the private name.  misc/null.wav never does: the server
 * reads that name as "stop the channel", in both games. */
static inline int QuakeSound_Wants (int quake_side, int quake_mounted, const char *name)
{
	return quake_side && quake_mounted && name[0] &&
		!QuakeSound_IsQuake (name) && strcmp (name, "misc/null.wav") != 0;
}

/* "quake:<name>" into out; 0 when it would not fit (the caller keeps the
 * plain name: a Quake sound named that long does not exist). */
static inline int QuakeSound_Name (char *out, size_t size, const char *name)
{
	size_t	len = strlen (name);

	if (QUAKE_SOUND_PREFIX_LEN + len + 1 > size)
		return 0;
	memcpy (out, QUAKE_SOUND_PREFIX, QUAKE_SOUND_PREFIX_LEN);
	memcpy (out + QUAKE_SOUND_PREFIX_LEN, name, len + 1);
	return 1;
}

#endif	/* QUAKE_SOUND_H */
