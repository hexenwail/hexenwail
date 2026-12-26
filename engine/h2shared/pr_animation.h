/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef H2_PR_ANIMATION_H
#define H2_PR_ANIMATION_H

float VM_Degrees (float angle, int sine);
float VM_Frame (float *frame, float start, float end, int rewind, int hw);
float VM_WeaponFrame (float *frame, float start, float end);
void VM_ConcatV (float *out, const float *input, const float *range);
void VM_Factor (float *out, const float *min, const float *max, const float *randoms,
		const float *right, const float *forward, const float *up);
void VM_Slope (float *angles, float pitch, const float *dir, const float *forward, const float *right);
int VM_LocalSample (const char *name);
int VM_QuakeEntry (int first, int parm, int locals, const char *name, const void *entries, size_t count);

#endif
