/*
 * Preview muxer ops backed by ffpack: fragmented MP4 (one fragment per key
 * frame), H.264 video plus optional AAC audio. Called only on the preview
 * writer thread (see preview.h).
 */
#define LOG_TAG "preview"
#include <log/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

#include "confparser.h"
#include "ffpack.h"
#include "record.h"

/* frag_keyframe+empty_moov: the file plays without a trailer (power cut).
 * default_base_moof: what browsers' MSE-style demuxers expect. On a clean
 * close the mp4 muxer appends its mfra index. global_sidx is left out until
 * checked on the device's libavformat (59.16) with Chrome and Firefox. */
#define PREVIEW_MOVFLAGS "frag_keyframe+empty_moov+default_base_moof"

/* AudioSpecificConfig for AAC-LC (what the goggle's AENC produces). With
 * empty_moov the moov is written at open, before the muxer's ADTS-to-ASC filter
 * sees a packet, so the config has to be supplied up front. */
static bool aac_lc_config(int sample_rate, int channels, uint8_t out[2]) {
    static const int rates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                22050, 16000, 12000, 11025, 8000, 7350};
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        if (rates[i] == sample_rate && channels > 0 && channels <= 7) {
            out[0] = (uint8_t)((2 << 3) | (i >> 1));
            out[1] = (uint8_t)(((i & 1) << 7) | (channels << 3));
            return true;
        }
    }
    return false;
}

typedef struct {
    FFPack_t *ff;
    int stream[2]; /* ffpack stream index for preview stream 0 (video), 1 (audio) */
} preview_mux_t;

static void *pf_open(const char *path, const preview_info_t *info, const uint8_t *sps,
                     size_t sps_len, void *ctx) {
    preview_mux_t *mux = calloc(1, sizeof(*mux));
    if (mux == NULL)
        return NULL;
    mux->stream[0] = mux->stream[1] = -1;

    /* ".preview" names no container, so ask for mp4 explicitly. */
    mux->ff = ffpack_openFileFormat((char *)path, "mp4", NULL);
    if (mux->ff == NULL)
        goto failed;

    FFStreamParameters_t param;
    memset(&param, 0, sizeof(param));
    param.mediaType = AVMEDIA_TYPE_VIDEO;
    param.codecId = AV_CODEC_ID_H264;
    param.video.width = info->width;
    param.video.height = info->height;
    param.video.fps = info->fps;
    param.spsData = (uint8_t *)sps;
    param.spsLen = (uint32_t)sps_len;
    mux->stream[0] = ffpack_newVideoStream(mux->ff, -1, &param);
    if (mux->stream[0] < 0)
        goto failed;

    uint8_t asc[2];
    if (info->audio && aac_lc_config(info->sample_rate, info->channels, asc)) {
        memset(&param, 0, sizeof(param));
        param.mediaType = AVMEDIA_TYPE_AUDIO;
        param.codecId = AV_CODEC_ID_AAC;
        param.audio.sample_rate = info->sample_rate;
        param.audio.channels = info->channels;
        param.audio.bits_per_sample = info->bits_per_sample;
        mux->stream[1] = ffpack_newAudioStream(mux->ff, -1, &param);
        if (mux->stream[1] < 0)
            goto failed;
        AVCodecParameters *cp = mux->ff->ofmtContext->streams[mux->stream[1]]->codecpar;
        cp->extradata = av_mallocz(sizeof(asc) + AV_INPUT_BUFFER_PADDING_SIZE);
        if (cp->extradata == NULL)
            goto failed;
        memcpy(cp->extradata, asc, sizeof(asc));
        cp->extradata_size = sizeof(asc);
    }
    /* else (no audio, or a rate/channel layout with no AAC-LC config): video
     * only; stream[1] stays -1 so pf_write ignores audio. */

    if (ffpack_startWithOptions(mux->ff, PREVIEW_MOVFLAGS) != 0)
        goto failed;

    return mux;

failed:
    if (mux->ff != NULL) {
        /* No header written: free without flush/trailer, and drop the file so
         * no unplayable preview is left beside the clip. */
        AVFormatContext *ctx = mux->ff->ofmtContext;
        if (!(ctx->oformat->flags & AVFMT_NOFILE))
            avio_closep(&ctx->pb);
        avformat_free_context(ctx);
        free(mux->ff);
        remove(path);
    }
    free(mux);
    return NULL;
}

static int pf_write(void *m, int stream, const uint8_t *data, size_t len, bool key,
                    uint64_t pts_us) {
    preview_mux_t *mux = m;
    if (stream < 0 || stream > 1 || mux->stream[stream] < 0)
        return 0; /* e.g. audio for a clip opened without audio: ignore */
    if (stream == 1) {
        /* AENC emits ADTS; the fragmented mp4 muxer needs raw AAC (the
         * AudioSpecificConfig is supplied at open). */
        size_t hdr = preview_adts_header_len(data, len);
        if (hdr > 0) {
            if (len <= hdr)
                return 0; /* header only, nothing to write */
            data += hdr;
            len -= hdr;
        }
    }
    /* ffpack time base is 1/100000 (10 us). */
    return ffpack_input(mux->ff, mux->stream[stream], (uint8_t *)data, (int)len, key,
                        pts_us / 10) < 0 ? -1 : 0;
}

static int pf_close(void *m) {
    preview_mux_t *mux = m;
    FFPackCloseResult_t r = ffpack_close(mux->ff);
    free(mux);
    return (r.flush < 0 || r.trailer < 0 || r.io < 0) ? -1 : 0;
}

static uint64_t pf_free_bytes(const char *path, void *ctx) {
    char dir[256];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash == NULL)
        snprintf(dir, sizeof(dir), ".");
    else if (slash == dir)
        dir[1] = '\0';
    else
        *slash = '\0';

    struct statvfs st;
    if (statvfs(dir, &st) != 0)
        return 0; /* unknown: treat as full, the preview stops */
    return (uint64_t)st.f_bavail * (uint64_t)st.f_frsize;
}

static void pf_log(const char *msg, void *ctx) {
    rec_dbg_log("preview %s", msg);
}

const preview_ops_t preview_ffpack_ops = {
    .open = pf_open,
    .write = pf_write,
    .close = pf_close,
    .free_bytes = pf_free_bytes,
    .log = pf_log,
};
