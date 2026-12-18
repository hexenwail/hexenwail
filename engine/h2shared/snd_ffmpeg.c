/* Streaming music through FFmpeg's demuxers, audio decoders and libswresample.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifdef USE_CODEC_FFMPEG

#include <errno.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>

#include "quakedef.h"
#include "snd_codec.h"
#include "snd_codeci.h"
#include "snd_ffmpeg.h"

/* A typed open can arrive through any of our four codec registrations. */
typedef struct
{
	const snd_codec_t *codec;
	const char *demuxer;
	enum AVCodecID audio[6];	/* terminated by AV_CODEC_ID_NONE */
} ffmpeg_format_t;

static const ffmpeg_format_t formats[] =
{
	{ &ffmpeg_m4a_codec, "mov", { AV_CODEC_ID_AAC } },
	{ &ffmpeg_aac_codec, "aac", { AV_CODEC_ID_AAC } },
	{ &ffmpeg_ac3_codec, "ac3", { AV_CODEC_ID_AC3 } },
	{ &ffmpeg_wma_codec, "asf", { AV_CODEC_ID_WMAV1, AV_CODEC_ID_WMAV2,
		AV_CODEC_ID_WMAPRO, AV_CODEC_ID_WMALOSSLESS, AV_CODEC_ID_WMAVOICE } }
};

typedef struct
{
	AVIOContext *io;
	AVFormatContext *format;
	AVCodecContext *decoder;
	int audio_index;
	AVPacket *packet;
	AVFrame *frame;
	SwrContext *swr;
	AVFrame *pcm;
	const uint8_t *next;
	int remaining;	/* bytes in pcm, or a pending negative AVERROR */
} ffmpeg_stream_t;

static int FF_Read (void *opaque, uint8_t *buf, int size)
{
	fshandle_t *fh = opaque;
	int n = (int) FS_fread(buf, 1, (size_t)size, fh);
	if (n)
		return n;
	return FS_feof(fh) ? AVERROR_EOF : AVERROR(EIO);
}

static int64_t FF_Seek (void *opaque, int64_t offset, int whence)
{
	fshandle_t *fh = opaque;
	long length = FS_filelength(fh);
	long base;

	switch (whence & ~AVSEEK_FORCE)
	{
	case AVSEEK_SIZE: return length;
	case SEEK_SET: base = 0; break;
	case SEEK_CUR: base = FS_ftell(fh); break;
	case SEEK_END: base = length; break;
	default: return AVERROR(EINVAL);
	}

	/* Check before adding or narrowing to FS_fseek's long. */
	if (offset < -base || offset > length - base)
		return AVERROR(EINVAL);
	if (FS_fseek(fh, base + (long)offset, SEEK_SET) != 0)
		return AVERROR(EIO);
	return FS_ftell(fh);
}

static int FF_DenyOpen (AVFormatContext *ctx, AVIOContext **io, const char *url,
			int flags, AVDictionary **options)
{
	return AVERROR(EACCES);
}

static int FF_OpenInput (ffmpeg_stream_t *ff, fshandle_t *fh, const char *name)
{
	enum { IO_BUFFER_SIZE = 32768 };
	const AVInputFormat *demuxer = av_find_input_format(name);
	uint8_t *buf;

	if (!demuxer)
		return AVERROR_DEMUXER_NOT_FOUND;
	buf = av_malloc(IO_BUFFER_SIZE);
	if (!buf)
		return AVERROR(ENOMEM);
	ff->io = avio_alloc_context(buf, IO_BUFFER_SIZE, 0, fh, FF_Read, NULL, FF_Seek);
	if (!ff->io)
	{
		av_free(buf);
		return AVERROR(ENOMEM);
	}
	ff->format = avformat_alloc_context();
	if (!ff->format)
		return AVERROR(ENOMEM);

	/* The engine handle is the only input. No URL, protocol, format
	 * probing or secondary opens (e.g. external MOV data references). */
	ff->format->pb = ff->io;
	ff->format->flags |= AVFMT_FLAG_CUSTOM_IO;
	ff->format->io_open = FF_DenyOpen;
	ff->format->protocol_whitelist = av_strdup("");
	if (!ff->format->protocol_whitelist)
		return AVERROR(ENOMEM);
	return avformat_open_input(&ff->format, NULL, demuxer, NULL);
}

