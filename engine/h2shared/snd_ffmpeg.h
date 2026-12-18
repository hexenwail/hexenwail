/* Optional FFmpeg streaming music formats. */
#ifndef SND_FFMPEG_H
#define SND_FFMPEG_H

#ifdef USE_CODEC_FFMPEG
extern snd_codec_t ffmpeg_m4a_codec;
extern snd_codec_t ffmpeg_aac_codec;
extern snd_codec_t ffmpeg_ac3_codec;
extern snd_codec_t ffmpeg_wma_codec;
#endif

#endif
