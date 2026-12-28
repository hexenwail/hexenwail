/* SPDX-License-Identifier: GPL-2.0-or-later
 * Direct host errors, not QC run errors. Keep the original arguments
 * in C until the encoder returns. */
#include "../../sv_main/tests/sv_sound_target.h"

static void SvSound_Finish (sv_sound_result_t status, int channel, int volume, float attenuation)
{
	switch (status)
	{
	case SV_SOUND_OK:
		return;
	case SV_SOUND_BAD_VOLUME:
		Host_Error ("%s: volume = %i", "SV_StartSound", volume);
	case SV_SOUND_BAD_ATTENUATION:
		Host_Error ("%s: attenuation = %f", "SV_StartSound", attenuation);
	case SV_SOUND_BAD_CHANNEL:
		Host_Error ("%s: channel = %i", "SV_StartSound", channel);
	}
}

static void reference_sound (edict_t *entity, int channel, const char *sample, int volume, float attenuation)
{
#ifdef H2W
	sv_sound_result_t status = SvMulticastHw_TryStartSound (entity, channel, sample, volume, attenuation);
#else
	sv_sound_result_t status = SvMain_TryStartSound (entity, channel, sample, volume, attenuation);
#endif
	SvSound_Finish (status, channel, volume, attenuation);
}
