/* SPDX-License-Identifier: GPL-2.0-or-later
 * Run the real client adapters with the Rust policies, both in Cargo's
 * replay and across the shipped no_std archive boundary. */
#include <math.h>
#include "../../../h2shared/snd_dma.c"
#include "../../../h2shared/bgmusic.c"
#include "trace.inc"

#ifdef STANDALONE
int main(void)
{
	playback(stdout);
	return fflush(stdout) || ferror(stdout);
}
#else
int playback_trace(char *buffer, size_t size)
{
	FILE *out = fmemopen(buffer, size, "w");
	if (!out) return -1;
	playback(out);
	int ok = !fflush(out) && !ferror(out);
	long length = ftell(out);
	return fclose(out) || !ok ? -1 : (int)length;
}
#endif
