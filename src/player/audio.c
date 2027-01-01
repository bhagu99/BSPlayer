/* audio.c - playback engine.
 *
 *   decoder thread : FFmpeg demux + decode + swresample -> S16 stereo
 *          |
 *     ring buffer  : ~4 s of PCM, absorbs USB/SD stalls (HDD spin-up etc.)
 *          |
 *   output thread  : software volume -> ALSA (blocking writes, 200 ms buffer)
 *
 * All shared state lives in `A` and is protected by one mutex + condvar.
 * `A.gen` is bumped whenever buffered audio becomes stale (play/stop/seek);
 * both threads compare generations after every unlocked operation and simply
 * discard work belonging to an old generation. */
#include "audio.h"
#include "eq.h"
#include "loud.h"
#include "media.h"
#include "util.h"
#include "video.h"
#include "yt.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include <alsa/asoundlib.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>

/* ------------------------------------------------------------------ */
/* FFmpeg API compatibility                                             */
/*                                                                      */
/* Buildroot 2024.02 ships FFmpeg 4.4 (channel_layout bitmask API);      */
/* desktop distributions ship 5.1+ (AVChannelLayout API, added in       */
/* libavutil 57.24). Everything version-specific is kept in this block. */
/* ------------------------------------------------------------------ */

#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 24, 100)
#define TM_CH_LAYOUT_API 1
#endif

#if LIBAVFORMAT_VERSION_MAJOR >= 59
typedef const AVCodec tm_codec_t; /* av_find_best_stream takes const AVCodec ** */
#else
typedef AVCodec tm_codec_t;
#endif

typedef struct {
#ifdef TM_CH_LAYOUT_API
    AVChannelLayout l;
#else
    uint64_t mask;
    int nb;
#endif
} tm_layout_t;

static void layout_uninit(tm_layout_t *t)
{
#ifdef TM_CH_LAYOUT_API
    av_channel_layout_uninit(&t->l);
#else
    t->mask = 0;
    t->nb = 0;
#endif
}

/* channel layout of a decoded frame; unknown layouts get the default for
 * their channel count (mono, stereo, 5.1, ...) */
static int layout_from_frame(const AVFrame *f, tm_layout_t *t)
{
    memset(t, 0, sizeof *t);
#ifdef TM_CH_LAYOUT_API
    if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC || f->ch_layout.nb_channels <= 0) {
        av_channel_layout_default(&t->l, f->ch_layout.nb_channels > 0 ? f->ch_layout.nb_channels : 2);
        return 0;
    }
    return av_channel_layout_copy(&t->l, &f->ch_layout) < 0 ? -1 : 0;
#else
    t->nb = f->channels > 0 ? f->channels : 2;
    t->mask = f->channel_layout;
    if (!t->mask || av_get_channel_layout_nb_channels(t->mask) != t->nb)
        t->mask = (uint64_t)av_get_default_channel_layout(t->nb);
    return t->mask ? 0 : -1;
#endif
}

static void layout_stereo(tm_layout_t *t)
{
    memset(t, 0, sizeof *t);
#ifdef TM_CH_LAYOUT_API
    av_channel_layout_default(&t->l, 2);
#else
    t->mask = AV_CH_LAYOUT_STEREO;
    t->nb = 2;
#endif
}

static int layout_equal(const tm_layout_t *a, const tm_layout_t *b)
{
#ifdef TM_CH_LAYOUT_API
    return av_channel_layout_compare(&a->l, &b->l) == 0;
#else
    return a->mask == b->mask && a->nb == b->nb;
#endif
}

static void layout_copy(tm_layout_t *dst, const tm_layout_t *src)
{
#ifdef TM_CH_LAYOUT_API
    av_channel_layout_uninit(&dst->l);
    av_channel_layout_copy(&dst->l, &src->l);
#else
    *dst = *src;
#endif
}

/* resampler: any input -> interleaved S16 stereo at out_rate */
static SwrContext *swr_create(const tm_layout_t *in, enum AVSampleFormat fmt, int in_rate,
                              int out_rate)
{
    SwrContext *s = NULL;
#ifdef TM_CH_LAYOUT_API
    AVChannelLayout outl = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&s, &outl, AV_SAMPLE_FMT_S16, out_rate, &in->l, fmt, in_rate, 0,
                            NULL) < 0)
        return NULL;
#else
    s = swr_alloc_set_opts(NULL, (int64_t)AV_CH_LAYOUT_STEREO, AV_SAMPLE_FMT_S16, out_rate,
                           (int64_t)in->mask, fmt, in_rate, 0, NULL);
    if (!s)
        return NULL;
#endif
    if (swr_init(s) < 0) {
        swr_free(&s);
        return NULL;
    }
    return s;
}

static int codec_channels(const AVCodecContext *cc)
{
#ifdef TM_CH_LAYOUT_API
    return cc->ch_layout.nb_channels;
#else
    return cc->channels;
#endif
}

#define RING_FRAMES  (48000 * 4) /* stereo S16 frames (~4 s) */
#define CHUNK_FRAMES 1024
#define LOW_WATER    8192    /* decoder waits until this much room is free */
#define PCM_LATENCY  200000  /* ALSA buffer in microseconds */
#define PCM_LATENCY_GAME 80000 /* games: the sound must follow the buttons */
#define CLOCK_RUN_MAX 0.10 /* s: the clock runs on this long without a new measurement */

#define DEC_EOF (-1)
#define DEC_ERR (-2)

enum { CMD_NONE, CMD_PLAY, CMD_STOP, CMD_SEEK, CMD_CAPTURE };

#define LIVE_MAX_SEC 0.25 /* latency budget for live (Bluetooth) streams */

/* Opens an ALSA capture PCM (e.g. a bluez-alsa A2DP sink) as S16 stereo.
 * Non-blocking, so a stalled sender can never freeze the decoder thread. */
static snd_pcm_t *capture_open(const char *name, int *rate, char *err, size_t errn)
{
    /* the ALSA loopback (Android Auto) runs at 48 kHz: asking for 44.1 kHz
     * first would lock it to that rate while the sender is not running */
    int loop = strstr(name, "Loopback") != NULL;
    const int rates[] = { loop ? 48000 : 44100, loop ? 44100 : 48000 };
    for (int i = 0; i < 2; i++) {
        snd_pcm_t *c = NULL;
        int r = snd_pcm_open(&c, name, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK);
        if (r < 0) {
            snprintf(err, errn, "%s", snd_strerror(r));
            return NULL;
        }
        if (snd_pcm_set_params(c, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2,
                               (unsigned)rates[i], 1, 100000) == 0) {
            *rate = rates[i];
            snd_pcm_start(c);
            return c;
        }
        snd_pcm_close(c);
    }
    snprintf(err, errn, "unsupported stream format");
    return NULL;
}

/* ------------------------------------------------------------------ */
/* decoder (owned by the decoder thread, or by audio_decode_test)       */
/* ------------------------------------------------------------------ */

typedef struct {
    AVFormatContext *fmt;
    AVFormatContext *afmt; /* YouTube video: the sound is a separate stream (sidx is in afmt) */
    AVCodecContext *cc;
    SwrContext *swr;
    AVPacket *pkt;
    AVFrame *frm;
    int sidx;
    int out_rate;
    int in_rate, in_fmt;
    tm_layout_t in_layout;
    int16_t *cvt;
    int cvt_cap; /* frames */
    int nout;    /* frames produced by the last dec_step */
    int flushing, eof, errors;

    /* video files: pictures go to video.c, the sound stays continuous in
     * media time (gaps filled with silence, overlaps trimmed), so the sound
     * position is the picture clock */
    int video;
    int vidx, subidx;    /* stream indexes, -1 = none */
    AVCodecContext *scc; /* text subtitle decoder */
    AVRational atb, vtb, stb;
    double t0;           /* file start time: position 0 */
    double at0;          /* start time of the sound stream (t0, or afmt's) */
    int v_eof, a_eof;    /* two inputs: which one has ended */
    double apos;         /* media time at the end of the sound produced so far */
    double vmax;         /* end of the last picture packet */
    int resync;          /* align the next sound exactly to apos (after open/seek) */
    uint32_t gen;        /* engine generation the packets belong to */
} dec_t;

typedef struct {
    media_info_t tags;
    char codec[32];
    double dur;
    int rate, channels, bitrate;
    uint32_t *art;
    int art_w, art_h;
} open_info_t;

/* The Galaxy Grand Duos' sound chip (Broadcom CAPH) is heard at 48 kHz only. At
 * 44.1 and 32 kHz its driver plays as usual and the speaker stays silent
 * (measured with the phone's microphone). */
static int only_48k(void)
{
    static int known = -1;
    if (known < 0) {
        char *name = NULL;
        known = snd_card_get_name(0, &name) == 0 && name && !strcmp(name, "Broadcom ALSA");
        free(name);
    }
    return known;
}

static int pick_out_rate(int in)
{
    if (only_48k())
        return 48000;
    /* the Pi's outputs handle 44.1/48 kHz; everything else is resampled once,
     * here, with swresample (better quality than ALSA's linear plug resampler) */
    if (in == 44100 || in == 48000)
        return in;
    if (in > 0 && in % 11025 == 0)
        return 44100;
    return 48000;
}

static void dec_close(dec_t *D)
{
    swr_free(&D->swr);
    avcodec_free_context(&D->cc);
    avcodec_free_context(&D->scc);
    avformat_close_input(&D->fmt);
    avformat_close_input(&D->afmt);
    D->v_eof = D->a_eof = 0;
    D->video = 0;
    D->sidx = D->vidx = D->subidx = -1;
    layout_uninit(&D->in_layout);
    D->in_rate = 0;
    D->in_fmt = -1;
    D->flushing = D->eof = D->errors = 0;
    D->nout = 0;
}

static int is_text_sub(enum AVCodecID id)
{
    return id == AV_CODEC_ID_SUBRIP || id == AV_CODEC_ID_SRT || id == AV_CODEC_ID_ASS || id == AV_CODEC_ID_SSA ||
           id == AV_CODEC_ID_MOV_TEXT || id == AV_CODEC_ID_WEBVTT || id == AV_CODEC_ID_TEXT;
}