static int FF_OpenDecoder (ffmpeg_stream_t *ff, const ffmpeg_format_t *fmt)
{
	AVStream *audio = NULL;
	const AVCodec *codec;
	unsigned int i;
	int ret;

	/* These demuxers identify the codec in the header. Skip cover art
	 * and other streams without probing or opening their decoders. */
	for (i = 0; i < ff->format->nb_streams; ++i)
	{
		AVStream *st = ff->format->streams[i];
		if (!audio && st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
		{
			const enum AVCodecID *id;
			for (id = fmt->audio; *id != AV_CODEC_ID_NONE; ++id)
				if (*id == st->codecpar->codec_id)
				{
					audio = st;
					break;
				}
		}
		if (st != audio)
			st->discard = AVDISCARD_ALL;
	}
	if (!audio)
		return AVERROR_STREAM_NOT_FOUND;
	ff->audio_index = audio->index;
	codec = avcodec_find_decoder(audio->codecpar->codec_id);
	if (!codec)
		return AVERROR_DECODER_NOT_FOUND;
	ff->decoder = avcodec_alloc_context3(codec);
	if (!ff->decoder)
		return AVERROR(ENOMEM);
	ret = avcodec_parameters_to_context(ff->decoder, audio->codecpar);
	if (ret < 0)
		return ret;
	ff->decoder->pkt_timebase = audio->time_base;
	return avcodec_open2(ff->decoder, codec, NULL);
}

/* Only send after receive reports EAGAIN. At input EOF a single NULL
 * packet starts draining; receive then returns frames until AVERROR_EOF. */
static int FF_SendPacket (ffmpeg_stream_t *ff)
{
	int ret;

	for (;;)
	{
		ret = av_read_frame(ff->format, ff->packet);
		if (ret == AVERROR_EOF)
			return avcodec_send_packet(ff->decoder, NULL);
		if (ret < 0)
			return ret;
		if (ff->packet->stream_index == ff->audio_index)
			break;
		av_packet_unref(ff->packet);
	}
	ret = avcodec_send_packet(ff->decoder, ff->packet);
	av_packet_unref(ff->packet);
	return ret;
}

static int FF_NextFrame (ffmpeg_stream_t *ff, snd_info_t *info)
{
	AVFrame *in = ff->frame, *out = ff->pcm;
	int ret, framebytes;

	while ((ret = avcodec_receive_frame(ff->decoder, in)) == AVERROR(EAGAIN))
	{
		ret = FF_SendPacket(ff);
		if (ret < 0)
			return ret;
	}
	if (ret < 0)
		return ret;

	/* Use the first decoded frame, not container hints (notably HE-AAC). */
	if (!out->sample_rate)
	{
		if (in->sample_rate <= 0 || in->ch_layout.nb_channels <= 0)
			return AVERROR_INVALIDDATA;
		info->rate = in->sample_rate;
		info->channels = in->ch_layout.nb_channels == 1 ? 1 : 2;
		info->bits = 16;
		info->width = 2;
	}
	if (in->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
		av_channel_layout_default(&in->ch_layout, in->ch_layout.nb_channels);

	/* swr_convert_frame initializes the converter and allocates the first
	 * output buffer. Reuse it unless a larger frame arrives. At the native
	 * rate, room for the entire frame means no resampling delay or FIFO. */
	framebytes = info->width * info->channels;
	if (out->linesize[0] / framebytes < in->nb_samples)
	{
		av_frame_unref(out);
		out->format = AV_SAMPLE_FMT_S16;
		out->sample_rate = info->rate;
		av_channel_layout_default(&out->ch_layout, info->channels);
	}
	out->nb_samples = in->nb_samples;
	ret = swr_convert_frame(ff->swr, out, in);
	if (ret < 0)
		return ret;
	ff->next = out->data[0];
	return out->nb_samples * framebytes;
}

static void FF_Clear (snd_stream_t *stream)
{
	ffmpeg_stream_t *ff = stream->priv;
	if (!ff)
		return;
	swr_free(&ff->swr);
	av_frame_free(&ff->pcm);
	av_frame_free(&ff->frame);
	av_packet_free(&ff->packet);
	avcodec_free_context(&ff->decoder);
	avformat_close_input(&ff->format);
	if (ff->io)
	{
		/* libavformat can replace the original AVIO buffer. */
		av_freep(&ff->io->buffer);
		avio_context_free(&ff->io);
	}
	av_freep(&stream->priv);
}

static qboolean S_FFmpeg_CodecInitialize (void)
{
	return true;
}

static void S_FFmpeg_CodecShutdown (void)
{
}

static qboolean S_FFmpeg_CodecOpenStream (snd_stream_t *stream)
{
	const char *ext = COM_FileGetExtension(stream->name);
	ffmpeg_stream_t *ff;
	char error[AV_ERROR_MAX_STRING_SIZE];
	size_t i;
	int ret;

	for (i = 0; i < FF_ARRAY_ELEMS(formats); ++i)
		if (!q_strcasecmp(ext, formats[i].codec->ext))
			break;
	if (i == FF_ARRAY_ELEMS(formats))
		return false;
	ff = av_mallocz(sizeof(*ff));
	if (!ff)
		return false;
	stream->priv = ff;
	ret = FF_OpenInput(ff, &stream->fh, formats[i].demuxer);
	if (ret < 0)
		goto fail;
	ret = FF_OpenDecoder(ff, &formats[i]);
	if (ret < 0)
		goto fail;
	ff->packet = av_packet_alloc();
	ff->frame = av_frame_alloc();
	ff->pcm = av_frame_alloc();
	ff->swr = swr_alloc();
	if (!ff->packet || !ff->frame || !ff->pcm || !ff->swr)
	{
		ret = AVERROR(ENOMEM);
		goto fail;
	}
	ret = FF_NextFrame(ff, &stream->info);
	if (ret <= 0)
		goto fail;
	ff->remaining = ret;
	return true;

fail:
	av_strerror(ret, error, sizeof(error));
	Con_Printf("FFmpeg: could not open %s: %s\n", stream->name, error);
	FF_Clear(stream);
	return false;
}

static int S_FFmpeg_CodecReadStream (snd_stream_t *stream, int bytes, void *buffer)
{
	ffmpeg_stream_t *ff = stream->priv;
	int done = 0;

	while (done < bytes)
	{
		int n = bytes - done;
		if (!ff->remaining)
			ff->remaining = FF_NextFrame(ff, &stream->info);
		if (ff->remaining < 0)
			return done || ff->remaining == AVERROR_EOF ? done : ff->remaining;
		if (n > ff->remaining)
			n = ff->remaining;
		memcpy((uint8_t *)buffer + done, ff->next, n);
		ff->next += n;
		ff->remaining -= n;
		done += n;
	}
	return done;
}

static int S_FFmpeg_CodecRewindStream (snd_stream_t *stream)
{
	/* Reparse on the same handle to restore parser state and encoder
	 * priming exactly, even for raw streams without a seek index. */
	FF_Clear(stream);
	if (FS_fseek(&stream->fh, 0, SEEK_SET) != 0)
		return -1;
	return S_FFmpeg_CodecOpenStream(stream) ? 0 : -1;
}

static void S_FFmpeg_CodecCloseStream (snd_stream_t *stream)
{
	FF_Clear(stream);
	S_CodecUtilClose(&stream);
}

#define FFMPEG_CODEC(ext) { CODECTYPE_FFMPEG, true, ext, \
	S_FFmpeg_CodecInitialize, S_FFmpeg_CodecShutdown, \
	S_FFmpeg_CodecOpenStream, S_FFmpeg_CodecReadStream, \
	S_FFmpeg_CodecRewindStream, NULL, S_FFmpeg_CodecCloseStream, NULL }

snd_codec_t ffmpeg_m4a_codec = FFMPEG_CODEC("m4a");
snd_codec_t ffmpeg_aac_codec = FFMPEG_CODEC("aac");
snd_codec_t ffmpeg_ac3_codec = FFMPEG_CODEC("ac3");
snd_codec_t ffmpeg_wma_codec = FFMPEG_CODEC("wma");

#endif /* USE_CODEC_FFMPEG */
