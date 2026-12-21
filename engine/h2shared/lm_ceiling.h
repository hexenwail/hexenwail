/*
 * lm_ceiling.h -- how a coloured light sum meets the lightmap's ceiling.
 *
 * Header-only and dependency-free, like mdl_warp_math.h, so
 * tools/test_lm_ceiling.py can run the rule and its mutants without linking
 * the client.
 *
 * A lightmap texel holds at most 255 per channel.  Clipping each channel on
 * its own changes the light's COLOUR, not just its brightness: once the
 * largest channel is pinned, everything added after that lands on the others
 * only.  A torch (dlight 0.8 0.4 0.1) on a wall that a .lit file already lights
 * orange pins red first, so the torch then adds only green and blue and its
 * pool turns yellow, and on grey stone yellow-green -- GitHub #1310, Storm over
 * Thyrion, where every wall torch is two flame models and two dlights.
 *
 * So a sum past the ceiling is scaled down as a whole: the largest channel
 * lands on 255 and the others keep their ratio to it.  Below the ceiling
 * nothing changes.  A white light, and every monochrome lightmap, has equal
 * channels and comes out exactly as the per-channel clip did, so only coloured
 * light near saturation looks any different.  The 8-bit renderer has one light
 * value per luxel and could not shift hue this way at all.
 *
 * The GPU paths apply the same rule in floating point (world_dlight.inc,
 * lmstyles.inc), where the ceiling is 1.0.
 */
#ifndef LM_CEILING_H
#define LM_CEILING_H

/* One luxel's blocklight sum, bl[0..2] in 8.8 fixed point, shifted down by
 * shift and stored as three bytes in out. */
static inline void LM_CeilLuxel (const unsigned int *bl, int shift, unsigned char *out)
{
	unsigned int	c0 = bl[0] >> shift;
	unsigned int	c1 = bl[1] >> shift;
	unsigned int	c2 = bl[2] >> shift;
	unsigned int	peak = c0;

	if (c1 > peak)
		peak = c1;
	if (c2 > peak)
		peak = c2;
	if (peak > 255)
	{
		if (c0 == c1 && c1 == c2)
			c0 = c1 = c2 = 255;
		else if (peak < 4096)
		{
			/* Share one rounded-up reciprocal across RGB. Each rounded
			 * numerator n is below 256*peak, so the quotient error is
			 * less than n/2^32 < 1/peak. It cannot reach the next
			 * integer, even when the exact remainder is peak - 1. */
			const unsigned long long inv = 0xffffffffu / peak + 1u;
			c0 = (unsigned int)(((c0 * 255u + peak / 2) * inv) >> 32);
			c1 = (unsigned int)(((c1 * 255u + peak / 2) * inv) >> 32);
			c2 = (unsigned int)(((c2 * 255u + peak / 2) * inv) >> 32);
		}
		else
		{
			c0 = (unsigned int)(((unsigned long long)c0 * 255u + peak / 2) / peak);
			c1 = (unsigned int)(((unsigned long long)c1 * 255u + peak / 2) / peak);
			c2 = (unsigned int)(((unsigned long long)c2 * 255u + peak / 2) / peak);
		}
	}
	out[0] = (unsigned char)c0;
	out[1] = (unsigned char)c1;
	out[2] = (unsigned char)c2;
}

#endif /* LM_CEILING_H */
