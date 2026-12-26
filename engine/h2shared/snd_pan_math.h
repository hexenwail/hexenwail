/* SPDX-License-Identifier: GPL-2.0-or-later
 * SDL-order output slots. The front pair stays in channel_t's historic
 * leftvol/rightvol fields. Layout negotiation and panning live in Rust. */
#ifndef H2_SND_PAN_MATH_H
#define H2_SND_PAN_MATH_H

#define SND_MAX_OUTPUT_CHANNELS 8
#define SND_EXTRA_CHANNELS (SND_MAX_OUTPUT_CHANNELS - 2)

int SND_ValidChannelRequest (int channels);
const char *SND_ChannelLayoutName (int channels);
int SND_NegotiateChannels (int requested, int device_channels);

#endif
