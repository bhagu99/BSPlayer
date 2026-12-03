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
#include "media.h"
#include "util.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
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

#define DEC_EOF (-1)
#define DEC_ERR (-2)

enum { CMD_NONE, CMD_PLAY, CMD_STOP, CMD_SEEK, CMD_CAPTURE };

#define LIVE_MAX_SEC 0.25 /* latency budget for live (Bluetooth) streams */

/* Opens an ALSA capture PCM (e.g. a bluez-alsa A2DP sink) as S16 stereo.
 * Non-blocking, so a stalled sender can never freeze the decoder thread. */
static snd_pcm_t *capture_open(const char *name, int *rate, char *err, size_t errn)
{
    static const int rates[] = { 44100, 48000 };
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
} dec_t;

typedef struct {
    media_info_t tags;
    char codec[32];
    double dur;
    int rate, channels, bitrate;
    uint32_t *art;
    int art_w, art_h;
} open_info_t;

static int pick_out_rate(int in)
{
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
    avformat_close_input(&D->fmt);
    layout_uninit(&D->in_layout);
    D->in_rate = 0;
    D->in_fmt = -1;
    D->flushing = D->eof = D->errors = 0;
    D->nout = 0;
}

static int dec_open(dec_t *D, const char *path, open_info_t *oi, char *err, size_t errn)
{
    memset(oi, 0, sizeof *oi);
    int r = avformat_open_input(&D->fmt, path, NULL, NULL);
    if (r < 0) {
        av_strerror(r, err, errn);
        D->fmt = NULL;
        return -1;
    }
    if (avformat_find_stream_info(D->fmt, NULL) < 0)
        LOG("audio: no stream info for %s (continuing)", path);

    tm_codec_t *codec = NULL;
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
    for (unsigned i = 0; i < D->fmt->nb_streams; i++)
        if ((int)i != D->sidx)
            D->fmt->streams[i]->discard = AVDISCARD_ALL;

    D->out_rate = pick_out_rate(D->cc->sample_rate > 0 ? D->cc->sample_rate : 44100);
    D->in_fmt = -1;
    D->flushing = D->eof = D->errors = 0;

    media_fill_tags(D->fmt, D->sidx, &oi->tags);
    oi->dur = media_duration(D->fmt, D->sidx);
    str_copy(oi->codec, sizeof oi->codec, codec->name);
    oi->rate = D->cc->sample_rate;
    oi->channels = codec_channels(D->cc);
    oi->bitrate = (int)(D->fmt->bit_rate > 0 ? D->fmt->bit_rate : D->cc->bit_rate);
    if (media_load_art(D->fmt, path, ART_MAX_DIM, &oi->art, &oi->art_w, &oi->art_h) < 0)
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

/* Decodes one packet. Returns frames produced (>= 0) or DEC_EOF / DEC_ERR.
 * After the final frames are returned D->eof is set. */
static int dec_step(dec_t *D, char *err, size_t errn)
{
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

static void dec_seek(dec_t *D, double pos)
{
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
    uint32_t gen;

    int16_t *ring;
    size_t rd, fill;
    int rate; /* sample rate of the data in the ring */
    int dec_eof;

    int paused;
    double base_pos;
    uint64_t frames_out;
    long delay;
    audio_status_t st;

    uint32_t *art;
    int art_w, art_h;
    uint32_t art_serial;

    audio_output_t out;
    int out_changed;
    int gain_q15;
    float gain_f;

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
    .rate = 44100,
};

static void notify(unsigned ev) /* locked */
{
    A.events |= ev;
    uint64_t one = 1;
    if (A.evfd >= 0 && write(A.evfd, &one, sizeof one) < 0) {
        /* counter overflow is harmless: the fd is already readable */
    }
}

static void ring_flush(void) /* locked */
{
    A.rd = A.fill = 0;
    A.dec_eof = 0;
    A.frames_out = 0;
    A.delay = 0;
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
            double pos = A.cmd_pos;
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
                err[0] = 0;
                int r = dec_open(&D, path, &oi, err, sizeof err);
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
                    notify(AEV_META);
                }
            } else if (cmd == CMD_STOP) {
                dec_close(&D);
                pthread_mutex_lock(&A.lk);
            } else if (cmd == CMD_SEEK) {
                if (D.fmt)
                    dec_seek(&D, pos);
                pthread_mutex_lock(&A.lk);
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

static snd_pcm_t *pcm_open_output(const audio_output_t *o, int rate, char *used, size_t usedn)
{
    const char *cands[4];
    int nc = 0;
    for (int i = 0; i < 3; i++)
        if (o->pcm[i][0])
            cands[nc++] = o->pcm[i];
    cands[nc++] = "default";
    for (int i = 0; i < nc; i++) {
        snd_pcm_t *p = NULL;
        if (snd_pcm_open(&p, cands[i], SND_PCM_STREAM_PLAYBACK, 0) < 0)
            continue;
        if (snd_pcm_set_params(p, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2,
                               (unsigned)rate, 1, PCM_LATENCY) < 0) {
            snd_pcm_close(p);
            continue;
        }
        str_copy(used, usedn, cands[i]);
        return p;
    }
    return NULL;
}

static void *out_main(void *arg)
{
    (void)arg;
    snd_pcm_t *pcm = NULL;
    int pcm_rate = 0, pcm_paused = 0, reported = 0;
    uint32_t seen_gen = 0;
    int64_t retry_at = 0;
    int16_t *buf = xmalloc(CHUNK_FRAMES * 2 * sizeof(int16_t));
    eq_state_t eq;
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
                snd_pcm_close(pcm);
                pcm = NULL;
            }
            retry_at = 0;
            reported = 0;
        }
        if (seen_gen != A.gen) {
            seen_gen = A.gen;
            if (pcm) {
                snd_pcm_drop(pcm);
                snd_pcm_prepare(pcm);
            }
            pcm_paused = 0;
            eq_reset(&eq); /* no ringing from the previous position */
        }

        int playing = A.st.state == AS_PLAYING && !A.paused;
        if (!playing || A.fill == 0) {
            if (playing && A.dec_eof && A.fill == 0) {
                /* end of track: let ALSA play out its buffer, then report */
                uint32_t g = A.gen;
                A.dec_eof = 0;
                pthread_mutex_unlock(&A.lk);
                if (pcm) {
                    snd_pcm_drain(pcm);
                    snd_pcm_prepare(pcm);
                }
                pthread_mutex_lock(&A.lk);
                if (g == A.gen && A.st.state == AS_PLAYING) {
                    A.st.state = AS_STOPPED;
                    notify(AEV_TRACK_END);
                }
                continue;
            }
            if (!playing && pcm && !pcm_paused && snd_pcm_state(pcm) == SND_PCM_STATE_RUNNING) {
                if (snd_pcm_pause(pcm, 1) == 0) {
                    pcm_paused = 1;
                } else {
                    snd_pcm_drop(pcm);
                    snd_pcm_prepare(pcm);
                }
            }
            pthread_cond_wait(&A.cv, &A.lk);
            continue;
        }

        if (!pcm || pcm_rate != A.rate) {
            if (pcm) {
                snd_pcm_close(pcm);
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
            snd_pcm_t *p = pcm_open_output(&o, rate, used, sizeof used);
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
            pcm_paused = 0;
            reported = 0;
            seen_gen = A.gen;
            A.st.device_ok = 1;
            str_copy(A.st.device, sizeof A.st.device, used);
            LOG("audio: opened '%s' at %d Hz", used, rate);
            notify(AEV_DEVICE);
            continue;
        }

        if (pcm_paused) {
            if (snd_pcm_pause(pcm, 0) < 0)
                snd_pcm_prepare(pcm);
            pcm_paused = 0;
        }

        size_t n = MIN(A.fill, (size_t)CHUNK_FRAMES);
        n = MIN(n, RING_FRAMES - A.rd);
        memcpy(buf, A.ring + A.rd * 2, n * 2 * sizeof(int16_t));
        A.rd = (A.rd + n) % RING_FRAMES;
        A.fill -= n;
        pthread_cond_broadcast(&A.cv);
        uint32_t g = A.gen;
        int gain = A.gain_q15;
        float gain_f = A.gain_f;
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

        int fatal = 0;
        int16_t *p = buf;
        snd_pcm_sframes_t left = (snd_pcm_sframes_t)n;
        while (left > 0) {
            snd_pcm_sframes_t w = snd_pcm_writei(pcm, p, (snd_pcm_uframes_t)left);
            if (w == -EAGAIN)
                continue;
            if (w < 0) {
                if (snd_pcm_recover(pcm, (int)w, 1) < 0) {
                    fatal = 1;
                    break;
                }
                continue;
            }
            p += w * 2;
            left -= w;
        }
        snd_pcm_sframes_t d = 0;
        if (!fatal && snd_pcm_delay(pcm, &d) < 0)
            d = 0;

        pthread_mutex_lock(&A.lk);
        if (fatal) { /* e.g. USB DAC unplugged: reopen (falls back to default) */
            LOG("audio: output failed, reopening");
            snd_pcm_close(pcm);
            pcm = NULL;
            retry_at = now_ms() + 1000;
            A.st.device_ok = 0;
            notify(AEV_DEVICE);
        }
        if (g == A.gen) {
            A.frames_out += n - (size_t)(left > 0 ? left : 0);
            A.delay = (long)d;
        }
    }
    pthread_mutex_unlock(&A.lk);
    if (pcm) {
        snd_pcm_drop(pcm);
        snd_pcm_close(pcm);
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
    A.quit = 1;
    A.gen++;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
    pthread_join(A.dec_thr, NULL);
    pthread_join(A.out_thr, NULL);
    A.started = 0;
}

void audio_play(const char *path, double start, int paused)
{
    pthread_mutex_lock(&A.lk);
    free(A.cmd_path);
    A.cmd_path = xstrdup(path);
    A.cmd = CMD_PLAY;
    A.cmd_pos = start > 0 ? start : 0;
    A.paused = paused;
    ring_flush();
    A.st.serial++;
    A.st.state = AS_LOADING;
    str_copy(A.st.path, sizeof A.st.path, path);
    A.st.title[0] = A.st.artist[0] = A.st.album[0] = A.st.codec[0] = A.st.error[0] = 0;
    A.st.dur = 0;
    A.st.rate = A.st.channels = A.st.bitrate = 0;
    A.st.live = 0;
    A.base_pos = A.cmd_pos;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_play_capture(const char *pcm, const char *label)
{
    pthread_mutex_lock(&A.lk);
    free(A.cmd_path);
    A.cmd_path = xstrdup(pcm);
    A.cmd = CMD_CAPTURE;
    A.cmd_pos = 0;
    A.paused = 0;
    ring_flush();
    A.st.serial++;
    A.st.state = AS_LOADING;
    A.st.live = 1;
    str_copy(A.st.path, sizeof A.st.path, pcm);
    str_copy(A.st.title, sizeof A.st.title, label);
    A.st.artist[0] = A.st.album[0] = A.st.error[0] = 0;
    str_copy(A.st.codec, sizeof A.st.codec, "Bluetooth SBC");
    A.st.dur = 0;
    A.st.rate = A.st.channels = A.st.bitrate = 0;
    A.base_pos = 0;
    free(A.art);
    A.art = NULL;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_stop(void)
{
    pthread_mutex_lock(&A.lk);
    free(A.cmd_path);
    A.cmd_path = NULL;
    A.cmd = CMD_STOP;
    ring_flush();
    A.st.state = AS_STOPPED;
    A.st.live = 0;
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
        A.cmd = CMD_SEEK;
        A.cmd_pos = pos;
        ring_flush();
        A.base_pos = pos;
    }
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.lk);
}

void audio_set_volume(int volume, int muted)
{
    /* cubic curve: perceptually even steps, -60 dB at 10 % */
    double v = CLAMP(volume, 0, 100) / 100.0;
    int g = muted ? 0 : (int)(v * v * v * 32768.0 + 0.5);
    pthread_mutex_lock(&A.lk);
    A.gain_q15 = g;
    A.gain_f = g / 32768.0f;
    pthread_mutex_unlock(&A.lk);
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
            str_copy(o->label, sizeof o->label, name);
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
    if (dec_open(&D, path, &oi, err, sizeof err) < 0) {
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