static const char *stream_lang(AVStream *st)
{
    AVDictionaryEntry *e = av_dict_get(st->metadata, "language", NULL, 0);
    return e && e->value[0] && strcmp(e->value, "und") ? lang_name(e->value) : "";
}

static void channels_name(int ch, char *buf, size_t n)
{
    if (ch == 1)
        str_copy(buf, n, "mono");
    else if (ch == 2)
        str_copy(buf, n, "stereo");
    else if (ch == 6)
        str_copy(buf, n, "5.1");
    else if (ch == 8)
        str_copy(buf, n, "7.1");
    else
        snprintf(buf, n, "%d ch", ch);
}

/* audio and text subtitle streams of a video, for the Options sheet */
static void list_tracks(AVFormatContext *fmt, media_tracks_t *tr)
{
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        AVStream *st = fmt->streams[i];
        AVCodecParameters *cp = st->codecpar;
        const AVCodecDescriptor *cd = avcodec_descriptor_get(cp->codec_id);
        const char *lang = stream_lang(st);
        if (cp->codec_type == AVMEDIA_TYPE_AUDIO && tr->n_audio < TRACKS_MAX && avcodec_find_decoder(cp->codec_id)) {
            int k = tr->n_audio++;
            char chn[16], codec[24];
#ifdef TM_CH_LAYOUT_API
            channels_name(cp->ch_layout.nb_channels, chn, sizeof chn);
#else
            channels_name(cp->channels, chn, sizeof chn);
#endif
            str_copy(codec, sizeof codec, cd ? cd->name : "audio");
            for (char *p = codec; *p; p++)
                if (*p >= 'a' && *p <= 'z')
                    *p = (char)(*p - 32);
            tr->audio_idx[k] = (int)i;
            if (*lang)
                str_copy(tr->audio_lang[k], sizeof tr->audio_lang[k], lang);
            else
                snprintf(tr->audio_lang[k], sizeof tr->audio_lang[k], "Track %d", k + 1);
            snprintf(tr->audio_label[k], sizeof tr->audio_label[k], "%s \xC2\xB7 %s %s", tr->audio_lang[k], codec, chn);
        } else if (cp->codec_type == AVMEDIA_TYPE_SUBTITLE && tr->n_sub < TRACKS_MAX && is_text_sub(cp->codec_id) &&
                   avcodec_find_decoder(cp->codec_id)) {
            int k = tr->n_sub++;
            tr->sub_idx[k] = (int)i;
            const char *forced = (st->disposition & AV_DISPOSITION_FORCED) ? " (forced)" : "";
            if (*lang)
                snprintf(tr->sub_label[k], sizeof tr->sub_label[k], "%s%s", lang, forced);
            else
                snprintf(tr->sub_label[k], sizeof tr->sub_label[k], "Subtitles %d%s", k + 1, forced);
        }
    }
}

static int open_stream_decoder(AVFormatContext *fmt, int idx, AVCodecContext **out)
{
    AVStream *st = fmt->streams[idx];
    const AVCodec *c = avcodec_find_decoder(st->codecpar->codec_id);
    AVCodecContext *cc = c ? avcodec_alloc_context3(c) : NULL;
    if (!cc || avcodec_parameters_to_context(cc, st->codecpar) < 0) {
        avcodec_free_context(&cc);
        return AVERROR(ENOMEM);
    }
    cc->pkt_timebase = st->time_base;
    int r = avcodec_open2(cc, c, NULL);
    if (r < 0) {
        avcodec_free_context(&cc);
        return r;
    }
    *out = cc;
    return 0;
}

static int dec_cancel(void);

static int interrupt_cb(void *ud)
{
    (void)ud;
    return dec_cancel();
}

/* opens a file or a stream URL; streams can be interrupted by a new command */
static int open_input(AVFormatContext **fmt, const char *url, char *err, size_t errn)
{
    AVDictionary *opt = NULL;
    *fmt = avformat_alloc_context();
    if (!*fmt) {
        snprintf(err, errn, "out of memory");
        return -1;
    }
    if (str_starts_with(url, "http:")) {
        (*fmt)->interrupt_callback.callback = interrupt_cb;
        av_dict_set(&opt, "timeout", "30000000", 0); /* us */
        av_dict_set(&opt, "reconnect", "1", 0);
    }
    int r = avformat_open_input(fmt, url, NULL, &opt);
    av_dict_free(&opt);
    if (r < 0) {
        av_strerror(r, err, errn);
        *fmt = NULL;
        return -1;
    }
    return 0;
}

