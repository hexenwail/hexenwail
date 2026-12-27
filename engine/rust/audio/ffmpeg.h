/* SPDX-License-Identifier: GPL-2.0-or-later
 * Only for bindgen. Use the installed libav* layouts and error values. */
#include <errno.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>

enum {
    HW_IO = AVERROR(EIO), HW_INVALID = AVERROR(EINVAL),
    HW_AGAIN = AVERROR(EAGAIN), HW_DENIED = AVERROR(EACCES),
    HW_NOMEM = AVERROR(ENOMEM), HW_EOF = AVERROR_EOF,
    HW_STREAM = AVERROR_STREAM_NOT_FOUND, HW_DECODER = AVERROR_DECODER_NOT_FOUND,
    HW_DEMUXER = AVERROR_DEMUXER_NOT_FOUND, HW_BAD_DATA = AVERROR_INVALIDDATA
};
