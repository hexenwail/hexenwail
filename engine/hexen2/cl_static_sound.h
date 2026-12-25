/* SPDX-License-Identifier: GPL-2.0-or-later */
/* cl_static_sound.h -- svc_spawnstaticsound payload shared by H2 and HW */
#ifndef CL_STATIC_SOUND_H
#define CL_STATIC_SOUND_H

typedef struct
{
	vec3_t origin;
	int sound_num;
	int volume;
	int attenuation;
} cl_static_sound_t;

static inline void CL_ReadStaticSound (cl_static_sound_t *sound, qboolean byte_index)
{
	int i;

	for (i = 0; i < 3; i++)
		sound->origin[i] = MSG_ReadCoord ();
	sound->sound_num = byte_index ? MSG_ReadByte () : MSG_ReadShort ();
	sound->volume = MSG_ReadByte ();
	sound->attenuation = MSG_ReadByte ();
}

#endif /* CL_STATIC_SOUND_H */