/* vo != NULL: a video file (tr receives its streams) */
static int dec_open(dec_t *D, const char *path, open_info_t *oi, char *err, size_t errn, const video_opts_t *vo,
                    media_tracks_t *tr)
{
    memset(oi, 0, sizeof *oi);
    D->sidx = D->vidx = D->subidx = -1;
    D->v_eof = D->a_eof = 0;

    /* YouTube: ask the helper for the stream(s) first (takes seconds) */
    char ytid[16], ytitle[200] = "";
    int ytvideo = 0, is_yt = yt_path_id(path, ytid, sizeof ytid, &ytvideo);
    char *vurl = NULL, *aurl = NULL;
    const char *src = path;
    if (is_yt) {
        vurl = xmalloc(4096);
        aurl = xmalloc(4096);
        int want_video = ytvideo && vo;
        if (yt_resolve(ytid, want_video, vo && vo->maxh > 0 ? vo->maxh : 1080, vurl, aurl, 4096, ytitle,
                       sizeof ytitle, err, errn, dec_cancel) < 0) {
            free(vurl);
            free(aurl);
            return -1;
        }
        src = want_video ? vurl : aurl;
        if (!*src) {
            snprintf(err, errn, "no stream");
            free(vurl);
            free(aurl);
            return -1;
        }
    }
    int r = open_input(&D->fmt, src, err, errn);
    if (r == 0 && is_yt && vo && ytvideo && aurl[0] && strcmp(aurl, src) &&
        open_input(&D->afmt, aurl, err, errn) < 0) {
        LOG("audio: YouTube sound stream failed (%s), playing the picture only", err);
        D->afmt = NULL;
    }
    free(vurl);
    free(aurl);
    if (r < 0)
        return -1;
    if (avformat_find_stream_info(D->fmt, NULL) < 0)
        LOG("audio: no stream info for %s (continuing)", path);
    if (D->afmt && avformat_find_stream_info(D->afmt, NULL) < 0)
        LOG("audio: no stream info for the sound of %s (continuing)", path);

    tm_codec_t *codec = NULL;
    if (vo) {
        D->video = 1;
        D->vidx = media_video_stream(D->fmt);
        if (D->vidx < 0) {
            snprintf(err, errn, "no picture in this file");
            goto fail;
        }
        memset(tr, 0, sizeof *tr);
        list_tracks(D->fmt, tr);
        AVFormatContext *afc = D->afmt ? D->afmt : D->fmt;
        if (D->afmt) { /* one sound stream, no choice */
            tr->n_audio = 0;
            D->sidx = av_find_best_stream(D->afmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
        } else {
            for (int k = 0; k < tr->n_audio; k++)
                if (tr->audio_idx[k] == vo->astream)
                    D->sidx = vo->astream;
            if (D->sidx < 0)
                D->sidx = av_find_best_stream(D->fmt, AVMEDIA_TYPE_AUDIO, -1, D->vidx, NULL, 0);
        }
        if (D->sidx >= 0 && (r = open_stream_decoder(afc, D->sidx, &D->cc)) < 0) {
            LOG("audio: cannot decode the sound of %s, playing the picture only", path);
            D->sidx = -1;
        }
        int want = vo->sstream;
        if (want == -2) { /* default: the stream marked default, else the first */
            want = tr->n_sub ? tr->sub_idx[0] : -1;
            for (int k = 0; k < tr->n_sub; k++)
                if (D->fmt->streams[tr->sub_idx[k]]->disposition & AV_DISPOSITION_DEFAULT) {
                    want = tr->sub_idx[k];
                    break;
                }
        }
        for (int k = 0; k < tr->n_sub; k++)
            if (tr->sub_idx[k] == want && open_stream_decoder(D->fmt, want, &D->scc) == 0)
                D->subidx = want;
        tr->cur_audio = D->sidx;
        tr->cur_sub = D->subidx;
        AVCodecParameters *vp = D->fmt->streams[D->vidx]->codecpar;
        str_copy(tr->vcodec, sizeof tr->vcodec, avcodec_get_name(vp->codec_id));
        tr->width = vp->width;
        tr->height = vp->height;
        D->vtb = D->fmt->streams[D->vidx]->time_base;
        if (D->sidx >= 0)
            D->atb = afc->streams[D->sidx]->time_base;
        if (D->subidx >= 0)
            D->stb = D->fmt->streams[D->subidx]->time_base;
        D->t0 = D->fmt->start_time != AV_NOPTS_VALUE ? D->fmt->start_time / (double)AV_TIME_BASE : 0;
        D->at0 = D->t0;
        if (D->afmt && D->afmt->start_time != AV_NOPTS_VALUE)
            D->at0 = D->afmt->start_time / (double)AV_TIME_BASE;
        D->apos = D->vmax = 0;
        D->resync = 1;
        if (D->cc)
            codec = D->cc->codec;
    } else {
        D->sidx = av_find_best_stream(D->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
        if (D->sidx < 0 || !codec) {
            snprintf(err, errn, "no supported audio stream");
            goto fail;
        }
        AVStream *st = D->fmt->streams[D->sidx];
        D->cc = avcodec_alloc_context3(codec);
        if (!D->cc || avcodec_parameters_to_context(D->cc, st->codecpar) < 0) {
            snprintf(err, errn, "decoder setup failed");
            goto fail;
        }
        D->cc->pkt_timebase = st->time_base;
        if ((r = avcodec_open2(D->cc, codec, NULL)) < 0) {
            av_strerror(r, err, errn);
            goto fail;
        }
    }
    for (unsigned i = 0; i < D->fmt->nb_streams; i++)
        if ((D->afmt || (int)i != D->sidx) && (int)i != D->vidx && (int)i != D->subidx)
            D->fmt->streams[i]->discard = AVDISCARD_ALL;
    if (D->afmt)
        for (unsigned i = 0; i < D->afmt->nb_streams; i++)
            if ((int)i != D->sidx)
                D->afmt->streams[i]->discard = AVDISCARD_ALL;

    /* a video without sound still runs the sound clock (on silence) */
    D->out_rate = D->cc ? pick_out_rate(D->cc->sample_rate > 0 ? D->cc->sample_rate : 44100) : 48000;
    D->in_fmt = -1;
    D->flushing = D->eof = D->errors = 0;

    int main_stream = D->video ? D->vidx : D->sidx;
    media_fill_tags(D->fmt, main_stream, &oi->tags);
    oi->dur = media_duration(D->fmt, main_stream);
    str_copy(oi->codec, sizeof oi->codec, codec ? codec->name : "");
    if (D->cc) {
        oi->rate = D->cc->sample_rate;
        oi->channels = codec_channels(D->cc);
        oi->bitrate = (int)(D->fmt->bit_rate > 0 ? D->fmt->bit_rate : D->cc->bit_rate);
    }
    if (is_yt) { /* the title from YouTube; the thumbnail as cover */
        if (!oi->tags.title[0])
            str_copy(oi->tags.title, sizeof oi->tags.title, ytitle);
        char tb[256];
        const char *thumb = D->video ? NULL : yt_thumb(ytid, tb, sizeof tb);
        if (!thumb || media_load_image_file(thumb, ART_MAX_DIM, &oi->art, &oi->art_w, &oi->art_h) < 0)
            oi->art = NULL;
    } else if (!D->video && media_load_art(D->fmt, path, ART_MAX_DIM, &oi->art, &oi->art_w, &oi->art_h) < 0)
        oi->art = NULL;
    return 0;
fail:
    dec_close(D);
    return -1;
}

static void cvt_reserve(dec_t *D, int frames)
{
    if (frames <= D->cvt_cap)
        return;
    int cap = D->cvt_cap ? D->cvt_cap : 8192;
    while (cap < frames)
        cap *= 2;
    D->cvt = xrealloc(D->cvt, (size_t)cap * 2 * sizeof(int16_t));
    D->cvt_cap = cap;
}

static int dec_convert(dec_t *D, AVFrame *f)
{
    tm_layout_t lay;
    if (layout_from_frame(f, &lay) < 0)
        return -1;

    if (!D->swr || D->in_rate != f->sample_rate || D->in_fmt != f->format ||
        !layout_equal(&D->in_layout, &lay)) {
        swr_free(&D->swr);
        D->swr = swr_create(&lay, (enum AVSampleFormat)f->format, f->sample_rate, D->out_rate);
        if (!D->swr) {
            layout_uninit(&lay);
            return -1;
        }
        D->in_rate = f->sample_rate;
        D->in_fmt = f->format;
        layout_copy(&D->in_layout, &lay);
    }
    layout_uninit(&lay);

    int want = swr_get_out_samples(D->swr, f->nb_samples);
    if (want < 0)
        return -1;
    cvt_reserve(D, D->nout + want);
    uint8_t *out = (uint8_t *)(D->cvt + (size_t)D->nout * 2);
    int got = swr_convert(D->swr, &out, want, (const uint8_t **)f->extended_data, f->nb_samples);
    if (got < 0)
        return -1;
    D->nout += got;
    return 0;
}

static void dec_drain_resampler(dec_t *D)
{
    if (!D->swr)
        return;
    int want = swr_get_out_samples(D->swr, 0);
    if (want <= 0)
        return;
    cvt_reserve(D, D->nout + want);
    uint8_t *out = (uint8_t *)(D->cvt + (size_t)D->nout * 2);
    int got = swr_convert(D->swr, &out, want, NULL, 0);
    if (got > 0)
        D->nout += got;
}

static int dec_step_video(dec_t *D, char *err, size_t errn);

/* Decodes one packet. Returns frames produced (>= 0) or DEC_EOF / DEC_ERR.
 * After the final frames are returned D->eof is set. */
static int dec_step(dec_t *D, char *err, size_t errn)
{
    if (D->video)
        return dec_step_video(D, err, errn);
    D->nout = 0;
    if (D->eof)
        return DEC_EOF;
    int r;
    if (!D->flushing) {
        r = av_read_frame(D->fmt, D->pkt);
        if (r < 0) {
            if (r == AVERROR(EAGAIN))
                return 0;
            int ioerr = D->fmt->pb && D->fmt->pb->error && D->fmt->pb->error != AVERROR_EOF;
            if (ioerr) { /* e.g. the USB drive was pulled out */
                av_strerror(D->fmt->pb->error, err, errn);
                return DEC_ERR;
            }
            /* EOF, or a truncated/garbled tail: play out what we have */
            avcodec_send_packet(D->cc, NULL);
            D->flushing = 1;
        } else {
            if (D->pkt->stream_index == D->sidx) {
                r = avcodec_send_packet(D->cc, D->pkt);
                if (r < 0 && r != AVERROR(EAGAIN) && ++D->errors > 200) {
                    snprintf(err, errn, "too many decoding errors");
                    av_packet_unref(D->pkt);
                    return DEC_ERR;
                }
            }
            av_packet_unref(D->pkt);
        }
    }
    while ((r = avcodec_receive_frame(D->cc, D->frm)) == 0) {
        D->errors = 0;
        int c = dec_convert(D, D->frm);
        av_frame_unref(D->frm);
        if (c < 0) {
            snprintf(err, errn, "unsupported sample format");
            return DEC_ERR;
        }
    }
    if (r == AVERROR_EOF || (D->flushing && r != AVERROR(EAGAIN))) {
        dec_drain_resampler(D);
        D->eof = 1;
    }
    return D->nout;
}

/* ---- video files ---- */

#define AUDIO_GAP_MAX 1.5  /* sound this far behind the picture: missing, fill with silence */
#define KEY_CLOSE     0.5  /* s: pictures decoded before the wanted one without anybody noticing */
#define KEY_SLACK_MAX 5.0  /* s: a long skip may end this far from where it was aimed */
#define HOLD_MAX_MS   8000 /* the sound waits this long for the first picture, then goes on without it */
#define AUDIO_JITTER  0.04 /* timestamp wobble tolerated before correcting */

/* silence up to media time t */
static void pad_to(dec_t *D, double t)
{
    int n = (int)((t - D->apos) * D->out_rate);
    if (n <= 0)
        return;
    n = MIN(n, D->out_rate * 10);
    cvt_reserve(D, D->nout + n);
    memset(D->cvt + (size_t)D->nout * 2, 0, (size_t)n * 2 * sizeof(int16_t));
    D->nout += n;
    D->apos += (double)n / D->out_rate;
    D->resync = 0;
}

/* decoded sound of a video: placed at its timestamp */
static int video_audio_frame(dec_t *D, AVFrame *f)
{
    int64_t ts = f->best_effort_timestamp;
    double t = ts != AV_NOPTS_VALUE ? ts * av_q2d(D->atb) - D->at0 : D->apos;
    int before = D->nout;
    if (dec_convert(D, f) < 0)
        return -1;
    int got = D->nout - before;
    double tol = D->resync ? 0.002 : AUDIO_JITTER;
    double diff = t - D->apos;
    if (diff < -tol) { /* overlaps what is already out (or before the seek target): trim */
        int drop = MIN(got, (int)(-diff * D->out_rate + 0.5));
        memmove(D->cvt + (size_t)before * 2, D->cvt + (size_t)(before + drop) * 2,
                (size_t)(got - drop) * 2 * sizeof(int16_t));
        got -= drop;
        D->nout = before + got;
    } else if (diff > tol) { /* gap: silence first */
        int n = MIN((int)(diff * D->out_rate + 0.5), D->out_rate * 10);
        cvt_reserve(D, D->nout + n);
        memmove(D->cvt + (size_t)(before + n) * 2, D->cvt + (size_t)before * 2, (size_t)got * 2 * sizeof(int16_t));
        memset(D->cvt + (size_t)before * 2, 0, (size_t)n * 2 * sizeof(int16_t));
        got += n;
        D->nout = before + got;
    }
    if (got > 0) {
        D->apos += (double)got / D->out_rate;
        D->resync = 0;
    }
    return 0;
}

static double ts_sec(int64_t ts, AVRational tb, double t0)
{
    return ts * av_q2d(tb) - t0;
}

static void sub_decode(dec_t *D, AVPacket *pkt)
{
    AVSubtitle sub;
    int got = 0;
    if (avcodec_decode_subtitle2(D->scc, &sub, &got, pkt) < 0 || !got)
        return;
    int64_t pts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
    if (pts != AV_NOPTS_VALUE) {
        double base = ts_sec(pts, D->stb, D->t0);
        double a = base + sub.start_display_time / 1000.0;
        double b = sub.end_display_time && sub.end_display_time != UINT32_MAX
                       ? base + sub.end_display_time / 1000.0
                       : pkt->duration > 0 ? base + pkt->duration * av_q2d(D->stb) : a + 4.0;
        for (unsigned i = 0; i < sub.num_rects; i++) {
            AVSubtitleRect *r = sub.rects[i];
            if (r->ass)
                sub_add_ass(D->subidx, a, b, r->ass);
            else if (r->text)
                sub_add(D->subidx, a, b, r->text);
        }
    }
    avsubtitle_free(&sub);
}

static int dec_step_video(dec_t *D, char *err, size_t errn)
{
    D->nout = 0;
    if (D->eof)
        return DEC_EOF;
    int r;
    if (!D->flushing) {
        /* two inputs (YouTube): read the sound while it is behind the picture */
        int from_audio = D->afmt && !D->a_eof && (D->v_eof || D->apos <= D->vmax);
        AVFormatContext *src = from_audio ? D->afmt : D->fmt;
        r = av_read_frame(src, D->pkt);
        if (r < 0) {
            if (r == AVERROR(EAGAIN))
                return 0;
            int ioerr = src->pb && src->pb->error && src->pb->error != AVERROR_EOF;
            if (ioerr) {
                av_strerror(src->pb->error, err, errn);
                return DEC_ERR;
            }
            if (from_audio) {
                if (D->cc)
                    avcodec_send_packet(D->cc, NULL);
                D->a_eof = 1;
            } else {
                D->v_eof = 1;
                video_set_eof(D->gen);
                if (!D->afmt && D->cc)
                    avcodec_send_packet(D->cc, NULL);
            }
            if (D->v_eof && (!D->afmt || D->a_eof))
                D->flushing = 1;
        } else {
            AVPacket *p = D->pkt;
            if (!from_audio && p->stream_index == D->vidx) {
                int64_t ts = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
                video_feed(p, D->gen);
                if (ts != AV_NOPTS_VALUE) {
                    double end = ts_sec(ts + (p->duration > 0 ? p->duration : 0), D->vtb, D->t0);
                    if (end > D->vmax)
                        D->vmax = end;
                }
                /* keep the clock running where there is no sound */
                if (!D->cc || (D->afmt && D->a_eof))
                    pad_to(D, D->vmax);
                else if (!D->afmt && D->vmax - D->apos > AUDIO_GAP_MAX)
                    pad_to(D, D->vmax - AUDIO_GAP_MAX);
            } else if ((from_audio || !D->afmt) && p->stream_index == D->sidx && D->cc) {
                r = avcodec_send_packet(D->cc, p);
                if (r < 0 && r != AVERROR(EAGAIN) && ++D->errors > 200) {
                    snprintf(err, errn, "too many decoding errors");
                    av_packet_unref(p);
                    return DEC_ERR;
                }
            } else if (!from_audio && p->stream_index == D->subidx && D->scc) {
                sub_decode(D, p);
            }
            av_packet_unref(p);
        }
    }
    r = D->flushing ? AVERROR_EOF : AVERROR(EAGAIN);
    if (D->cc) {
        while ((r = avcodec_receive_frame(D->cc, D->frm)) == 0) {
            D->errors = 0;
            int c = video_audio_frame(D, D->frm);
            av_frame_unref(D->frm);
            if (c < 0) {
                snprintf(err, errn, "unsupported sample format");
                return DEC_ERR;
            }
        }
    }
    if (D->flushing && r != AVERROR(EAGAIN)) { /* the sound decoder is drained */
        int before = D->nout;
        dec_drain_resampler(D);
        D->apos += (double)(D->nout - before) / D->out_rate;
        pad_to(D, D->vmax); /* sound shorter than the picture */
        D->eof = 1;
    }
    return D->nout;
}

/* the entry of the file's table of pictures at ts (flags as in av_seek_frame), or NULL */
static const AVIndexEntry *index_at(AVStream *st, int64_t ts, int flags)
{
#if LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(58, 78, 100)
    return avformat_index_get_entry_from_timestamp(st, ts, flags);
#else
    int i = av_index_search_timestamp(st, ts, flags);
    return i >= 0 && i < st->nb_index_entries ? &st->index_entries[i] : NULL;
#endif
}

/* Where a skip to pos in a video really goes. Everything from the key picture
 * before pos has to be decoded first, and these can be 10 s apart: seconds of
 * waiting on a slow decoder. A key picture close enough (slack, seconds) is
 * shown at once. Without one, or without a table of them, it stays pos. */
static double key_near(const dec_t *D, double pos, double slack)
{
    AVStream *st = D->fmt->streams[D->vidx];
    int64_t ts = (int64_t)((pos + D->t0) / av_q2d(st->time_base));
    const AVIndexEntry *a = index_at(st, ts, AVSEEK_FLAG_BACKWARD);
    const AVIndexEntry *b = index_at(st, ts, 0);
    /* MP4 has the times of decoding there: a key picture is shown that many pictures later */
    double fps = av_q2d(st->avg_frame_rate), late = fps > 1 ? MAX(st->codecpar->video_delay, 0) / fps : 0;
    double ta = a ? ts_sec(a->timestamp, st->time_base, D->t0) + late : -1e9;
    double tb = b ? ts_sec(b->timestamp, st->time_base, D->t0) + late : 1e9;
    if (ta > pos)
        ta = -1e9;
    if (pos - ta < KEY_CLOSE)
        return pos; /* decoded in a moment */
    double t = pos - ta <= tb - pos ? ta : tb;
    return fabs(t - pos) <= slack && t >= 0 ? t : pos;
}

/* exact seek: from the keyframe before pos; video.c and the sound trimming
 * drop what lies before pos */
static void dec_seek_video(dec_t *D, double pos)
{
    /* 2 ms more: a position that is a key picture's own time finds that one in spite of rounding */
    int64_t ts = (int64_t)((pos + D->t0 + 0.002) * AV_TIME_BASE);
    if (avformat_seek_file(D->fmt, -1, INT64_MIN, ts, ts, 0) < 0)
        av_seek_frame(D->fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
    if (D->afmt) {
        int64_t ats = (int64_t)((pos + D->at0) * AV_TIME_BASE);
        if (avformat_seek_file(D->afmt, -1, INT64_MIN, ats, ats, 0) < 0)
            av_seek_frame(D->afmt, -1, ats, AVSEEK_FLAG_BACKWARD);
    }
    D->v_eof = D->a_eof = 0;
    if (D->cc)
        avcodec_flush_buffers(D->cc);
    if (D->scc)
        avcodec_flush_buffers(D->scc);
    swr_free(&D->swr);
    D->in_fmt = -1;
    D->flushing = D->eof = D->errors = 0;
    D->apos = D->vmax = pos;
    D->resync = 1;
}

static void dec_seek(dec_t *D, double pos)
{
    if (D->video) {
        dec_seek_video(D, pos);
        return;
    }
    if (!D->fmt)
        return;
    int64_t ts = (int64_t)(pos * AV_TIME_BASE);
    if (D->fmt->start_time != AV_NOPTS_VALUE && D->fmt->start_time > 0)
        ts += D->fmt->start_time;
    if (avformat_seek_file(D->fmt, -1, INT64_MIN, ts, INT64_MAX, 0) < 0)
        av_seek_frame(D->fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(D->cc);
    swr_free(&D->swr);
    D->in_fmt = -1;
    D->flushing = D->eof = D->errors = 0;
}

/* ------------------------------------------------------------------ */
/* shared engine state                                                  */
/* ------------------------------------------------------------------ */

static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    pthread_t dec_thr, out_thr;
    int started, quit;

    int cmd;
    char *cmd_path;
    double cmd_pos;
    double cmd_slack; /* CMD_SEEK in a video: how far from cmd_pos it may end */
    int cmd_video; /* CMD_PLAY of a video file, with cmd_vopts */
    video_opts_t cmd_vopts;
    uint32_t gen;

    int16_t *ring;
    size_t rd, fill;
    int rate; /* sample rate of the data in the ring */
    int dec_eof;

    int paused;
    int release; /* audio_release_device(): keep the PCM closed */
    double base_pos;
    uint64_t frames_out;
    long delay;
    int64_t upd_us; /* when frames_out/delay were measured (clock interpolation) */
    int64_t skip_at; /* ms: a skip in a video whose sound has not come yet (0: none) */
    audio_status_t st;
    media_tracks_t tracks;

    uint32_t *art;
    int art_w, art_h;
    uint32_t art_serial;

    audio_output_t out;
    int out_changed;
    int gain_q15;
    float gain_f;
    int vol, vol_muted;
    float boost; /* > 1: for a small loudspeaker, see loud.h */

    int eq_on, eq_dirty;
    int eq_gains[EQ_BANDS];

    int evfd;
    unsigned events;
} A = {
    .lk = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
    .evfd = -1,
    .gain_q15 = 32768,
    .gain_f = 1.0f,
    .vol = 100,
    .boost = 1.0f,
    .rate = 44100,
};

/* a newer command waits: a slow open (YouTube) is given up */
static int dec_cancel(void)
{
    int c = __atomic_load_n(&A.cmd, __ATOMIC_RELAXED);
    return c == CMD_PLAY || c == CMD_STOP || c == CMD_CAPTURE || A.quit;
}

static void notify(unsigned ev) /* locked */
{
    A.events |= ev;
    uint64_t one = 1;
    if (A.evfd >= 0 && write(A.evfd, &one, sizeof one) < 0) {
        /* counter overflow is harmless: the fd is already readable */
    }
}

static int64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void ring_flush(void) /* locked */
{
    A.rd = A.fill = 0;
    A.dec_eof = 0;
    A.frames_out = 0;
    A.delay = 0;
    A.upd_us = 0;
    A.gen++;
    pthread_cond_broadcast(&A.cv);
}

static void cond_wait_ms(int ms) /* locked */
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(&A.cv, &A.lk, &ts);
}

static int ring_push(const int16_t *src, int n, uint32_t g) /* locked */
{
    while (n > 0) {
        while (!A.quit && A.gen == g && A.fill >= RING_FRAMES)
            pthread_cond_wait(&A.cv, &A.lk);
        if (A.quit || A.gen != g)
            return -1;
        size_t wr = (A.rd + A.fill) % RING_FRAMES;
        size_t chunk = MIN((size_t)n, RING_FRAMES - A.fill);
        chunk = MIN(chunk, RING_FRAMES - wr);
        memcpy(A.ring + wr * 2, src, chunk * 2 * sizeof(int16_t));
        A.fill += chunk;
        src += chunk * 2;
        n -= (int)chunk;
        pthread_cond_broadcast(&A.cv);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* decoder thread                                                       */
/* ------------------------------------------------------------------ */

static void *dec_main(void *arg)
{
    (void)arg;
    dec_t D;
    memset(&D, 0, sizeof D);
    D.in_fmt = -1;
    D.pkt = av_packet_alloc();
    D.frm = av_frame_alloc();
    char err[128];
    snd_pcm_t *cap = NULL; /* live capture source (Bluetooth from a phone) */
    int16_t *capbuf = xmalloc(CHUNK_FRAMES * 2 * sizeof(int16_t));

    pthread_mutex_lock(&A.lk);
    while (!A.quit) {
        if (A.cmd != CMD_NONE) {
            int cmd = A.cmd;
            char *path = A.cmd_path;
            double pos = A.cmd_pos, slack = A.cmd_slack;
            uint32_t cmd_gen = A.gen;
            int vmode = A.cmd_video;
            video_opts_t vo = A.cmd_vopts;
            A.cmd = CMD_NONE;
            A.cmd_path = NULL;
            pthread_mutex_unlock(&A.lk);

            if (cap && cmd != CMD_SEEK) {
                snd_pcm_close(cap);
                cap = NULL;
            }
            if (cmd == CMD_CAPTURE) {
                dec_close(&D);
                int rate = 0;
                err[0] = 0;
                snd_pcm_t *c = capture_open(path, &rate, err, sizeof err);
                pthread_mutex_lock(&A.lk);
                if (A.cmd == CMD_PLAY || A.cmd == CMD_STOP || A.cmd == CMD_CAPTURE) {
                    if (c)
                        snd_pcm_close(c);
                } else if (!c) {
                    LOG("audio: cannot capture from %s: %s", path, err);
                    A.st.state = AS_ERROR;
                    str_copy(A.st.error, sizeof A.st.error, err);
                    notify(AEV_ERROR);
                } else {
                    cap = c;
                    A.rate = rate;
                    A.st.rate = A.st.out_rate = rate;
                    A.st.channels = 2;
                    A.st.state = A.paused ? AS_PAUSED : AS_PLAYING;
                    A.base_pos = 0;
                    A.frames_out = 0;
                    LOG("audio: live capture from %s at %d Hz", path, rate);
                    notify(AEV_META);
                }
            } else if (cmd == CMD_PLAY) {
                dec_close(&D);
                open_info_t oi;
                media_tracks_t tr;
                memset(&tr, 0, sizeof tr);
                err[0] = 0;
                int r = dec_open(&D, path, &oi, err, sizeof err, vmode ? &vo : NULL, &tr);
                if (r == 0 && pos > 0.25)
                    dec_seek(&D, pos);
                pthread_mutex_lock(&A.lk);
                if (A.cmd == CMD_PLAY || A.cmd == CMD_STOP || A.cmd == CMD_CAPTURE) { /* superseded */
                    free(oi.art);
                    dec_close(&D);
                } else if (r < 0) {
                    LOG("audio: cannot open %s: %s", path, err);
                    A.st.state = AS_ERROR;
                    str_copy(A.st.error, sizeof A.st.error, err);
                    notify(AEV_ERROR);
                } else {
                    A.rate = D.out_rate;
                    str_copy(A.st.title, sizeof A.st.title, oi.tags.title);
                    str_copy(A.st.artist, sizeof A.st.artist, oi.tags.artist);
                    str_copy(A.st.album, sizeof A.st.album, oi.tags.album);
                    str_copy(A.st.codec, sizeof A.st.codec, oi.codec);
                    A.st.dur = oi.dur;
                    A.st.rate = oi.rate;
                    A.st.out_rate = D.out_rate;
                    A.st.channels = oi.channels;
                    A.st.bitrate = oi.bitrate;
                    A.st.state = A.paused ? AS_PAUSED : AS_PLAYING;
                    if (A.cmd != CMD_SEEK)
                        A.base_pos = pos > 0.25 ? pos : 0;
                    A.frames_out = 0;
                    free(A.art);
                    A.art = oi.art;
                    A.art_w = oi.art_w;
                    A.art_h = oi.art_h;
                    A.art_serial = A.st.serial;
                    if (D.video) {
                        AVStream *vs = D.fmt->streams[D.vidx];
                        AVRational fr = vs->avg_frame_rate.num > 0 && vs->avg_frame_rate.den > 0
                                            ? vs->avg_frame_rate
                                            : vs->r_frame_rate;
                        double drop = A.cmd == CMD_SEEK ? A.cmd_pos : pos > 0.25 ? pos : 0;
                        A.tracks = tr;
                        video_begin(vs->codecpar, vs->time_base.num, vs->time_base.den, D.t0,
                                    fr.num > 0 && fr.den > 0 ? av_q2d(fr) : 0, media_stream_rotation(vs), A.gen,
                                    drop, vo.hw);
                    }
                    notify(AEV_META);
                }
            } else if (cmd == CMD_STOP) {
                dec_close(&D);
                pthread_mutex_lock(&A.lk);
            } else if (cmd == CMD_SEEK) {
                double to = D.fmt && D.video ? key_near(&D, pos, slack) : pos;
                if (D.fmt)
                    dec_seek(&D, to);
                pthread_mutex_lock(&A.lk);
                if (to != pos && A.gen == cmd_gen && A.cmd == CMD_NONE) { /* nothing was fed yet */
                    A.base_pos = to;
                    video_start_at(A.gen, to);
                }
            } else {
                pthread_mutex_lock(&A.lk);
            }
            free(path);
            pthread_cond_broadcast(&A.cv);
            continue;
        }

        if (cap && (A.st.state == AS_PLAYING || A.st.state == AS_PAUSED)) {
            uint32_t g = A.gen;
            pthread_mutex_unlock(&A.lk);
            snd_pcm_sframes_t n = 0;
            int w = snd_pcm_wait(cap, 100);
            if (w > 0)
                n = snd_pcm_readi(cap, capbuf, CHUNK_FRAMES);
            else if (w < 0)
                n = w;
            if (n == -EPIPE || n == -ESTRPIPE || n == -EINTR) {
                snd_pcm_recover(cap, (int)n, 1);
                snd_pcm_start(cap);
                n = 0;
            } else if (n == -EAGAIN) {
                n = 0;
            }
            pthread_mutex_lock(&A.lk);
            if (A.gen != g || A.cmd != CMD_NONE)
                continue;
            if (n < 0) { /* sender went away */
                LOG("audio: live stream ended (%s)", snd_strerror((int)n));
                snd_pcm_close(cap);
                cap = NULL;
                A.st.state = AS_STOPPED;
                notify(AEV_LIVE_END);
                continue;
            }
            /* keep latency low: drop audio when the sender's clock runs ahead */
            if (n > 0 && A.fill + (size_t)n <= (size_t)(A.rate * LIVE_MAX_SEC))
                ring_push(capbuf, (int)n, g);
            continue;
        }

        if (D.fmt && !A.dec_eof && (A.st.state == AS_PLAYING || A.st.state == AS_PAUSED)) {
            if (RING_FRAMES - A.fill < LOW_WATER) {
                pthread_cond_wait(&A.cv, &A.lk);
                continue;
            }
            uint32_t g = A.gen;
            D.gen = g;
            pthread_mutex_unlock(&A.lk);
            err[0] = 0;
            int n = dec_step(&D, err, sizeof err);
            pthread_mutex_lock(&A.lk);
            if (A.gen != g || A.cmd != CMD_NONE)
                continue; /* stale: a seek/stop/play arrived while decoding */
            if (n > 0 && ring_push(D.cvt, n, g) < 0)
                continue;
            if (n == DEC_ERR) {
                LOG("audio: playback error: %s", err);
                dec_close(&D);
                A.st.state = AS_ERROR;
                str_copy(A.st.error, sizeof A.st.error, err[0] ? err : "read error");
                notify(AEV_ERROR);
                continue;
            }
            if (D.eof) {
                A.dec_eof = 1;
                pthread_cond_broadcast(&A.cv);
            }
            continue;
        }
        pthread_cond_wait(&A.cv, &A.lk);
    }
    pthread_mutex_unlock(&A.lk);
    if (cap)
        snd_pcm_close(cap);
    free(capbuf);
    dec_close(&D);
    av_packet_free(&D.pkt);
    av_frame_free(&D.frm);
    free(D.cvt);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* output thread                                                      */
/* ------------------------------------------------------------------ */

/* Bluetooth headphones on a phone: its helper (bsp-bt) takes 16 bit stereo at
 * 44.1 kHz on a socket, as fast as it plays. Used in place of an ALSA PCM: the
 * po_ functions go to one or the other. */
static struct { int fd; struct SwrContext *swr; int rate; int16_t *b; int cap; int64_t at; } bto = { .fd = -1 };
#define BTP ((snd_pcm_t *)(void *)&bto)
#define BT_OUT "bspbt"
#define BT_RATE 44100
#define BT_DELAY 0.22 /* seconds from the helper to the ear: about what the headphones keep */

static int bto_connect(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path + 1, "bspbt-pcm", 9);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0), sz = 8192;
    struct timeval tv = { 2, 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 10)) < 0) {
        if (fd >= 0)
            close(fd);
        return -1;
    }
    bto.fd = fd;
    return 0;
}

static snd_pcm_t *bto_open(int rate)
{
    tm_layout_t st;
    layout_stereo(&st);
    bto.rate = rate;
    swr_free(&bto.swr);
    if (rate != BT_RATE && !(bto.swr = swr_create(&st, AV_SAMPLE_FMT_S16, rate, BT_RATE)))
        return NULL;
    return bto_connect() == 0 ? BTP : NULL;
}

static snd_pcm_sframes_t bto_write(const int16_t *p, snd_pcm_uframes_t n)
{
    if (bto.fd < 0 && bto_connect() < 0)
        return -EIO;
    const uint8_t *b = (const uint8_t *)p;
    size_t z = n * 4;
    if (bto.swr) {
        int out = (int)av_rescale_rnd(swr_get_delay(bto.swr, bto.rate) + (int64_t)n, BT_RATE, bto.rate, AV_ROUND_UP) + 8;
        if (out > bto.cap)
            bto.b = xrealloc(bto.b, (size_t)(bto.cap = out + 256) * 4);
        uint8_t *o[1] = { (uint8_t *)bto.b };
        const uint8_t *in[1] = { (const uint8_t *)p };
        int k = swr_convert(bto.swr, o, bto.cap, in, (int)n);
        if (k < 0)
            return -EIO;
        b = o[0];
        z = (size_t)k * 4;
    }
    while (z > 0) {
        ssize_t w = send(bto.fd, b, z, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0) {
            close(bto.fd);
            bto.fd = -1;
            return -EIO;
        }
        b += w;
        z -= (size_t)w;
    }
    bto.at = now_ms();
    return (snd_pcm_sframes_t)n;
}

static int po_close(snd_pcm_t *p)
{
    if (p != BTP)
        return snd_pcm_close(p);
    if (bto.fd >= 0)
        close(bto.fd);
    bto.fd = -1;
    swr_free(&bto.swr);
    return 0;
}
static int po_drop(snd_pcm_t *p) /* what is on its way there is forgotten with the connection */
{
    if (p != BTP)
        return snd_pcm_drop(p);
    if (bto.fd >= 0)
        close(bto.fd);
    bto.fd = -1;
    bto.at = 0;
    return 0;
}
static int po_prepare(snd_pcm_t *p) { return p == BTP ? 0 : snd_pcm_prepare(p); }
static int po_drain(snd_pcm_t *p)
{
    if (p != BTP)
        return snd_pcm_drain(p);
    usleep((unsigned)((BT_DELAY + 0.1) * 1e6));
    return 0;
}
static int po_pause(snd_pcm_t *p, int on) { return p == BTP ? -ENOSYS : snd_pcm_pause(p, on); }
static snd_pcm_sframes_t po_writei(snd_pcm_t *p, const void *b, snd_pcm_uframes_t n)
{
    return p == BTP ? bto_write(b, n) : snd_pcm_writei(p, b, n);
}
static snd_pcm_state_t po_state(snd_pcm_t *p)
{
    return p != BTP ? snd_pcm_state(p) : bto.at ? SND_PCM_STATE_RUNNING : SND_PCM_STATE_PREPARED;
}
static int po_recover(snd_pcm_t *p, int e, int quiet) { return p == BTP ? e : snd_pcm_recover(p, e, quiet); }
static int po_delay(snd_pcm_t *p, snd_pcm_sframes_t *d)
{
    if (p != BTP)
        return snd_pcm_delay(p, d);
    int q = 0;
    if (bto.fd < 0 || ioctl(bto.fd, TIOCOUTQ, &q) < 0)
        q = 0;
    *d = (snd_pcm_sframes_t)((q / 4.0 / BT_RATE + BT_DELAY) * bto.rate);
    return 0;
}

static snd_pcm_t *pcm_open_output(const audio_output_t *o, int rate, int latency_us, char *used, size_t usedn)
{
    const char *cands[4];
    int nc = 0;
    for (int i = 0; i < 3; i++)
        if (o->pcm[i][0])
            cands[nc++] = o->pcm[i];
    cands[nc++] = "default";
    for (int i = 0; i < nc; i++) {
        snd_pcm_t *p = NULL;
        if (!strcmp(cands[i], BT_OUT)) {
            if (!(p = bto_open(rate)))
                continue;
            str_copy(used, usedn, cands[i]);
            return p;
        }
        if (snd_pcm_open(&p, cands[i], SND_PCM_STREAM_PLAYBACK, 0) < 0)
            continue;
        if (snd_pcm_set_params(p, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2,
                               (unsigned)rate, 1, (unsigned)latency_us) < 0) {
            snd_pcm_close(p);
            continue;
        }
        str_copy(used, usedn, cands[i]);
        return p;
    }
    return NULL;
}

/* The sound driver of the Galaxy Grand Duos (Broadcom CAPH, Linux 3.0) plays on
 * only when every write is exactly one period: with smaller ones it stops after
 * the first full buffer, without an error. Returns the period to write at once,
 * 0 = any size will do. */
static size_t pcm_whole_blocks(snd_pcm_t *p)
{
    if (p == BTP)
        return 0;
    snd_pcm_info_t *info;
    snd_pcm_info_alloca(&info);
    char *name = NULL;
    size_t block = 0;
    if (snd_pcm_info(p, info) == 0 && snd_pcm_info_get_card(info) >= 0 &&
        snd_card_get_name(snd_pcm_info_get_card(info), &name) == 0 && name && !strcmp(name, "Broadcom ALSA")) {
        snd_pcm_uframes_t b = 0, per = 0;
        if (snd_pcm_get_params(p, &b, &per) == 0)
            block = per;
    }
    free(name);
    return block;
}

/* A video starts with its picture: after a skip the decoder needs up to some
 * seconds to get there, and the sound (the clock of the pictures) waits. */
static int sound_waits(uint32_t *gen, int64_t *since) /* locked; since < 0: this skip is over */
{
    int64_t now = now_ms();
    if (*gen != A.gen || !*since) {
        *gen = A.gen;
        *since = now;
    }
    if (!A.st.video || *since < 0)
        return 0;
    if (video_first_pending(A.gen, A.fill + LOW_WATER >= RING_FRAMES) && now - *since < HOLD_MAX_MS)
        return 1;
    *since = -1;
    return 0;
}

static void *out_main(void *arg)
{
    (void)arg;
    snd_pcm_t *pcm = NULL;
    int pcm_rate = 0, pcm_paused = 0, reported = 0, pcm_game = 0;
    uint32_t seen_gen = 0;
    int64_t retry_at = 0;
    uint32_t wait_gen = 0;
    int64_t wait_since = 0;
    size_t block = 0, bufn = CHUNK_FRAMES; /* see pcm_whole_blocks() */
    int16_t *buf = xmalloc(bufn * 2 * sizeof(int16_t));
    eq_state_t eq;
    loud_t loud;
    loud_reset(&loud);
    memset(&eq, 0, sizeof eq);
    int eq_on = 0;

    /* modest real-time priority: keeps audio smooth while the UI redraws */
    struct sched_param sp = { .sched_priority = 10 };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    pthread_mutex_lock(&A.lk);
    while (!A.quit) {
        if (A.out_changed) {
            A.out_changed = 0;
            if (pcm) {
                po_close(pcm);
                pcm = NULL;
            }
            retry_at = 0;
            reported = 0;
        }
        if (A.release) { /* another program has the sound card */
            if (pcm) {
                po_close(pcm);
                pcm = NULL;
                pcm_paused = 0;
            }
            pthread_cond_wait(&A.cv, &A.lk);
            continue;
        }
        if (seen_gen != A.gen) {
            seen_gen = A.gen;
            if (pcm) {
                po_drop(pcm);
                po_prepare(pcm);
            }
            pcm_paused = 0;
            eq_reset(&eq); /* no ringing from the previous position */
            loud_reset(&loud);
        }

        int playing = A.st.state == AS_PLAYING && !A.paused;
        if (playing && A.fill > 0 && sound_waits(&wait_gen, &wait_since)) {
            cond_wait_ms(10);
            continue;
        }
        if (!playing || A.fill == 0) {
            if (playing && A.dec_eof && A.fill == 0) {
                /* end of track: let ALSA play out its buffer, then report */
                uint32_t g = A.gen;
                A.dec_eof = 0;
                pthread_mutex_unlock(&A.lk);
                if (pcm) {
                    if (block) { /* draining never ends there: silence pushes the rest out */
                        memset(buf, 0, block * 2 * sizeof(int16_t));
                        for (int i = 0; i < 2; i++)
                            if (po_writei(pcm, buf, block) < 0)
                                break;
                        po_drop(pcm);
                    } else {
                        po_drain(pcm);
                    }
                    po_prepare(pcm);
                }
                pthread_mutex_lock(&A.lk);
                if (g == A.gen && A.st.state == AS_PLAYING) {
                    A.st.state = AS_STOPPED;
                    notify(AEV_TRACK_END);
                }
                continue;
            }
            if (!playing && pcm && !pcm_paused && po_state(pcm) == SND_PCM_STATE_RUNNING) {
                if (!block && po_pause(pcm, 1) == 0) { /* that driver does not go on after a pause */
                    pcm_paused = 1;
                } else {
                    po_drop(pcm);
                    po_prepare(pcm);
                }
            }
            pthread_cond_wait(&A.cv, &A.lk);
            continue;
        }

        int game = A.st.live == LIVE_GAME;
        if (!pcm || pcm_rate != A.rate || pcm_game != game) {
            if (pcm) {
                po_close(pcm);
                pcm = NULL;
            }
            int64_t now = now_ms();
            if (now < retry_at) {
                cond_wait_ms((int)(retry_at - now));
                continue;
            }
            audio_output_t o = A.out;
            int rate = A.rate;
            pthread_mutex_unlock(&A.lk);
            char used[96] = "";
            snd_pcm_t *p = pcm_open_output(&o, rate, game ? PCM_LATENCY_GAME : PCM_LATENCY, used, sizeof used);
            pthread_mutex_lock(&A.lk);
            if (!p) {
                retry_at = now_ms() + 2000;
                A.st.device_ok = 0;
                if (!reported) {
                    reported = 1;
                    LOG("audio: no usable ALSA output (%s)", o.label[0] ? o.label : "default");
                    notify(AEV_DEVICE);
                }
                continue;
            }
            pcm = p;
            pcm_rate = rate;
            pcm_game = game;
            pcm_paused = 0;
            reported = 0;
            seen_gen = A.gen;
            A.st.device_ok = 1;
            str_copy(A.st.device, sizeof A.st.device, used);
            block = pcm_whole_blocks(p);
            if (block > bufn) {
                bufn = block;
                buf = xrealloc(buf, bufn * 2 * sizeof(int16_t));
            }
            LOG("audio: opened '%s' at %d Hz", used, rate);
            if (block)
                LOG("audio: writes blocks of %d frames", (int)block);
            notify(AEV_DEVICE);
            continue;
        }

        if (pcm_paused) {
            if (po_pause(pcm, 0) < 0)
                po_prepare(pcm);
            pcm_paused = 0;
        }

        if (block && A.fill < block && !A.dec_eof) { /* not a whole one yet */
            cond_wait_ms(10);
            continue;
        }
        size_t n = MIN(A.fill, block ? block : (size_t)CHUNK_FRAMES), out = n;
        if (block) {
            size_t n1 = MIN(n, RING_FRAMES - A.rd);
            memcpy(buf, A.ring + A.rd * 2, n1 * 2 * sizeof(int16_t));
            memcpy(buf + n1 * 2, A.ring, (n - n1) * 2 * sizeof(int16_t));
            memset(buf + n * 2, 0, (block - n) * 2 * sizeof(int16_t)); /* the end of a track */
            out = block;
        } else {
            n = out = MIN(n, RING_FRAMES - A.rd);
            memcpy(buf, A.ring + A.rd * 2, n * 2 * sizeof(int16_t));
        }
        A.rd = (A.rd + n) % RING_FRAMES;
        A.fill -= n;
        pthread_cond_broadcast(&A.cv);
        uint32_t g = A.gen;
        int gain = A.gain_q15;
        float gain_f = A.gain_f, boost = A.boost;
        if (A.eq_dirty || eq.rate != pcm_rate) {
            A.eq_dirty = 0;
            eq_on = A.eq_on;
            eq_design(&eq, A.eq_gains, pcm_rate);
        }
        pthread_mutex_unlock(&A.lk);

        if (eq_on && eq.any)
            eq_process(&eq, buf, n, gain_f); /* equalizer + volume in one pass */
        else if (gain < 32768)
            for (size_t i = 0; i < n * 2; i++)
                buf[i] = (int16_t)((buf[i] * gain) >> 15);
        if (boost > 1.0f)
            loud_process(&loud, buf, out, boost);

        int fatal = 0;
        int16_t *p = buf;
        snd_pcm_sframes_t left = (snd_pcm_sframes_t)out;
        while (left > 0) {
            snd_pcm_sframes_t w = po_writei(pcm, p, (snd_pcm_uframes_t)left);
            if (w == -EAGAIN)
                continue;
            if (w < 0) {
                if (po_recover(pcm, (int)w, 1) < 0) {
                    fatal = 1;
                    break;
                }
                continue;
            }
            p += w * 2;
            left -= w;
        }
        snd_pcm_sframes_t d = 0;
        if (!fatal && po_delay(pcm, &d) < 0)
            d = 0;

        pthread_mutex_lock(&A.lk);
        if (fatal) { /* e.g. USB DAC unplugged: reopen (falls back to default) */
            LOG("audio: output failed, reopening");
            po_close(pcm);
            pcm = NULL;
            retry_at = now_ms() + 1000;
            A.st.device_ok = 0;
            notify(AEV_DEVICE);
        }
        if (g == A.gen) {
            if (A.skip_at) {
                LOG("audio: sound goes on %d ms after the skip", (int)(now_ms() - A.skip_at));
                A.skip_at = 0;
            }
            A.frames_out += n - MIN(n, (size_t)(left > 0 ? left : 0));
            A.delay = (long)d;
            A.upd_us = now_us();
        }
    }
    pthread_mutex_unlock(&A.lk);
    if (pcm) {
        po_drop(pcm);
        po_close(pcm);
    }
    free(buf);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* public API                                                           */
/* ------------------------------------------------------------------ */

int audio_init(void)
{
    media_init();
    A.evfd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    A.ring = xcalloc((size_t)RING_FRAMES * 2, sizeof(int16_t));
    A.quit = 0;
    if (pthread_create(&A.dec_thr, NULL, dec_main, NULL) != 0)
        return -1;
    if (pthread_create(&A.out_thr, NULL, out_main, NULL) != 0)
        return -1;
    A.started = 1;
    return 0;
}

void audio_shutdown(void)
{
    if (!A.started)
        return;
    pthread_mutex_lock(&A.lk);
    video_close(); /* unblocks a decoder waiting for room in the picture queue */
    A.quit = 1;
    A.gen++;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
    pthread_join(A.dec_thr, NULL);
    pthread_join(A.out_thr, NULL);
    A.started = 0;
}

static void play_cmd(const char *path, double start, int paused, const video_opts_t *vo)
{
    pthread_mutex_lock(&A.lk);
    free(A.cmd_path);
    A.cmd_path = xstrdup(path);
    A.cmd = CMD_PLAY;
    A.cmd_pos = start > 0 ? start : 0;
    A.cmd_video = vo != NULL;
    if (vo)
        A.cmd_vopts = *vo;
    A.paused = paused;
    ring_flush();
    video_close();
    A.st.serial++;
    A.st.state = AS_LOADING;
    str_copy(A.st.path, sizeof A.st.path, path);
    A.st.title[0] = A.st.artist[0] = A.st.album[0] = A.st.codec[0] = A.st.error[0] = 0;
    A.st.dur = 0;
    A.st.rate = A.st.channels = A.st.bitrate = 0;
    A.st.live = 0;
    A.st.video = vo != NULL;
    memset(&A.tracks, 0, sizeof A.tracks);
    A.tracks.cur_audio = A.tracks.cur_sub = -1;
    A.base_pos = A.cmd_pos;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_play(const char *path, double start, int paused)
{
    play_cmd(path, start, paused, NULL);
}

void audio_play_video(const char *path, double start, int paused, const video_opts_t *o)
{
    video_opts_t d = { -1, -1, 1 };
    play_cmd(path, start, paused, o ? o : &d);
}

void audio_get_tracks(media_tracks_t *t)
{
    pthread_mutex_lock(&A.lk);
    *t = A.tracks;
    pthread_mutex_unlock(&A.lk);
}

void audio_play_capture(const char *pcm, const char *label, const char *codec, int kind)
{
    pthread_mutex_lock(&A.lk);
    free(A.cmd_path);
    A.cmd_path = xstrdup(pcm);
    A.cmd = CMD_CAPTURE;
    A.cmd_pos = 0;
    A.paused = 0;
    ring_flush();
    video_close();
    A.st.video = 0;
    A.st.serial++;
    A.st.state = AS_LOADING;
    A.st.live = kind;
    str_copy(A.st.path, sizeof A.st.path, pcm);
    str_copy(A.st.title, sizeof A.st.title, label);
    A.st.artist[0] = A.st.album[0] = A.st.error[0] = 0;
    str_copy(A.st.codec, sizeof A.st.codec, codec);
    A.st.dur = 0;
    A.st.rate = A.st.channels = A.st.bitrate = 0;
    A.base_pos = 0;
    free(A.art);
    A.art = NULL;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_play_push(int rate, const char *label)
{
    pthread_mutex_lock(&A.lk);
    free(A.cmd_path);
    A.cmd_path = NULL;
    A.cmd = CMD_STOP; /* the decoder thread closes the file or capture it had */
    ring_flush();
    video_close();
    A.paused = 0;
    A.rate = rate > 0 ? rate : 48000;
    A.st.video = 0;
    A.st.serial++;
    A.st.state = AS_PLAYING;
    A.st.live = LIVE_GAME;
    A.st.path[0] = 0;
    str_copy(A.st.title, sizeof A.st.title, label);
    A.st.artist[0] = A.st.album[0] = A.st.error[0] = 0;
    str_copy(A.st.codec, sizeof A.st.codec, "Game sound");
    A.st.dur = 0;
    A.st.rate = A.st.out_rate = A.rate;
    A.st.channels = 2;
    A.st.bitrate = 0;
    A.base_pos = 0;
    free(A.art);
    A.art = NULL;
    notify(AEV_META);
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

int audio_push(const int16_t *frames, int n, int max_ms)
{
    pthread_mutex_lock(&A.lk);
    if (A.st.live != LIVE_GAME || A.st.state != AS_PLAYING || A.rate <= 0) {
        pthread_mutex_unlock(&A.lk);
        return -1;
    }
    size_t lim = MIN((size_t)RING_FRAMES, (size_t)A.rate * (size_t)MAX(max_ms, 10) / 1000);
    while (n > 0 && A.fill < lim) {
        size_t wr = (A.rd + A.fill) % RING_FRAMES;
        size_t chunk = MIN((size_t)n, lim - A.fill);
        chunk = MIN(chunk, RING_FRAMES - wr);
        memcpy(A.ring + wr * 2, frames, chunk * 2 * sizeof(int16_t));
        A.fill += chunk;
        frames += chunk * 2;
        n -= (int)chunk;
    }
    int ms = (int)(A.fill * 1000 / (size_t)A.rate);
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
    return ms;
}

void audio_stop(void)
{
    pthread_mutex_lock(&A.lk);
    free(A.cmd_path);
    A.cmd_path = NULL;
    A.cmd = CMD_STOP;
    ring_flush();
    video_close();
    A.st.state = AS_STOPPED;
    A.st.live = 0;
    A.st.video = 0;
    A.paused = 0;
    A.base_pos = 0;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_set_paused(int paused)
{
    pthread_mutex_lock(&A.lk);
    A.paused = paused;
    if (paused && A.st.state == AS_PLAYING)
        A.st.state = AS_PAUSED;
    else if (!paused && A.st.state == AS_PAUSED)
        A.st.state = AS_PLAYING;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_release_device(int on)
{
    pthread_mutex_lock(&A.lk);
    A.release = on;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_seek(double pos)
{
    pthread_mutex_lock(&A.lk);
    if (A.st.live) { /* a live stream cannot be seeked */
        pthread_mutex_unlock(&A.lk);
        return;
    }
    if (A.st.dur > 0 && pos > A.st.dur - 1)
        pos = A.st.dur - 1;
    if (pos < 0)
        pos = 0;
    if (A.cmd == CMD_PLAY) {
        A.cmd_pos = pos;
        A.base_pos = pos;
    } else if (A.st.state == AS_PLAYING || A.st.state == AS_PAUSED ||
               A.st.state == AS_LOADING) {
        double from = A.base_pos;
        if (A.rate > 0 && (long)A.frames_out > A.delay)
            from += (double)((long)A.frames_out - A.delay) / A.rate;
        A.cmd = CMD_SEEK;
        A.cmd_pos = pos;
        A.cmd_slack = MIN(fabs(pos - from) * 0.1, KEY_SLACK_MAX); /* 1 s for 10 s: it must not end where it began */
        ring_flush();
        A.skip_at = 0;
        if (A.st.video) {
            video_flush(A.gen, pos);
            A.skip_at = now_ms();
        }
        A.base_pos = pos;
    }
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_set_volume(int volume, int muted)
{
    /* cubic curve: perceptually even steps, -60 dB at 10 % */
    double v = CLAMP(volume, 0, 100) / 100.0;
    pthread_mutex_lock(&A.lk);
    A.vol = volume;
    A.vol_muted = muted;
    /* a phone's loudspeaker is small: the low steps would hardly be heard */
    int g = muted ? 0 : (int)(v * v * (A.boost > 1.0f ? 1.0 : v) * 32768.0 + 0.5);
    A.gain_q15 = g;
    A.gain_f = g / 32768.0f;
    pthread_mutex_unlock(&A.lk);
}

void audio_set_speaker_boost(float boost)
{
    pthread_mutex_lock(&A.lk);
    int same = A.boost == boost, v = A.vol, m = A.vol_muted;
    A.boost = boost;
    pthread_mutex_unlock(&A.lk);
    if (!same)
        audio_set_volume(v, m);
}

void audio_set_eq(int on, const int *gains_db)
{
    pthread_mutex_lock(&A.lk);
    A.eq_on = on;
    memcpy(A.eq_gains, gains_db, sizeof A.eq_gains);
    A.eq_dirty = 1;
    pthread_mutex_unlock(&A.lk);
}

void audio_set_output(const audio_output_t *o)
{
    pthread_mutex_lock(&A.lk);
    if (o)
        A.out = *o;
    else
        memset(&A.out, 0, sizeof A.out);
    A.out_changed = 1;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_get_status(audio_status_t *st)
{
    pthread_mutex_lock(&A.lk);
    *st = A.st;
    if (A.st.state == AS_PLAYING || A.st.state == AS_PAUSED) {
        double p = A.base_pos;
        if (A.rate > 0) {
            long played = (long)A.frames_out - A.delay;
            if (played > 0)
                p += (double)played / A.rate;
        }
        if (A.st.dur > 0 && p > A.st.dur)
            p = A.st.dur;
        st->pos = p;
    } else if (A.st.state == AS_LOADING) {
        st->pos = A.base_pos;
    }
    pthread_mutex_unlock(&A.lk);
}

double audio_clock(void)
{
    pthread_mutex_lock(&A.lk);
    double p = A.base_pos;
    if ((A.st.state == AS_PLAYING || A.st.state == AS_PAUSED) && A.rate > 0) {
        long played = (long)A.frames_out - A.delay;
        if (played > 0) {
            p += (double)played / A.rate;
            /* Time since the last measurement. The output thread measures
             * after each chunk it has written, but it waits up to a quarter
             * of the sound buffer (50 ms) for room: a limit of one chunk
             * (23 ms) made the clock stand still for the rest of that wait
             * and then jump, and video pictures were shown late. The sound
             * buffer holds much more than this limit, so the sound really
             * goes on for that long. */
            if (A.st.state == AS_PLAYING && !A.paused && A.upd_us) {
                double dt = (now_us() - A.upd_us) / 1e6;
                if (dt > 0)
                    p += MIN(dt, CLOCK_RUN_MAX);
            }
        }
    }
    pthread_mutex_unlock(&A.lk);
    return p;
}

double audio_clock_age(void)
{
    pthread_mutex_lock(&A.lk);
    double ms = A.upd_us ? (double)(now_us() - A.upd_us) / 1000.0 : -1;
    pthread_mutex_unlock(&A.lk);
    return ms;
}

int audio_event_fd(void)
{
    return A.evfd;
}

unsigned audio_take_events(void)
{
    uint64_t v;
    if (A.evfd >= 0 && read(A.evfd, &v, sizeof v) < 0) {
        /* EAGAIN: nothing pending */
    }
    pthread_mutex_lock(&A.lk);
    unsigned ev = A.events;
    A.events = 0;
    pthread_mutex_unlock(&A.lk);
    return ev;
}

int audio_take_art(uint32_t serial, uint32_t **px, int *w, int *h)
{
    int ok = 0;
    pthread_mutex_lock(&A.lk);
    if (A.art && A.art_serial == serial) {
        *px = A.art;
        *w = A.art_w;
        *h = A.art_h;
        A.art = NULL;
        ok = 1;
    }
    pthread_mutex_unlock(&A.lk);
    return ok;
}

/* ------------------------------------------------------------------ */
/* output enumeration                                                   */
/* ------------------------------------------------------------------ */

int audio_list_outputs(audio_output_t *out, int max)
{
    int n = 0;
    int card = -1;
    while (n < max && snd_card_next(&card) == 0 && card >= 0) {
        char hw[16];
        snprintf(hw, sizeof hw, "hw:%d", card);
        snd_ctl_t *ctl;
        if (snd_ctl_open(&ctl, hw, 0) < 0)
            continue;
        snd_ctl_card_info_t *info;
        snd_ctl_card_info_alloca(&info);
        if (snd_ctl_card_info(ctl, info) < 0) {
            snd_ctl_close(ctl);
            continue;
        }
        const char *id = snd_ctl_card_info_get_id(info);
        const char *name = snd_ctl_card_info_get_name(info);
        if (!strcmp(id, "Loopback")) { /* Android Auto sound comes in here: not a speaker */
            snd_ctl_close(ctl);
            continue;
        }
        audio_output_t *o = &out[n];
        memset(o, 0, sizeof *o);
        /* Raspberry Pi: "Headphones"; Orange Pi 5 Plus (ES8388 codec): "Analog" */
        if (strstr(id, "Headphones") || strstr(name, "Headphones") || !strcmp(id, "Analog")) {
            str_copy(o->id, sizeof o->id, "analog");
            str_copy(o->label, sizeof o->label, "3.5 mm headphone jack");
            snprintf(o->pcm[0], sizeof o->pcm[0], "plughw:CARD=%s,DEV=0", id);
            snprintf(o->pcm[1], sizeof o->pcm[1], "sysdefault:CARD=%s", id);
        } else if (strstr(id, "vc4hdmi")) {
            /* vc4 KMS HDMI audio only accepts IEC958 frames: the alsa-lib
             * "hdmi:" PCM (cards/vc4-hdmi.conf) wraps the iec958 plugin. */
            str_copy(o->id, sizeof o->id, "hdmi");
            str_copy(o->label, sizeof o->label, "HDMI");
            snprintf(o->pcm[0], sizeof o->pcm[0], "hdmi:CARD=%s,DEV=0", id);
            snprintf(o->pcm[1], sizeof o->pcm[1], "default:CARD=%s", id);
            snprintf(o->pcm[2], sizeof o->pcm[2], "plughw:CARD=%s,DEV=0", id);
        } else if (strstr(name, "HDMI") || strstr(id, "HDMI")) {
            str_copy(o->id, sizeof o->id, "hdmi");
            str_copy(o->label, sizeof o->label, "HDMI");
            snprintf(o->pcm[0], sizeof o->pcm[0], "plughw:CARD=%s,DEV=0", id);
            snprintf(o->pcm[1], sizeof o->pcm[1], "hdmi:CARD=%s,DEV=0", id);
        } else {
            snprintf(o->id, sizeof o->id, "card:%s", id);
            /* "Broadcom ALSA": the sound part of the Galaxy Grand Duos */
            str_copy(o->label, sizeof o->label, !strcmp(name, "Broadcom ALSA") ? "Phone" : name);
            snprintf(o->pcm[0], sizeof o->pcm[0], "plughw:CARD=%s,DEV=0", id);
            snprintf(o->pcm[1], sizeof o->pcm[1], "default:CARD=%s", id);
        }
        /* a second HDMI port (Orange Pi 5 Plus) gets its own entry */
        int same = 0;
        for (int i = 0; i < n; i++)
            if (!strcmp(out[i].id, o->id) || (!strncmp(out[i].id, "hdmi", 4) && !strncmp(o->id, "hdmi", 4)))
                same++;
        if (same && !strcmp(o->id, "hdmi")) {
            snprintf(o->id, sizeof o->id, "hdmi%d", same + 1);
            snprintf(o->label, sizeof o->label, "HDMI %d", same + 1);
            same = 0;
        }
        if (!same)
            n++;
        snd_ctl_close(ctl);
    }
    if (n < max) {
        audio_output_t *o = &out[n++];
        memset(o, 0, sizeof *o);
        str_copy(o->id, sizeof o->id, "default");
        str_copy(o->label, sizeof o->label, "System default");
        str_copy(o->pcm[0], sizeof o->pcm[0], "default");
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* self test                                                            */
/* ------------------------------------------------------------------ */

int audio_decode_test(const char *path)
{
    media_init();
    dec_t D;
    memset(&D, 0, sizeof D);
    D.in_fmt = -1;
    D.pkt = av_packet_alloc();
    D.frm = av_frame_alloc();
    open_info_t oi;
    char err[128] = "";
    int ret = 1;
    int64_t t0 = now_ms();
    if (dec_open(&D, path, &oi, err, sizeof err, NULL, NULL) < 0) {
        printf("FAIL %s: %s\n", path, err);
        goto out;
    }
    long frames = 0;
    int n;
    while ((n = dec_step(&D, err, sizeof err)) != DEC_EOF) {
        if (n == DEC_ERR) {
            printf("FAIL %s: %s\n", path, err);
            goto out;
        }
        frames += n;
        if (D.eof)
            break;
    }
    double secs = (double)frames / D.out_rate;
    int64_t t1 = now_ms();
    /* seek test: jump to the middle and decode some more */
    long after_seek = 0;
    dec_seek(&D, oi.dur > 2 ? oi.dur / 2 : 0);
    for (int i = 0; i < 50 && !D.eof; i++) {
        n = dec_step(&D, err, sizeof err);
        if (n < 0)
            break;
        after_seek += n;
    }
    double wall = (t1 - t0) / 1000.0;
    printf("OK   %s\n     codec=%s in=%d Hz/%d ch -> out=%d Hz stereo, tag-duration=%.2fs "
           "decoded=%.2fs, speed=%.0fx realtime, seek=%s, art=%s\n"
           "     title='%s' artist='%s' album='%s'\n",
           path, oi.codec, oi.rate, oi.channels, D.out_rate, oi.dur, secs,
           wall > 0.001 ? secs / wall : 9999.0, after_seek > 0 ? "ok" : "FAILED",
           oi.art ? "yes" : "no", oi.tags.title, oi.tags.artist, oi.tags.album);
    ret = (frames > 0 && after_seek > 0) ? 0 : 1;
    free(oi.art);
out:
    dec_close(&D);
    av_packet_free(&D.pkt);
    av_frame_free(&D.frm);
    free(D.cvt);
    return ret;
}
