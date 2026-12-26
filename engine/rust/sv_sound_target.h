/* SPDX-License-Identifier: GPL-2.0-or-later
 * The Rust encoders return the first bad argument, never a host error. */
#ifndef SV_SOUND_TARGET_H
#define SV_SOUND_TARGET_H

typedef enum
{
	SV_SOUND_OK,
	SV_SOUND_BAD_VOLUME,
	SV_SOUND_BAD_ATTENUATION,
	SV_SOUND_BAD_CHANNEL
} sv_sound_result_t;
struct edict_s;
#ifdef H2W
sv_sound_result_t SvMulticastHw_TryStartSound (struct edict_s *entity, int channel,
					const char *sample, int volume, float attenuation);
#else
sv_sound_result_t SvMain_TryStartSound (struct edict_s *entity, int channel,
					const char *sample, int volume, float attenuation);
#endif

#endif
