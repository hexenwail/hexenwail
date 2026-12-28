/* SPDX-License-Identifier: GPL-2.0-or-later
 * Keep the renderer and mixer behind the host recovery point. The replay
 * harness uses the same typed calls with its own recovery target. */
_Static_assert(sizeof(ptype_t) == sizeof(int), "particle type ABI");

int Host_TryParticle (vec3_t org, vec3_t dir, int color, int count)
{
	HOST_CALLBACK (R_RunParticleEffect (org, dir, color, count));
}
int Host_TryParticle2 (vec3_t org, vec3_t min, vec3_t max, int color, ptype_t effect, int count)
{
	HOST_CALLBACK (R_RunParticleEffect2 (org, min, max, color, effect, count));
}
int Host_TryParticle3 (vec3_t org, vec3_t box, int color, ptype_t effect, int count)
{
	HOST_CALLBACK (R_RunParticleEffect3 (org, box, color, effect, count));
}
int Host_TryParticle4 (vec3_t org, float radius, int color, ptype_t effect, int count)
{
	HOST_CALLBACK (R_RunParticleEffect4 (org, radius, color, effect, count));
}
int Host_TryExplosion (vec3_t org, int color, int radius, int count)
{
	HOST_CALLBACK (R_ColoredParticleExplosion (org, color, radius, count));
}
int Host_TryRain (vec3_t org, vec3_t size, int x, int y, int z, int color, int count)
{
	HOST_CALLBACK (R_RainEffect (org, size, x, y, z, color, count));
}
int Host_TrySound (int ent, int channel, sfx_t *sound, vec3_t org, float volume, float attenuation)
{
	HOST_CALLBACK (S_StartSound (ent, channel, sound, org, volume, attenuation));
}
int Host_TryStaticSound (sfx_t *sound, vec3_t org, float volume, float attenuation)
{
	HOST_CALLBACK (S_StaticSound (sound, org, volume, attenuation));
}
int Host_TryStopSound (int ent, int channel)
{
	HOST_CALLBACK (S_StopSound (ent, channel));
}
int Host_TryUpdateSound (int ent, int channel, vec3_t org)
{
	HOST_CALLBACK (S_UpdateSoundPos (ent, channel, org));
}
int Host_TryPrecacheSound (const char *name, sfx_t **out)
{
	HOST_CALLBACK (*out = S_PrecacheSound (name));
}
