/* video.c - video playback engine.
 *
 *   audio.c decoder thread --video_feed()--> packet queue
 *          |                                     |
 *   sound -> ring -> ALSA (the clock)      video thread: decode, scale to the
 *                                           screen (swscale), rotate
 *                                                |
 *                                         picture slots (4)
 *                                                |
 *   UI thread: video_take() shows the picture whose time has come
 *
 * `gen` is the audio engine's generation: it changes on every seek, so
 * packets and pictures from before a seek are recognised and dropped.
 * Locking: V.lk is never held while calling into audio.c; audio.c may call
 * video_begin/close/flush/first_pending with its own lock held (order: audio ->
 * video), so audio_clock() and audio_clock_age() are never called with V.lk held. */
#include "video.h"
#include "audio.h"
#include "gfx.h"
#include "media.h"
#include "phdec.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>

#include "yuvpx.h"

#define NSLOT         4
#define MAX_PKTS      3000
#define MAX_PKT_BYTES (64u * 1024 * 1024)
#define DUE_SLACK     0.004 /* a picture this close to its time is shown now */
#define SKIP_LATE     0.10  /* a due picture is only passed over when it is later than this */
#define LATE_LOG      0.025 /* a picture taken later than this gets its own log line */
#define LATE_LINES    6     /* at most this many such lines in 10 s */
#define LATE_DROP     0.12  /* later than this: not converted (unless nothing showed for 0.5 s) */

enum { SL_FREE, SL_FILLING, SL_READY, SL_SHOWN };

typedef struct {
    int state;
    uint32_t gen;
    uint32_t *px;
    size_t cap; /* pixels */
    int w, h;   /* on the screen */
    double pts;
    /* video layer picture */
    int yuv;
    vbuf_t vb;
    int cx, cy, cw, ch; /* part of vb to show */
    int bt709;
    /* a hardware decoder's own picture on the video layer, not copied: hb
     * is the display's view of the decoder's buffer, and hwf keeps the
     * decoder from writing the next picture into it. Video thread only. */
    int hwpic;
    vbuf_t hb;
    AVFrame *hwf;
} slot_t;

typedef struct pnode {
    AVPacket *pkt;
    uint32_t gen;
    struct pnode *next;
} pnode_t;

static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    pthread_t thr;
    int started, quit;
    int evfd;

    int active;
    uint32_t gen;
    uint32_t par_serial;
    AVCodecParameters *par;
    AVRational tb;
    double t0, fps;
    int rotation, want_hw;
    int live; /* live stream (Android Auto): newest picture at once, no clock */
    double drop_before;
    int64_t skip_at; /* ms: a skip whose first picture has not come yet (0: none) */
    int first_due;  /* no picture is ready yet since the start or the last skip: the sound waits */
    int busy;       /* the decoder has a packet in hand */
    int need_first; /* show the next picture at once (start, seek while paused) */
    int eof;
    uint32_t eof_gen;

    pnode_t *head, *tail;
    int npkt;
    size_t bytes;

    slot_t slot[NSLOT];
    int rq[NSLOT], rq_head, rq_n; /* ready pictures, in time order */
    int shown;                    /* slot on screen, -1 = none */
    int scan;                     /* slot the video layer shows, -1 = none */
    int planes;                   /* make video layer pictures */

    int scr_w, scr_h, fit;
    double delay;

    char codec[40];
    int hw, failed;
    int direct; /* the newest picture came from the decoder without a copy */
    long nshown, ndropped;
    /* where pictures were lost, and how long the two steps take (ms) */
    long nlate, nstarve, nskip; /* decoder late / data came late / two due at the display */
    double dec_sum, dec_max, show_sum, show_max;
    long dec_n, show_n;
    double due_sum, due_max; /* how long after its time a picture was taken (ms) */
    long due_n;
    double step_max; /* the UI thread's longest step since the last line, and its name */
    char step[20];
    long seq; /* counts the pictures taken */
    /* what the UI thread did since the last picture was taken (for the line
     * about a late picture), how late pictures were (counts by range), and
     * how many lines about single pictures were written in this interval */
    char trace[240];
    long hist[5]; /* taken up to 8, 17, 33, 50 ms after its time, later */
    int lines;
    int64_t took_us; /* when the last picture was taken */
    int64_t rep_at;
    long rep_dropped;
    int rep_first;
} V = {
    .lk = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
    .evfd = -1,
    .shown = -1,
    .scan = -1,
    .scr_w = 1280,
    .scr_h = 720,
    .tb = { 1, 1000 },
};

static int64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

/* locked: one line with the counts and the times since the last one */
static void stats_line(char *buf, size_t n, const char *head)
{
    snprintf(buf, n,
             "video: %s%ld shown, %ld dropped (decoder late %ld, data late %ld, display %ld), file %.1f/s, "
             "decode %.1f ms max %.0f, display %.1f ms max %.0f, taken %.0f ms after its time max %.0f "
             "(up to 8 ms: %ld, 17: %ld, 33: %ld, 50: %ld, later: %ld), longest step %s %.0f ms",
             head, V.nshown, V.ndropped, V.nlate, V.nstarve, V.nskip, V.fps,
             V.dec_n ? V.dec_sum / (double)V.dec_n : 0.0, V.dec_max,
             V.show_n ? V.show_sum / (double)V.show_n : 0.0, V.show_max,
             V.due_n ? V.due_sum / (double)V.due_n : 0.0, V.due_max, V.hist[0], V.hist[1], V.hist[2], V.hist[3],
             V.hist[4], V.step[0] ? V.step : "none", V.step_max);
    memset(V.hist, 0, sizeof V.hist);
    V.lines = 0;
    V.dec_sum = V.dec_max = V.show_sum = V.show_max = 0;
    V.dec_n = V.show_n = 0;
    V.due_sum = V.due_max = V.step_max = 0;
    V.due_n = 0;
    V.step[0] = 0;
    V.rep_at = now_ms();
    V.rep_dropped = V.ndropped;
    V.rep_first = 0;
}

static void notify(void) /* locked or not */
{
    uint64_t one = 1;
    if (V.evfd >= 0 && write(V.evfd, &one, sizeof one) < 0) {
        /* counter overflow: already readable */
    }
}

static void node_free(pnode_t *n)
{
    av_packet_free(&n->pkt);
    free(n);
}

static void queue_clear(void) /* locked */
{
    pnode_t *n = V.head;
    while (n) {
        pnode_t *next = n->next;
        node_free(n);
        n = next;
    }
    V.head = V.tail = NULL;
    V.npkt = 0;
    V.bytes = 0;
}

static void ready_clear(void) /* locked: drops pictures waiting to be shown */
{
    for (int i = 0; i < V.rq_n; i++)
        V.slot[V.rq[(V.rq_head + i) % NSLOT]].state = SL_FREE;
    V.rq_head = V.rq_n = 0;
}

/* ------------------------------------------------------------------ */
/* calls from the audio engine                                          */
/* ------------------------------------------------------------------ */

static void begin(const AVCodecParameters *par, int tb_num, int tb_den, double t0, double fps, int rotation,
                  uint32_t gen, double drop_before, int want_hw, int live)
{
    char line[240] = "";
    pthread_mutex_lock(&V.lk);
    if (V.active && !V.live && V.nshown > 0)
        stats_line(line, sizeof line, "ended: ");
    queue_clear();
    ready_clear();
    avcodec_parameters_free(&V.par);
    V.par = avcodec_parameters_alloc();
    if (V.par && avcodec_parameters_copy(V.par, par) < 0)
        avcodec_parameters_free(&V.par);
    V.tb = (AVRational){ tb_num > 0 ? tb_num : 1, tb_den > 0 ? tb_den : 1000 };
    V.t0 = t0;
    V.fps = fps;
    V.rotation = rotation;
    V.want_hw = want_hw;
    V.live = live;
    V.gen = gen;
    V.drop_before = drop_before;
    V.skip_at = 0;
    V.need_first = V.first_due = 1;
    V.eof = 0;
    V.active = 1;
    V.par_serial++;
    V.hw = V.failed = V.direct = 0;
    V.codec[0] = 0;
    V.nshown = V.ndropped = 0;
    V.nlate = V.nstarve = V.nskip = 0;
    V.dec_sum = V.dec_max = V.show_sum = V.show_max = 0;
    V.dec_n = V.show_n = 0;
    V.due_sum = V.due_max = V.step_max = 0;
    V.due_n = 0;
    V.step[0] = 0;
    memset(V.hist, 0, sizeof V.hist);
    V.lines = 0;
    V.trace[0] = 0;
    V.took_us = 0;
    V.rep_at = now_ms();
    V.rep_dropped = 0;
    V.rep_first = 1;
    pthread_cond_broadcast(&V.cv);
    pthread_mutex_unlock(&V.lk);
    if (line[0])
        LOG("%s", line);
}

void video_begin(const AVCodecParameters *par, int tb_num, int tb_den, double t0, double fps, int rotation,
                 uint32_t gen, double drop_before, int want_hw)
{
    begin(par, tb_num, tb_den, t0, fps, rotation, gen, drop_before, want_hw, 0);
}

void video_close(void)
{
    char line[240] = "";
    pthread_mutex_lock(&V.lk);
    if (V.active && !V.live && V.nshown > 0)
        stats_line(line, sizeof line, "ended: ");
    if (V.active || V.par) {
        V.active = 0;
        queue_clear();
        ready_clear();
        if (V.shown >= 0 && V.shown != V.scan) /* the video layer may still show it */
            V.slot[V.shown].state = SL_FREE;
        V.shown = -1;
        avcodec_parameters_free(&V.par);
        V.par_serial++;
        pthread_cond_broadcast(&V.cv);
    }
    pthread_mutex_unlock(&V.lk);
    if (line[0])
        LOG("%s", line);
}

void video_flush(uint32_t gen, double drop_before)
{
    pthread_mutex_lock(&V.lk);
    V.gen = gen;
    queue_clear();
    ready_clear(); /* the picture on screen stays until the new one is ready */
    V.drop_before = drop_before;
    V.skip_at = now_ms();
    V.need_first = V.first_due = 1;
    V.eof = 0;
    pthread_cond_broadcast(&V.cv);
    pthread_mutex_unlock(&V.lk);
}

void video_start_at(uint32_t gen, double drop_before)
{
    pthread_mutex_lock(&V.lk);
    if (gen == V.gen)
        V.drop_before = drop_before;
    pthread_mutex_unlock(&V.lk);
}

int video_first_pending(uint32_t gen, int full)
{
    pthread_mutex_lock(&V.lk);
    int r = V.active && !V.live && gen == V.gen && V.first_due && !V.failed && !(full && !V.npkt && !V.busy);
    pthread_mutex_unlock(&V.lk);
    return r;
}

int video_feed(const AVPacket *pkt, uint32_t gen)
{
    pnode_t *n = malloc(sizeof *n);
    if (!n)
        return -1;
    n->pkt = av_packet_clone(pkt);
    n->gen = gen;
    n->next = NULL;
    if (!n->pkt) {
        free(n);
        return -1;
    }
    pthread_mutex_lock(&V.lk);
    while (!V.quit && V.active && V.gen == gen && (V.npkt >= MAX_PKTS || V.bytes >= MAX_PKT_BYTES))
        pthread_cond_wait(&V.cv, &V.lk);
    if (V.quit || !V.active || V.gen != gen) {
        pthread_mutex_unlock(&V.lk);
        node_free(n);
        return -1;
    }
    if (V.tail)
        V.tail->next = n;
    else
        V.head = n;
    V.tail = n;
    V.npkt++;
    V.bytes += (size_t)n->pkt->size;
    pthread_cond_broadcast(&V.cv);
    pthread_mutex_unlock(&V.lk);
    return 0;
}

void video_set_eof(uint32_t gen)
{
    pthread_mutex_lock(&V.lk);
    if (gen == V.gen) {
        V.eof = 1;
        V.eof_gen = gen;
        pthread_cond_broadcast(&V.cv);
    }
    pthread_mutex_unlock(&V.lk);
}

void video_live_begin(int width, int height, int want_hw)
{
    AVCodecParameters *par = avcodec_parameters_alloc();
    if (!par)
        return;
    par->codec_type = AVMEDIA_TYPE_VIDEO;
    par->codec_id = AV_CODEC_ID_H264;
    par->width = width;
    par->height = height;
    pthread_mutex_lock(&V.lk);
    uint32_t gen = V.gen + 1;
    pthread_mutex_unlock(&V.lk);
    begin(par, 1, 1000000, 0, 30, 0, gen, -1e9, want_hw, 1);
    avcodec_parameters_free(&par);
}

int video_live_feed(const uint8_t *data, int size)
{
    pthread_mutex_lock(&V.lk);
    int ok = V.active && V.live;
    uint32_t gen = V.gen;
    /* never block the sender: a decoder this far behind loses pictures
     * (and shows errors until the next key frame) */
    int full = V.npkt >= 240;
    pthread_mutex_unlock(&V.lk);
    if (!ok || size <= 0)
        return -1;
    if (full) {
        static int64_t warned;
        if (now_ms() - warned > 5000) {
            LOG("video: live picture queue full, dropping");
            warned = now_ms();
        }
        return -1;
    }
    AVPacket *pkt = av_packet_alloc();
    if (!pkt)
        return -1;
    int r = av_new_packet(pkt, size);
    if (r == 0) {
        memcpy(pkt->data, data, (size_t)size);
        pkt->pts = pkt->dts = AV_NOPTS_VALUE;
        r = video_feed(pkt, gen);
    }
    av_packet_free(&pkt);
    return r;
}

/* ------------------------------------------------------------------ */
/* decoding + conversion                                                */
/* ------------------------------------------------------------------ */

static AVCodecContext *try_open(const AVCodec *c, const AVCodecParameters *par, AVRational tb, int hw, int live)
{
    AVCodecContext *cc = avcodec_alloc_context3(c);
    if (!cc)
        return NULL;
    if (avcodec_parameters_to_context(cc, par) < 0)
        goto fail;
    cc->pkt_timebase = tb;
    if (live)
        cc->flags |= AV_CODEC_FLAG_LOW_DELAY;
    if (!hw) {
        cc->thread_count = 0; /* one per core */
        /* frame threads hold back one picture per thread: too slow to react
         * to touch on a live screen */
        cc->thread_type = live ? FF_THREAD_SLICE : FF_THREAD_FRAME | FF_THREAD_SLICE;
    }
    if (avcodec_open2(cc, c, NULL) < 0)
        goto fail;
    return cc;
fail:
    avcodec_free_context(&cc);
    return NULL;
}

/* ---- "stateless" hardware decoders (V4L2 request API; the RK3328's rkvdec
 * and Hantro). FFmpeg's own decoder reads the stream and hands the kernel
 * one picture at a time; the pictures come back as DRM buffers
 * (AV_PIX_FMT_DRM_PRIME). Only an FFmpeg built with these decoders lists
 * them (the TV box image), and whether the kernel's decoder takes a given
 * stream is known only when the first picture is decoded: FFmpeg then asks
 * pick_drm() again without the DRM format, which sets *refused, and the
 * caller reopens the software decoder and gives it the same packet. */

/* Why a stateless decoder was not used is said by FFmpeg only (which device
 * it tried, which request the kernel refused). Those error lines go to the
 * player's log, and so into the diagnostics report: at most hwlog_left per
 * opened decoder. Everything else is left to FFmpeg's own printing. */
static int hwlog_left;

static void ff_log(void *avcl, int level, const char *fmt, va_list vl)
{
    if (level <= AV_LOG_ERROR && hwlog_left > 0) {
        char b[320];
        va_list c;
        va_copy(c, vl);
        vsnprintf(b, sizeof b, fmt, c);
        va_end(c);
        if (strstr(b, "v4l2_request") || strstr(b, "hwaccel")) {
            b[strcspn(b, "\r\n")] = 0;
            hwlog_left--;
            LOG("video: ffmpeg: %s", b);
            return;
        }
    }
    av_log_default_callback(avcl, level, fmt, vl);
}

static int drm_hwaccel(const AVCodec *c)
{
    for (int i = 0; c; i++) {
        const AVCodecHWConfig *h = avcodec_get_hw_config(c, i);
        if (!h)
            break;
        if (h->device_type == AV_HWDEVICE_TYPE_DRM && h->pix_fmt == AV_PIX_FMT_DRM_PRIME &&
            (h->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
            return 1;
    }
    return 0;
}

static int stateless_codec(enum AVCodecID id)
{
    return id == AV_CODEC_ID_H264 || id == AV_CODEC_ID_HEVC || id == AV_CODEC_ID_VP9 || id == AV_CODEC_ID_VP8 ||
           id == AV_CODEC_ID_MPEG2VIDEO;
}

/* the kernel's first media device: there when a decoder driver is loaded
 * (TM_MEDIA_NODE: another file, for tests on a machine without decoders) */
static int media_node(void)
{
    const char *e = getenv("TM_MEDIA_NODE");
    return access(e && *e ? e : "/dev/media0", F_OK) == 0;
}

int video_hw_stateless(void)
{
    return media_node() && drm_hwaccel(avcodec_find_decoder(AV_CODEC_ID_H264));
}

static enum AVPixelFormat pick_drm(AVCodecContext *cc, const enum AVPixelFormat *fmts)
{
    for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)
        if (*p == AV_PIX_FMT_DRM_PRIME)
            return *p;
    if (cc->opaque)
        *(int *)cc->opaque = 1;
    return AV_PIX_FMT_NONE;
}

static AVCodecContext *try_open_drm(const AVCodec *c, const AVCodecParameters *par, AVRational tb, int *refused)
{
    static AVBufferRef *dev; /* video thread only; lives as long as the program */
    /* no device name: the decoders are found through /dev/media*, not through a display */
    if (!dev && av_hwdevice_ctx_create(&dev, AV_HWDEVICE_TYPE_DRM, NULL, NULL, 0) < 0) {
        dev = NULL;
        return NULL;
    }
    AVCodecContext *cc = avcodec_alloc_context3(c);
    if (!cc)
        return NULL;
    if (avcodec_parameters_to_context(cc, par) < 0 || !(cc->hw_device_ctx = av_buffer_ref(dev)))
        goto fail;
    cc->pkt_timebase = tb;
    cc->get_format = pick_drm;
    cc->opaque = refused;
    cc->extra_hw_frames = NSLOT + 2; /* pictures stay in the slots while they are shown */
    cc->thread_count = 1;
    *refused = 0;
    hwlog_left = 40;
    if (avcodec_open2(cc, c, NULL) < 0)
        goto fail;
    return cc;
fail:
    avcodec_free_context(&cc);
    return NULL;
}

int video_hw_h264_available(void)
{
    if (video_hw_stateless() || phdec_available())
        return 1;
    return avcodec_find_decoder_by_name("h264_v4l2m2m") != NULL && access("/dev/video10", F_OK) == 0;
}

/* refused: where a stateless decoder reports that it does not take the
 * stream (NULL = such decoders are not tried) */
static AVCodecContext *open_decoder(const AVCodecParameters *par, AVRational tb, int want_hw, int live, int *hw, char *name,
                                    size_t nn, int *refused)
{
    *hw = 0;
    /* 8-bit 4:2:0 only: that is the picture format the video layer takes */
    if (want_hw && refused && !live && stateless_codec(par->codec_id) &&
        (par->format == AV_PIX_FMT_YUV420P || par->format == AV_PIX_FMT_YUVJ420P) && media_node()) {
        const AVCodec *c = avcodec_find_decoder(par->codec_id);
        AVCodecContext *cc = drm_hwaccel(c) ? try_open_drm(c, par, tb, refused) : NULL;
        if (cc) {
            *hw = 2;
            snprintf(name, nn, "%s_v4l2request", c->name);
            return cc;
        }
    }
    if (want_hw && par->codec_id == AV_CODEC_ID_H264 && par->width <= 1920 && par->height <= 1088) {
        const AVCodec *c = avcodec_find_decoder_by_name("h264_v4l2m2m");
        AVCodecContext *cc = c ? try_open(c, par, tb, 1, live) : NULL;
        if (cc) {
            *hw = 1;
            str_copy(name, nn, c->name);
            return cc;
        }
        if (c)
            LOG("video: hardware H.264 decoder unavailable, decoding in software");
    }
    const AVCodec *c = avcodec_find_decoder(par->codec_id);
    if (!c) {
        const AVCodecDescriptor *d = avcodec_descriptor_get(par->codec_id);
        str_copy(name, nn, d ? d->name : "unknown");
        return NULL;
    }
    str_copy(name, nn, c->name);
    return try_open(c, par, tb, 0, live);
}

typedef struct {
    struct SwsContext *sws;
    int sw, sh, sf, dw, dh;
    AVFrame *src, *dst;
    uint32_t *tmp; /* before rotation */
    size_t tmp_cap;
    /* video layer: other formats -> the plane's YUV format */
    struct SwsContext *ysws;
    int ysw, ysh, ysf, ydf;
    uint8_t *row;
    size_t row_cap;
    yuvpx_t *own; /* the faster way for planar 4:2:0 */
} conv_t;

static int ncpu(void)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}

static struct SwsContext *sws_make(int sw, int sh, int sf, int dw, int dh)
{
    /* area averaging for big reductions, bilinear otherwise */
    int flags = (sw >= dw * 2 || sh >= dh * 2) ? SWS_AREA : SWS_FAST_BILINEAR;
#if LIBSWSCALE_VERSION_MAJOR >= 6
    struct SwsContext *c = sws_alloc_context();
    if (!c)
        return NULL;
    av_opt_set_int(c, "srcw", sw, 0);
    av_opt_set_int(c, "srch", sh, 0);
    av_opt_set_int(c, "src_format", sf, 0);
    av_opt_set_int(c, "dstw", dw, 0);
    av_opt_set_int(c, "dsth", dh, 0);
    av_opt_set_int(c, "dst_format", AV_PIX_FMT_BGRA, 0);
    av_opt_set_int(c, "sws_flags", flags, 0);
    av_opt_set_int(c, "threads", MIN(ncpu(), 4), 0);
    if (sws_init_context(c, NULL, NULL) < 0) {
        sws_freeContext(c);
        return NULL;
    }
    return c;
#else
    return sws_getContext(sw, sh, (enum AVPixelFormat)sf, dw, dh, AV_PIX_FMT_BGRA, flags, NULL, NULL, NULL);
#endif
}

/* data pointers of a frame cropped to start at (x, y); x and y are even */
static void crop_planes(const AVFrame *f, int x, int y, uint8_t *data[4])
{
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get((enum AVPixelFormat)f->format);
    for (int p = 0; p < 4; p++) {
        data[p] = f->data[p];
        if (!data[p] || !d || (x == 0 && y == 0))
            continue;
        if ((d->flags & AV_PIX_FMT_FLAG_PAL) && p == 1)
            continue; /* palette */
        int step = 0, luma = 0;
        for (int c = 0; c < d->nb_components; c++)
            if ((int)d->comp[c].plane == p) {
                if (c == 0) {
                    luma = 1;
                    step = d->comp[c].step;
                } else if (!luma && d->comp[c].step > step) {
                    step = d->comp[c].step;
                }
            }
        int sx = x, sy = y;
        if (p == 1 || p == 2) {
            sx >>= d->log2_chroma_w;
            sy >>= d->log2_chroma_h;
        }
        data[p] += (ptrdiff_t)sy * f->linesize[p] + (ptrdiff_t)sx * step;
    }
}

static void noop_free(void *opaque, uint8_t *data)
{
    (void)opaque;
    (void)data;
}

/* Nothing is seen through a video. Pixels that go straight to a screen's memory
 * need 255 in the alpha byte there; FFmpeg keeps the one of the source. */
static void alpha_full(const AVFrame *f, uint32_t *px, int w, int h)
{
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get((enum AVPixelFormat)f->format);
    if (d && (d->flags & AV_PIX_FMT_FLAG_ALPHA))
        for (size_t i = 0, n = (size_t)w * (size_t)h; i < n; i++)
            px[i] |= 0xFF000000u;
}

/* scales the (cx, cy, cw, ch) part of f to dw x dh BGRA pixels in dst */
static int convert(conv_t *cv, const AVFrame *f, int cx, int cy, int cw, int ch, uint32_t *dst, int dw, int dh)
{
    if (!cv->sws || cv->sw != cw || cv->sh != ch || cv->sf != f->format || cv->dw != dw || cv->dh != dh) {
        sws_freeContext(cv->sws);
        cv->sws = sws_make(cw, ch, f->format, dw, dh);
        if (!cv->sws)
            return -1;
        yuvpx_free(cv->own);
        cv->own = YUVPX_FAST && (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) ? yuvpx_new(cw, ch, dw, dh) : NULL;
        cv->sw = cw;
        cv->sh = ch;
        cv->sf = f->format;
        cv->dw = dw;
        cv->dh = dh;
    }
    uint8_t *planes[4];
    crop_planes(f, cx, cy, planes);
    if (cv->own) {
        const uint8_t *p[3] = { planes[0], planes[1], planes[2] };
        yuvpx_run(cv->own, p, f->linesize, f->format == AV_PIX_FMT_YUVJ420P || f->color_range == AVCOL_RANGE_JPEG, dst, dw);
        return 0;
    }
#if LIBSWSCALE_VERSION_MAJOR >= 6
    /* sws_scale_frame() is the call that uses the slice threads */
    if (!cv->src)
        cv->src = av_frame_alloc();
    if (!cv->dst)
        cv->dst = av_frame_alloc();
    if (!cv->src || !cv->dst || av_frame_ref(cv->src, f) < 0)
        return -1;
    for (int p = 0; p < 4; p++)
        cv->src->data[p] = planes[p];
    cv->src->width = cw;
    cv->src->height = ch;
    AVFrame *d = cv->dst;
    d->format = AV_PIX_FMT_BGRA;
    d->width = dw;
    d->height = dh;
    d->data[0] = (uint8_t *)dst;
    d->linesize[0] = dw * 4;
    d->buf[0] = av_buffer_create((uint8_t *)dst, (size_t)dw * dh * 4, noop_free, NULL, 0);
    int r = d->buf[0] ? sws_scale_frame(cv->sws, d, cv->src) : -1;
    av_frame_unref(d);
    av_frame_unref(cv->src);
    alpha_full(f, dst, dw, dh);
    return r < 0 ? -1 : 0;
#else
    uint8_t *dd[4] = { (uint8_t *)dst, NULL, NULL, NULL };
    int dl[4] = { dw * 4, 0, 0, 0 };
    int r = sws_scale(cv->sws, (const uint8_t *const *)planes, f->linesize, 0, ch, dd, dl);
    alpha_full(f, dst, dw, dh);
    return r > 0 ? 0 : -1;
#endif
}

static void conv_free(conv_t *cv)
{
    sws_freeContext(cv->sws);
    sws_freeContext(cv->ysws);
    yuvpx_free(cv->own);
    free(cv->row);
    av_frame_free(&cv->src);
    av_frame_free(&cv->dst);
    free(cv->tmp);
    memset(cv, 0, sizeof *cv);
}

/* Picture geometry for a screen: source crop (Fill cuts the edges off) and
 * the upright output size, which never exceeds the screen. */
static void geometry(int fw, int fh, AVRational sar, int rot, int sw, int sh, int fit, int *cx, int *cy, int *cw,
                     int *ch, int *ow, int *oh)
{
    double dw = fw, dh = fh;
    if (sar.num > 0 && sar.den > 0)
        dw = dw * sar.num / sar.den;
    int quarter = rot == 90 || rot == 270;
    if (quarter) {
        double t = dw;
        dw = dh;
        dh = t;
    }
    *cx = *cy = 0;
    *cw = fw;
    *ch = fh;
    if (fit == VFIT_STRETCH) {
        *ow = sw;
        *oh = sh;
    } else if (fit == VFIT_FILL) {
        double s = MAX(sw / dw, sh / dh);
        double fx = MIN(1.0, sw / s / dw), fy = MIN(1.0, sh / s / dh); /* visible fraction */
        if (quarter) {
            double t = fx;
            fx = fy;
            fy = t;
        }
        *cw = MAX(2, (int)(fw * fx + 0.5) & ~1);
        *ch = MAX(2, (int)(fh * fy + 0.5) & ~1);
        *cx = ((fw - *cw) / 2) & ~1;
        *cy = ((fh - *ch) / 2) & ~1;
        *ow = sw;
        *oh = sh;
    } else {
        double s = MIN(sw / dw, sh / dh);
        *ow = (int)(dw * s + 0.5);
        *oh = (int)(dh * s + 0.5);
    }
    *ow = CLAMP(*ow & ~1, 2, sw);
    *oh = CLAMP(*oh & ~1, 2, sh);
}

/* frame -> upright picture of ow x oh in out (BGRA) */
static int render_frame(conv_t *cv, const AVFrame *f, int rot, int sw, int sh, int fit, uint32_t **out, size_t *cap,
                        int *ow, int *oh)
{
    int cx, cy, cw, ch;
    AVRational sar = f->sample_aspect_ratio;
    geometry(f->width, f->height, sar, rot, sw, sh, fit, &cx, &cy, &cw, &ch, ow, oh);
    size_t need = (size_t)*ow * *oh;
    if (*cap < need) {
        uint32_t *p = realloc(*out, need * 4);
        if (!p)
            return -1;
        *out = p;
        *cap = need;
    }
    int quarter = rot == 90 || rot == 270;
    if (!rot)
        return convert(cv, f, cx, cy, cw, ch, *out, *ow, *oh);
    int pw = quarter ? *oh : *ow, ph = quarter ? *ow : *oh;
    if (cv->tmp_cap < need) {
        uint32_t *p = realloc(cv->tmp, need * 4);
        if (!p)
            return -1;
        cv->tmp = p;
        cv->tmp_cap = need;
    }
    if (convert(cv, f, cx, cy, cw, ch, cv->tmp, pw, ph) < 0)
        return -1;
    px_rotate(cv->tmp, pw, ph, rot, *out);
    return 0;
}

static void copy_plane(uint8_t *dst, int dp, const uint8_t *src, int sp, int w, int h)
{
    for (int y = 0; y < h; y++)
        memcpy(dst + (size_t)y * dp, src + (size_t)y * sp, (size_t)w);
}

/* frame (w x h, even) -> the video layer buffer, same size; YUV 4:2:0 frames
 * are copied, others converted */
static int copy_yuv(conv_t *cv, const AVFrame *f, vbuf_t *b, int w, int h)
{
    int nv12 = b->plane[2] == NULL, fmt = f->format;
    int cw = w / 2, ch = h / 2;
    if ((fmt == AV_PIX_FMT_YUV420P || fmt == AV_PIX_FMT_YUVJ420P || fmt == AV_PIX_FMT_NV12) &&
        cv->row_cap < (size_t)w) {
        uint8_t *r = realloc(cv->row, (size_t)w);
        if (!r)
            return -1;
        cv->row = r;
        cv->row_cap = (size_t)w;
    }
    if (fmt == AV_PIX_FMT_YUV420P || fmt == AV_PIX_FMT_YUVJ420P) {
        copy_plane(b->plane[0], b->pitch[0], f->data[0], f->linesize[0], w, h);
        if (!nv12) {
            copy_plane(b->plane[1], b->pitch[1], f->data[1], f->linesize[1], cw, ch);
            copy_plane(b->plane[2], b->pitch[2], f->data[2], f->linesize[2], cw, ch);
            return 0;
        }
        for (int y = 0; y < ch; y++) { /* interleave in cached memory, then one copy */
            const uint8_t *u = f->data[1] + (size_t)y * f->linesize[1], *v = f->data[2] + (size_t)y * f->linesize[2];
            for (int x = 0; x < cw; x++) {
                cv->row[2 * x] = u[x];
                cv->row[2 * x + 1] = v[x];
            }
            memcpy(b->plane[1] + (size_t)y * b->pitch[1], cv->row, (size_t)w);
        }
        return 0;
    }
    if (fmt == AV_PIX_FMT_NV12) {
        copy_plane(b->plane[0], b->pitch[0], f->data[0], f->linesize[0], w, h);
        if (nv12) {
            copy_plane(b->plane[1], b->pitch[1], f->data[1], f->linesize[1], w, ch);
            return 0;
        }
        for (int y = 0; y < ch; y++) {
            const uint8_t *uv = f->data[1] + (size_t)y * f->linesize[1];
            for (int x = 0; x < cw; x++) {
                cv->row[x] = uv[2 * x];
                cv->row[cw + x] = uv[2 * x + 1];
            }
            memcpy(b->plane[1] + (size_t)y * b->pitch[1], cv->row, (size_t)cw);
            memcpy(b->plane[2] + (size_t)y * b->pitch[2], cv->row + cw, (size_t)cw);
        }
        return 0;
    }
    int df = nv12 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
    if (!cv->ysws || cv->ysw != w || cv->ysh != h || cv->ysf != fmt || cv->ydf != df) {
        sws_freeContext(cv->ysws);
        cv->ysws = sws_getContext(w, h, (enum AVPixelFormat)fmt, w, h, (enum AVPixelFormat)df, SWS_FAST_BILINEAR, NULL,
                                  NULL, NULL);
        if (!cv->ysws)
            return -1;
        cv->ysw = w;
        cv->ysh = h;
        cv->ysf = fmt;
        cv->ydf = df;
    }
    uint8_t *dd[4] = { b->plane[0], b->plane[1], b->plane[2], NULL };
    int dl[4] = { b->pitch[0], b->pitch[1], nv12 ? 0 : b->pitch[2], 0 };
    return sws_scale(cv->ysws, (const uint8_t *const *)f->data, f->linesize, 0, h, dd, dl) > 0 ? 0 : -1;
}

/* frame -> video layer picture in slot s (the display controller scales it) */
static int render_yuv(conv_t *cv, const AVFrame *f, slot_t *s, int sw, int sh, int fit)
{
    int w = f->width & ~1, h = f->height & ~1;
    if (w < 2 || h < 2)
        return -1;
    if (s->vb.handle && (s->vb.w != w || s->vb.h != h))
        gfx_vbuf_destroy(&s->vb);
    if (!s->vb.handle && gfx_vbuf_create(&s->vb, w, h) < 0)
        return -1;
    if (copy_yuv(cv, f, &s->vb, w, h) < 0)
        return -1;
    geometry(w, h, f->sample_aspect_ratio, 0, sw, sh, fit, &s->cx, &s->cy, &s->cw, &s->ch, &s->w, &s->h);
    s->bt709 = f->colorspace == AVCOL_SPC_BT709 || (f->colorspace == AVCOL_SPC_UNSPECIFIED && h > 576);
    return 0;
}

typedef struct {
    AVCodecContext *cc;
    phdec_t *ph; /* the phone's decoder in its place */
    conv_t cv;
    int yuv_failed; /* the video layer buffers could not be made: pixels */
    int hw;         /* 1 = V4L2 M2M decoder, 2 = stateless decoder (DRM pictures) */
    int hw_refused; /* the stateless decoder does not take this stream */
    int no_import;  /* its pictures cannot go to the video layer as they are: copied */
    int told;       /* the log has the way the pictures take */
    AVFrame *swf;   /* a DRM picture copied to ordinary memory */
    int early;       /* the packets are from before the place of a skip */
    int skip_level;  /* 0 normal, 1 no loop filter, 2 also skip non-reference pictures */
    int64_t last_conv; /* ms */
    int64_t waited;       /* us this packet's pictures waited for a free slot */
    int64_t starve_until; /* ms: the decoder had run out of data just before */
    int64_t out_us;       /* when the decoder gave its last picture */
    double last_pts;
    long frames;
} vdec_t;

/* the decoder falls behind: decode less (software decoders only) */
static void adapt_skip(vdec_t *d, double lag)
{
    if (d->hw)
        return;
    int lvl = d->skip_level;
    if (lag > 0.5)
        lvl = 2;
    else if (lag > 0.15 && lvl < 1)
        lvl = 1;
    else if (lag < 0.04)
        lvl = 0;
    if (lvl != d->skip_level) {
        d->skip_level = lvl;
        d->cc->skip_loop_filter = lvl >= 1 ? AVDISCARD_ALL : AVDISCARD_DEFAULT;
        d->cc->skip_frame = lvl >= 2 || d->early ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
    }
}

/* H.264 with the length before each part (MP4, Matroska): no other picture
 * needs this one */
static int not_needed(const AVCodecParameters *par, const AVPacket *p)
{
    if (par->codec_id != AV_CODEC_ID_H264 || par->extradata_size < 7 || par->extradata[0] != 1)
        return 0;
    int ln = (par->extradata[4] & 3) + 1, seen = 0;
    for (int at = 0; at + ln < p->size;) {
        uint32_t n = 0;
        for (int i = 0; i < ln; i++)
            n = n << 8 | p->data[at + i];
        at += ln;
        if (n == 0 || n > (uint32_t)(p->size - at))
            return 0;
        int type = p->data[at] & 31, ref = p->data[at] >> 5 & 3;
        if (type >= 1 && type <= 5) {
            if (ref)
                return 0;
            seen = 1;
        }
        at += (int)n;
    }
    return seen;
}

/* On the way from the key picture to the place of a skip: what is neither
 * shown nor needed is left out. 1 = this packet goes nowhere.
 * Not with interlaced videos: the two fields of a picture may be two packets,
 * and one of them alone damages the pictures after it. */
static int catch_up(vdec_t *d, const AVCodecParameters *par, const AVPacket *p, double drop_before, double t0, AVRational tb)
{
    if (par->field_order != AV_FIELD_UNKNOWN && par->field_order != AV_FIELD_PROGRESSIVE)
        return 0;
    int early = p->pts != AV_NOPTS_VALUE && p->pts * av_q2d(tb) - t0 < drop_before - 0.001;
    if (early != d->early) {
        d->early = early;
        if (!d->hw)
            d->cc->skip_frame = early || d->skip_level >= 2 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
    }
    return early && d->hw && not_needed(par, p);
}

/* the slot's hardware picture, if it holds one: the display's view first,
 * then the decoder gets its buffer back. Video thread, slot not on screen. */
static void slot_drop_hw(slot_t *s)
{
    gfx_vbuf_destroy(&s->hb);
    av_frame_free(&s->hwf);
    s->hwpic = 0;
}

/* before a decoder is closed: its pictures go back to it. A slot that is
 * still on the screen keeps the display's view of the buffer (the memory
 * stays valid through it, and nothing writes to it any more) until the slot
 * is used again. Video thread, not locked. */
static void slots_drop_hw(void)
{
    pthread_mutex_lock(&V.lk);
    for (int i = 0; i < NSLOT; i++) {
        slot_t *s = &V.slot[i];
        if (s->state == SL_FREE)
            slot_drop_hw(s);
        else
            av_frame_free(&s->hwf);
    }
    pthread_mutex_unlock(&V.lk);
}

/* a decoder's DRM picture -> video layer picture in slot s, without a copy */
static int import_drm(const AVFrame *f, slot_t *s, int sw, int sh, int fit)
{
    const AVDRMFrameDescriptor *dd = (const AVDRMFrameDescriptor *)f->data[0];
    if (!dd || dd->nb_objects != 1 || dd->nb_layers != 1)
        return -1;
    uint64_t mod = dd->objects[0].format_modifier;
    if (mod != 0 && mod != 0x00ffffffffffffffULL) /* linear, or not stated */
        return -1;
    const AVDRMLayerDescriptor *l = &dd->layers[0];
    int n = l->nb_planes;
    if (n < 1 || n > 3)
        return -1;
    uint32_t pitches[3] = { 0 }, offsets[3] = { 0 };
    for (int i = 0; i < n; i++) {
        if (l->planes[i].object_index != 0 || l->planes[i].pitch <= 0 || l->planes[i].offset < 0)
            return -1;
        pitches[i] = (uint32_t)l->planes[i].pitch;
        offsets[i] = (uint32_t)l->planes[i].offset;
    }
    /* hardware pictures are cropped at the right and bottom by their size,
     * at the left and top by these two */
    int cl = (int)f->crop_left, ct = (int)f->crop_top;
    int w = f->width & ~1, h = f->height & ~1;
    if (w < 2 || h < 2 || cl < 0 || ct < 0)
        return -1;
    if (gfx_vbuf_import(&s->hb, cl + w, ct + h, l->format, dd->objects[0].fd, pitches, offsets, n) < 0)
        return -1;
    s->hwf = av_frame_clone(f);
    if (!s->hwf) {
        gfx_vbuf_destroy(&s->hb);
        return -1;
    }
    geometry(w, h, f->sample_aspect_ratio, 0, sw, sh, fit, &s->cx, &s->cy, &s->cw, &s->ch, &s->w, &s->h);
    s->cx += cl;
    s->cy += ct;
    s->bt709 = f->colorspace == AVCOL_SPC_BT709 || (f->colorspace == AVCOL_SPC_UNSPECIFIED && h > 576);
    s->hwpic = 1;
    return 0;
}

/* a DRM picture copied to ordinary memory, for the ways that read pixels */
static const AVFrame *drm_to_cpu(vdec_t *d, const AVFrame *f)
{
    if (!d->swf && !(d->swf = av_frame_alloc()))
        return NULL;
    av_frame_unref(d->swf);
    if (av_hwframe_transfer_data(d->swf, f, 0) < 0)
        return NULL;
    av_frame_copy_props(d->swf, f);
    return d->swf;
}

static void handle_frame(vdec_t *d, AVFrame *f, uint32_t gen)
{
    int64_t ts = f->best_effort_timestamp;
    pthread_mutex_lock(&V.lk);
    if (gen != V.gen || !V.active) {
        pthread_mutex_unlock(&V.lk);
        return;
    }
    double t = ts != AV_NOPTS_VALUE ? ts * av_q2d(V.tb) - V.t0 : d->last_pts + (V.fps > 1 ? 1.0 / V.fps : 0.04);
    d->last_pts = t;
    if (t < V.drop_before - 0.001) { /* before the seek target */
        pthread_mutex_unlock(&V.lk);
        return;
    }
    int must = V.need_first || V.live; /* live: every picture is due now */
    double delay = V.delay;
    pthread_mutex_unlock(&V.lk);

    double lag = must ? 0 : audio_clock() - delay - t;
    int64_t out_us = now_us();
    double since = d->out_us ? (double)(out_us - d->out_us) / 1000.0 : 0; /* ms since the picture before */
    d->out_us = out_us;
    if (!must)
        adapt_skip(d, lag);
    if (!must && lag > LATE_DROP && now_ms() - d->last_conv < 500) {
        pthread_mutex_lock(&V.lk);
        V.ndropped++;
        int starved = now_ms() < d->starve_until;
        if (starved)
            V.nstarve++; /* its data came after its time */
        else
            V.nlate++;
        int say = V.lines < LATE_LINES, ready = V.rq_n, npkt = V.npkt;
        if (say)
            V.lines++;
        pthread_mutex_unlock(&V.lk);
        /* a long time since the picture before: the decoder (or its data)
         * stood still. A short time: the clock moved on without it. */
        if (say)
            LOG("video: dropped at the decoder: picture %.3f s came %.0f ms after its time (%s), %.0f ms after the "
                "picture before it, %.0f ms of that waiting for a free place; %d pictures ready, %d packets waiting, "
                "sound clock measured %.0f ms ago",
                t, lag * 1000.0, starved ? "its data came late" : "data was there", since, (double)d->waited / 1000.0,
                ready, npkt, audio_clock_age());
        return;
    }

    pthread_mutex_lock(&V.lk);
    int si = -1;
    for (;;) {
        if (V.quit || gen != V.gen || !V.active) {
            pthread_mutex_unlock(&V.lk);
            return;
        }
        for (int i = 0; i < NSLOT && si < 0; i++)
            if (V.slot[i].state == SL_FREE)
                si = i;
        if (si >= 0)
            break;
        int64_t w0 = now_us();
        pthread_cond_wait(&V.cv, &V.lk);
        d->waited += now_us() - w0;
    }
    slot_t *s = &V.slot[si];
    s->state = SL_FILLING;
    s->gen = gen;
    int sw = V.scr_w, sh = V.scr_h, fit = V.fit, rot = V.rotation;
    int planes = V.planes && !rot && !d->yuv_failed;
    int want = V.planes;
    pthread_mutex_unlock(&V.lk);
    slot_drop_hw(s); /* the picture this slot held before */

    int w = 0, h = 0, ok = 0;
    int drm = f->format == AV_PIX_FMT_DRM_PRIME, direct = 0;
    const AVFrame *df = f; /* the picture in ordinary memory */
    if (drm) {
        if (planes && !d->no_import) {
            errno = 0;
            direct = ok = import_drm(f, s, sw, sh, fit) == 0;
            if (ok) {
                w = s->w;
                h = s->h;
            } else {
                LOG("video: the display does not take the decoder's pictures as they are (%s), copying them",
                    errno ? strerror(errno) : "another picture layout");
                d->no_import = 1;
            }
        }
        if (!ok && !(df = drm_to_cpu(d, f))) {
            LOG("video: the hardware decoder's picture cannot be read");
            d->hw_refused = 1; /* the software decoder takes over */
            pthread_mutex_lock(&V.lk);
            s->state = SL_FREE;
            pthread_cond_broadcast(&V.cv);
            pthread_mutex_unlock(&V.lk);
            return;
        }
    }
    if (!d->told) { /* once per video: which way its pictures go */
        d->told = 1;
        LOG("video: pictures %s%s", direct   ? "go from the decoder to the display's video layer without a copy"
                                     : planes ? "go to the display's video layer"
                                              : "are drawn by the processor",
            planes ? "" : !want ? " (no video layer)" : rot ? " (rotated video)" : " (no video layer buffer)");
    }
    f = NULL; /* from here on: df */

    if (planes && !ok) {
        ok = render_yuv(&d->cv, df, s, sw, sh, fit) == 0;
        if (ok) {
            w = s->w;
            h = s->h;
        } else {
            LOG("video: no video layer picture for %dx%d %s, drawing pictures instead", df->width, df->height,
                av_get_pix_fmt_name((enum AVPixelFormat)df->format) ? av_get_pix_fmt_name((enum AVPixelFormat)df->format)
                                                                    : "?");
            d->yuv_failed = 1;
        }
    }
    s->yuv = ok;
    if (!ok)
        ok = render_frame(&d->cv, df, rot, sw, sh, fit, &s->px, &s->cap, &w, &h) == 0;
    d->last_conv = now_ms();
    int skip_ms = -1;

    pthread_mutex_lock(&V.lk);
    if (ok && gen == V.gen && V.active && V.rq_n < NSLOT) {
        V.direct = direct;
        s->state = SL_READY;
        s->w = w;
        s->h = h;
        s->pts = t;
        V.rq[(V.rq_head + V.rq_n) % NSLOT] = si;
        V.rq_n++;
        V.first_due = 0;
        notify();
        skip_ms = V.skip_at ? (int)(now_ms() - V.skip_at) : -1;
        V.skip_at = 0;
    } else {
        s->state = SL_FREE;
    }
    pthread_cond_broadcast(&V.cv);
    pthread_mutex_unlock(&V.lk);
    if (skip_ms >= 0)
        LOG("video: picture %.2f s ready %d ms after the skip", t, skip_ms);
}

/* FFmpeg's decoder, or the one of a phone's chip (then cc is only there to be filled) */
static int dec_send(vdec_t *d, const AVPacket *p) { return d->ph ? phdec_send(d->ph, p) : avcodec_send_packet(d->cc, p); }
static int dec_receive(vdec_t *d, AVFrame *f) { return d->ph ? phdec_receive(d->ph, f) : avcodec_receive_frame(d->cc, f); }
static void dec_flush(vdec_t *d, double from, double t0, AVRational tb)
{
    if (d->ph) /* 2 ms less: what is left out here must not be missing because of rounding */
        phdec_flush(d->ph, from > 0 ? (int64_t)((from + t0 - 0.002) / av_q2d(tb)) : AV_NOPTS_VALUE);
    else
        avcodec_flush_buffers(d->cc);
}
static void dec_close(vdec_t *d)
{
    phdec_close(&d->ph);
    avcodec_free_context(&d->cc);
}
static int dec_open_phone(vdec_t *d, const AVCodecParameters *par, AVRational tb, char *name, size_t nn)
{
    pthread_mutex_lock(&V.lk);
    int longest = MAX(V.scr_w, V.scr_h);
    pthread_mutex_unlock(&V.lk);
    if (!phdec_available() || !(d->ph = phdec_open(par, tb, longest)))
        return 0;
    d->cc = avcodec_alloc_context3(NULL);
    d->hw = 1;
    str_copy(name, nn, "h264 (phone)");
    return 1;
}

static void receive_all(vdec_t *d, AVFrame *f, uint32_t gen)
{
    while (dec_receive(d, f) == 0) {
        d->frames++;
        const AVPixFmtDescriptor *pd = av_pix_fmt_desc_get((enum AVPixelFormat)f->format);
        if (f->width > 0 && f->height > 0 && pd &&
            (f->format == AV_PIX_FMT_DRM_PRIME || !(pd->flags & AV_PIX_FMT_FLAG_HWACCEL)))
            handle_frame(d, f, gen);
        av_frame_unref(f);
    }
}

static void *video_main(void *arg)
{
    (void)arg;
    /* after the thread that shows the pictures: this one and the threads the
     * decoder starts have up to NSLOT pictures in hand, that one has none. With
     * equal shares of two slow cores it lost one picture in eight (GT-I9082). */
    if (setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5) < 0)
        LOG("video: cannot set the decoder's priority: %s", strerror(errno));
    vdec_t d;
    memset(&d, 0, sizeof d);
    AVCodecParameters *par = NULL; /* this thread's copy (for the software fallback) */
    AVRational tb = { 1, 1000 };
    uint32_t serial = 0, cur_gen = 0;
    int sent_eof = 0, no_frames = 0, live = 0;
    long left_out = 0;
    AVFrame *f = av_frame_alloc();

    pthread_mutex_lock(&V.lk);
    while (!V.quit) {
        if (serial != V.par_serial) { /* new video (or closed): new decoder */
            serial = V.par_serial;
            avcodec_parameters_free(&par);
            if (V.par && (par = avcodec_parameters_alloc()) && avcodec_parameters_copy(par, V.par) < 0)
                avcodec_parameters_free(&par);
            tb = V.tb;
            int want_hw = V.want_hw;
            live = V.live;
            pthread_mutex_unlock(&V.lk);
            slots_drop_hw();
            dec_close(&d);
            conv_free(&d.cv);
            char name[40] = "";
            d.hw = d.hw_refused = d.no_import = d.told = 0;
            if (par) {
                if (!want_hw || live || !dec_open_phone(&d, par, tb, name, sizeof name))
                    d.cc = open_decoder(par, tb, want_hw, live, &d.hw, name, sizeof name, &d.hw_refused);
                if (d.cc)
                    LOG("video: %s %dx%d, decoder %s%s", avcodec_get_name(par->codec_id), par->width, par->height,
                        name, d.hw == 2 ? " (hardware, tried with the first picture)" : d.hw ? " (hardware)" : "");
                else
                    LOG("video: no decoder for %s", name);
            }
            d.skip_level = d.early = 0;
            d.yuv_failed = 0;
            d.frames = 0;
            d.last_pts = 0;
            d.last_conv = 0;
            pthread_mutex_lock(&V.lk);
            sent_eof = 0;
            no_frames = 0;
            cur_gen = V.gen;
            if (serial == V.par_serial && par) {
                V.hw = d.hw;
                V.failed = d.cc == NULL;
                str_copy(V.codec, sizeof V.codec, name);
                notify();
            }
            continue;
        }
        pnode_t *n = V.head;
        V.busy = 0;
        if (!n) {
            if (d.cc && V.active && V.eof && V.eof_gen == V.gen && !sent_eof) {
                /* end of file: let the decoder hand out its last pictures */
                uint32_t g = V.gen;
                double from = V.drop_before, t0 = V.t0;
                sent_eof = 1;
                pthread_mutex_unlock(&V.lk);
                if (cur_gen != g) {
                    dec_flush(&d, from, t0, tb);
                    cur_gen = g;
                }
                dec_send(&d, NULL);
                receive_all(&d, f, g);
                pthread_mutex_lock(&V.lk);
                if (g == V.gen)
                    V.first_due = 0; /* all pictures were before the place: no more to wait for */
                continue;
            }
            if (d.cc && V.active && !V.eof)
                d.starve_until = -1; /* out of data: set when the next packet comes */
            pthread_cond_wait(&V.cv, &V.lk);
            continue;
        }
        if (d.starve_until < 0)
            d.starve_until = now_ms() + 500;
        V.head = n->next;
        if (!V.head)
            V.tail = NULL;
        V.npkt--;
        V.bytes -= (size_t)n->pkt->size;
        V.busy = 1;
        pthread_cond_broadcast(&V.cv); /* room for the feeder */
        uint32_t g = n->gen;
        if (g != V.gen || !d.cc) { /* stale, or nothing can decode it */
            pthread_mutex_unlock(&V.lk);
            node_free(n);
            pthread_mutex_lock(&V.lk);
            continue;
        }
        double drop_before = V.drop_before, t0 = V.t0;
        pthread_mutex_unlock(&V.lk);

        if (cur_gen != g || sent_eof) { /* after a seek */
            dec_flush(&d, drop_before, t0, tb);
            cur_gen = g;
            sent_eof = 0;
            d.last_conv = 0;
        }
        if (!live && par && catch_up(&d, par, n->pkt, drop_before, t0, tb)) {
            node_free(n);
            pthread_mutex_lock(&V.lk);
            continue;
        }
        long before = d.frames;
        int r = 0;
        int64_t dec0 = now_us();
        d.waited = 0;
        for (int pass = 0; d.cc; pass++) {
            for (int tries = 0;; tries++) {
                r = dec_send(&d, n->pkt);
                if (r != AVERROR(EAGAIN) || tries > 200)
                    break;
                receive_all(&d, f, g);
                if (tries > 2)
                    usleep(2000);
            }
            receive_all(&d, f, g);
            if (!d.hw_refused || pass)
                break;
            /* the stateless decoder does not take this stream (known at its
             * first picture): the software decoder gets the same packet */
            LOG("video: the hardware decoder does not take this video, decoding in software");
            slots_drop_hw();
            dec_close(&d);
            char name[40] = "";
            d.cc = open_decoder(par, tb, 0, live, &d.hw, name, sizeof name, NULL);
            d.hw_refused = 0;
            r = 0;
            pthread_mutex_lock(&V.lk);
            V.hw = 0;
            V.failed = d.cc == NULL;
            str_copy(V.codec, sizeof V.codec, name);
            notify();
            pthread_mutex_unlock(&V.lk);
        }
        node_free(n);
        if (d.frames > before) { /* time for this packet's pictures, without the waits for a free slot */
            double ms = (double)(now_us() - dec0 - d.waited) / 1000.0 / (double)(d.frames - before);
            pthread_mutex_lock(&V.lk);
            V.dec_sum += ms;
            V.dec_n++;
            if (ms > V.dec_max)
                V.dec_max = ms;
            pthread_mutex_unlock(&V.lk);
        }
        long left = d.ph ? phdec_left_out(d.ph) : 0;
        no_frames = d.frames > before || left != left_out ? 0 : no_frames + 1;
        left_out = left;
        if (d.hw && (no_frames > 90 || (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_INVALIDDATA))) {
            /* the hardware decoder does not cope with this stream */
            LOG("video: hardware decoder failed (%d), switching to software", r);
            slots_drop_hw();
            dec_close(&d);
            char name[40] = "";
            d.cc = open_decoder(par, tb, 0, live, &d.hw, name, sizeof name, NULL);
            no_frames = 0;
            pthread_mutex_lock(&V.lk);
            V.hw = 0;
            V.failed = d.cc == NULL;
            str_copy(V.codec, sizeof V.codec, name);
            notify();
            continue; /* locked */
        }
        pthread_mutex_lock(&V.lk);
    }
    pthread_mutex_unlock(&V.lk);
    slots_drop_hw();
    dec_close(&d);
    avcodec_parameters_free(&par);
    conv_free(&d.cv);
    av_frame_free(&d.swf);
    av_frame_free(&f);
    return NULL;
}

int video_init(void)
{
    av_log_set_callback(ff_log);
    V.evfd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    V.quit = 0;
    if (pthread_create(&V.thr, NULL, video_main, NULL) != 0)
        return -1;
    V.started = 1;
    return 0;
}

void video_shutdown(void)
{
    if (!V.started)
        return;
    pthread_mutex_lock(&V.lk);
    V.quit = 1;
    pthread_cond_broadcast(&V.cv);
    pthread_mutex_unlock(&V.lk);
    pthread_join(V.thr, NULL);
    V.started = 0;
    pthread_mutex_lock(&V.lk);
    queue_clear();
    for (int i = 0; i < NSLOT; i++) {
        free(V.slot[i].px);
        gfx_vbuf_destroy(&V.slot[i].vb);
        gfx_vbuf_destroy(&V.slot[i].hb);
        av_frame_free(&V.slot[i].hwf);
        memset(&V.slot[i], 0, sizeof V.slot[i]);
    }
    V.shown = -1;
    V.scan = -1;
    V.rq_n = 0;
    avcodec_parameters_free(&V.par);
    pthread_mutex_unlock(&V.lk);
}

/* ------------------------------------------------------------------ */
/* UI thread                                                            */
/* ------------------------------------------------------------------ */

int video_event_fd(void)
{
    return V.evfd;
}

void video_take_events(void)
{
    uint64_t v;
    if (V.evfd >= 0 && read(V.evfd, &v, sizeof v) < 0) {
        /* EAGAIN: nothing new */
    }
}

void video_set_screen(int w, int h, int fit)
{
    pthread_mutex_lock(&V.lk);
    V.scr_w = MAX(w, 16);
    V.scr_h = MAX(h, 16);
    V.fit = CLAMP(fit, 0, VFIT_COUNT - 1);
    pthread_mutex_unlock(&V.lk);
}

void video_set_delay(double sec)
{
    pthread_mutex_lock(&V.lk);
    V.delay = sec;
    pthread_mutex_unlock(&V.lk);
}

double video_clock(void)
{
    pthread_mutex_lock(&V.lk);
    double d = V.delay;
    pthread_mutex_unlock(&V.lk);
    return audio_clock() - d;
}

static void fill_out(vframe_t *out, int s) /* locked */
{
    const slot_t *p = &V.slot[s];
    memset(out, 0, sizeof *out);
    out->w = p->w;
    out->h = p->h;
    out->pts = p->pts;
    out->slot = s;
    out->seq = V.seq;
    if (p->yuv) {
        out->vb = p->hwpic ? &p->hb : &p->vb;
        out->sx = p->cx;
        out->sy = p->cy;
        out->sw = p->cw;
        out->sh = p->ch;
        out->bt709 = p->bt709;
    } else {
        out->px = p->px;
    }
}

void video_set_planes(int on)
{
    pthread_mutex_lock(&V.lk);
    V.planes = on && gfx_vlayer_format() != 0;
    pthread_mutex_unlock(&V.lk);
}

void video_scanout(int slot)
{
    pthread_mutex_lock(&V.lk);
    int old = V.scan;
    V.scan = slot;
    if (old >= 0 && old != slot && old != V.shown && V.slot[old].state == SL_SHOWN) {
        V.slot[old].state = SL_FREE;
        pthread_cond_broadcast(&V.cv);
    }
    pthread_mutex_unlock(&V.lk);
}

int video_take(vframe_t *out, double *wait)
{
    pthread_mutex_lock(&V.lk);
    int live = V.live;
    pthread_mutex_unlock(&V.lk);
    double clk = live ? 0 : video_clock(), age = live ? -1 : audio_clock_age();
    int got = 0;
    char late[520] = "";
    pthread_mutex_lock(&V.lk);
    while (live && V.rq_n > 1) { /* live: only the newest picture matters */
        V.slot[V.rq[V.rq_head]].state = SL_FREE;
        V.rq_head = (V.rq_head + 1) % NSLOT;
        V.rq_n--;
        V.ndropped++;
    }
    if (live && V.rq_n > 0)
        V.need_first = 1;
    while (V.rq_n > 0) {
        int s = V.rq[V.rq_head];
        if (!V.need_first && V.slot[s].pts > clk + DUE_SLACK)
            break;
        /* The next one is due too. A little late (the UI thread was busy for
         * a moment): both are shown, one refresh after the other, and nothing
         * is lost. Far behind: this one is passed over. */
        if (!V.need_first && V.rq_n > 1 && V.slot[s].pts < clk - SKIP_LATE &&
            V.slot[V.rq[(V.rq_head + 1) % NSLOT]].pts <= clk + DUE_SLACK) {
            if (V.lines < LATE_LINES) {
                V.lines++;
                snprintf(late, sizeof late,
                         "video: dropped at the display: picture %.3f s was %.0f ms after its time and the next one "
                         "was due too; %.0f ms since the last picture was taken:%s",
                         V.slot[s].pts, (clk - V.slot[s].pts) * 1000.0,
                         V.took_us ? (double)(now_us() - V.took_us) / 1000.0 : 0.0, V.trace[0] ? V.trace : " nothing timed");
            }
            V.slot[s].state = SL_FREE;
            V.rq_head = (V.rq_head + 1) % NSLOT;
            V.rq_n--;
            V.ndropped++;
            V.nskip++;
            continue;
        }
        if (V.shown >= 0 && V.shown != V.scan) /* still on the video layer: freed by video_scanout() */
            V.slot[V.shown].state = SL_FREE;
        if (!V.need_first && !live) {
            double ms = (clk - V.slot[s].pts) * 1000.0;
            V.due_sum += ms;
            V.due_n++;
            if (ms > V.due_max)
                V.due_max = ms;
            V.hist[ms <= 8 ? 0 : ms <= 17 ? 1 : ms <= 33 ? 2 : ms <= 50 ? 3 : 4]++;
            /* one line for a late picture: what this thread did meanwhile */
            if (ms > LATE_LOG * 1000.0 && V.lines < LATE_LINES && !late[0]) {
                V.lines++;
                snprintf(late, sizeof late,
                         "video: late: picture %.3f s taken %.0f ms after its time, %d more ready; %.0f ms since the "
                         "last picture was taken:%s; sound clock measured %.0f ms ago",
                         V.slot[s].pts, ms, V.rq_n - 1, V.took_us ? (double)(now_us() - V.took_us) / 1000.0 : 0.0,
                         V.trace[0] ? V.trace : " nothing timed", age);
            }
        }
        V.trace[0] = 0;
        V.took_us = now_us();
        V.shown = s;
        V.seq++;
        V.slot[s].state = SL_SHOWN;
        V.rq_head = (V.rq_head + 1) % NSLOT;
        V.rq_n--;
        V.need_first = 0;
        V.nshown++;
        got = 1;
        break;
    }
    if (got) {
        pthread_cond_broadcast(&V.cv); /* a slot is free again */
        if (out)
            fill_out(out, V.shown);
    }
    if (wait)
        *wait = V.rq_n > 0 && !live ? V.slot[V.rq[V.rq_head]].pts - clk : -1;
    /* every 10 s while pictures are being lost (and once near the start) */
    char line[240] = "";
    if (V.active && !live && V.nshown > 0 && now_ms() - V.rep_at >= 10000) {
        if (V.rep_first || V.ndropped != V.rep_dropped || V.hist[3] + V.hist[4] > 0 || V.lines > 0) {
            stats_line(line, sizeof line, "");
        } else { /* a quiet 10 s: no line, the counts start again */
            char quiet[400];
            stats_line(quiet, sizeof quiet, "");
        }
    }
    pthread_mutex_unlock(&V.lk);
    if (late[0])
        LOG("%s", late);
    if (line[0])
        LOG("%s", line);
    return got;
}

double video_next_wait(void)
{
    pthread_mutex_lock(&V.lk);
    int has = V.rq_n > 0 && !V.live;
    double pts = has ? V.slot[V.rq[V.rq_head]].pts : 0;
    pthread_mutex_unlock(&V.lk);
    return has ? pts - video_clock() : -1;
}

/* locked: one more entry in the list of what happened since the last picture */
static void trace_add(const char *what, double ms)
{
    size_t k = strlen(V.trace);
    if (k + 40 < sizeof V.trace)
        snprintf(V.trace + k, sizeof V.trace - k, " %s %.0f,", what, ms);
}

void video_note_far(double wait)
{
    char line[300] = "";
    double age = audio_clock_age();
    pthread_mutex_lock(&V.lk);
    if (V.active && !V.live && !V.eof && !V.need_first && V.nshown > 0 && V.lines < LATE_LINES) {
        int nfree = 0, nfill = 0, nshown = 0;
        for (int i = 0; i < NSLOT; i++) {
            nfree += V.slot[i].state == SL_FREE;
            nfill += V.slot[i].state == SL_FILLING;
            nshown += V.slot[i].state == SL_SHOWN;
        }
        V.lines++;
        if (wait < 0)
            snprintf(line, sizeof line,
                     "video: no picture ready %.0f ms after the last one was taken (places: %d free, %d being filled, "
                     "%d shown); sound clock measured %.0f ms ago",
                     V.took_us ? (double)(now_us() - V.took_us) / 1000.0 : 0.0, nfree, nfill, nshown, age);
        else
            snprintf(line, sizeof line,
                     "video: the next picture is %.0f ms ahead of the sound clock, %d ready, %.0f ms after the last one "
                     "was taken; sound clock measured %.0f ms ago",
                     wait * 1000.0, V.rq_n, V.took_us ? (double)(now_us() - V.took_us) / 1000.0 : 0.0, age);
    }
    pthread_mutex_unlock(&V.lk);
    if (line[0])
        LOG("%s", line);
}

void video_note_wait(int asked_ms, int slept_ms)
{
    pthread_mutex_lock(&V.lk);
    if (V.active && !V.live && slept_ms >= 3) {
        char w[40];
        snprintf(w, sizeof w, "sleep (asked %d)", asked_ms);
        trace_add(w, slept_ms);
        if (slept_ms - asked_ms > V.step_max) { /* woken later than asked for */
            V.step_max = slept_ms - asked_ms;
            str_copy(V.step, sizeof V.step, "overslept");
        }
    }
    pthread_mutex_unlock(&V.lk);
}

void video_note_show(double ms)
{
    pthread_mutex_lock(&V.lk);
    if (ms >= 3)
        trace_add("display", ms);
    V.show_sum += ms;
    V.show_n++;
    if (ms > V.show_max)
        V.show_max = ms;
    pthread_mutex_unlock(&V.lk);
}

void video_note_step(const char *name, double ms)
{
    pthread_mutex_lock(&V.lk);
    if (V.active && !V.live && ms >= 3)
        trace_add(name, ms);
    if (V.active && !V.live && ms > V.step_max) {
        V.step_max = ms;
        str_copy(V.step, sizeof V.step, name);
    }
    pthread_mutex_unlock(&V.lk);
}

int video_current(vframe_t *out)
{
    pthread_mutex_lock(&V.lk);
    int ok = V.shown >= 0 && (V.slot[V.shown].yuv || V.slot[V.shown].px);
    if (ok)
        fill_out(out, V.shown);
    pthread_mutex_unlock(&V.lk);
    return ok;
}

void video_get_info(vinfo_t *vi)
{
    memset(vi, 0, sizeof *vi);
    pthread_mutex_lock(&V.lk);
    vi->active = V.active;
    if (V.par) {
        vi->width = V.par->width;
        vi->height = V.par->height;
    }
    vi->rotation = V.rotation;
    vi->fps = V.fps;
    str_copy(vi->codec, sizeof vi->codec, V.codec);
    vi->hw = V.hw;
    vi->direct = V.hw && V.direct;
    vi->failed = V.failed;
    vi->shown = V.nshown;
    vi->dropped = V.ndropped;
    vi->late = V.nlate;
    vi->starved = V.nstarve;
    vi->skipped = V.nskip;
    pthread_mutex_unlock(&V.lk);
}

/* ------------------------------------------------------------------ */
/* subtitles                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    double start, end;
    int src;
    char *text;
} cue_t;

#define MAX_CUES 20000

static struct {
    pthread_mutex_t lk;
    cue_t *c;
    int n, cap;
} S = { .lk = PTHREAD_MUTEX_INITIALIZER };

void sub_clear(void)
{
    pthread_mutex_lock(&S.lk);
    for (int i = 0; i < S.n; i++)
        free(S.c[i].text);
    S.n = 0;
    pthread_mutex_unlock(&S.lk);
}

/* markup -> plain text: <i>, <font ...>, {\an8}, \N line breaks */
static void sub_clean(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 1 < n; p++) {
        if (*p == '<' && (isalpha((unsigned char)p[1]) || p[1] == '/')) {
            const char *e = strchr(p, '>');
            if (e && e - p < 80) {
                p = e;
                continue;
            }
        }
        if (*p == '{') {
            const char *e = strchr(p, '}');
            if (e) {
                p = e;
                continue;
            }
        }
        if (*p == '\\' && (p[1] == 'N' || p[1] == 'n')) {
            out[o++] = '\n';
            p++;
            continue;
        }
        if (*p == '\\' && p[1] == 'h') {
            out[o++] = ' ';
            p++;
            continue;
        }
        if (*p == '\r' || *p == '\t')
            continue;
        out[o++] = *p;
    }
    out[o] = 0;
    /* trim, and no empty lines */
    char *r = out, *w = out;
    while (*r == ' ' || *r == '\n')
        r++;
    while (*r) {
        if (*r == '\n' && w > out && w[-1] == '\n') {
            r++;
            continue;
        }
        *w++ = *r++;
    }
    while (w > out && (w[-1] == ' ' || w[-1] == '\n'))
        w--;
    *w = 0;
}

void sub_add(int src, double start, double end, const char *text)
{
    char clean[1024];
    sub_clean(text, clean, sizeof clean);
    if (!clean[0] || end <= start)
        return;
    pthread_mutex_lock(&S.lk);
    /* position: after every cue starting at or before `start` */
    int lo = 0, hi = S.n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (S.c[mid].start <= start)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (int i = lo - 1; i >= 0 && start - S.c[i].start < 0.002; i--)
        if (S.c[i].src == src && !strcmp(S.c[i].text, clean)) { /* seen before (after a seek) */
            pthread_mutex_unlock(&S.lk);
            return;
        }
    if (S.n >= MAX_CUES) {
        pthread_mutex_unlock(&S.lk);
        return;
    }
    if (S.n == S.cap) {
        S.cap = S.cap ? S.cap * 2 : 256;
        S.c = xrealloc(S.c, (size_t)S.cap * sizeof *S.c);
    }
    memmove(&S.c[lo + 1], &S.c[lo], (size_t)(S.n - lo) * sizeof *S.c);
    S.c[lo] = (cue_t){ start, end, src, xstrdup(clean) };
    S.n++;
    pthread_mutex_unlock(&S.lk);
}

void sub_add_ass(int src, double start, double end, const char *ass)
{
    /* "ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,Effect,Text" */
    int skip = strncmp(ass, "Dialogue:", 9) ? 8 : 9;
    const char *p = ass;
    for (int i = 0; i < skip && p; i++) {
        p = strchr(p, ',');
        if (p)
            p++;
    }
    sub_add(src, start, end, p ? p : ass);
}

int sub_text_at(int src, double t, char *buf, size_t n)
{
    buf[0] = 0;
    pthread_mutex_lock(&S.lk);
    int lo = 0, hi = S.n;
    while (lo < hi) { /* first cue starting after t */
        int mid = (lo + hi) / 2;
        if (S.c[mid].start <= t)
            lo = mid + 1;
        else
            hi = mid;
    }
    int idx[3], k = 0;
    for (int i = lo - 1; i >= 0 && i >= lo - 40 && k < 3; i--)
        if (S.c[i].src == src && S.c[i].end > t)
            idx[k++] = i;
    size_t o = 0;
    for (int j = k - 1; j >= 0; j--) { /* in time order */
        int w = snprintf(buf + o, n - o, "%s%s", o ? "\n" : "", S.c[idx[j]].text);
        if (w < 0 || (size_t)w >= n - o)
            break;
        o += (size_t)w;
    }
    pthread_mutex_unlock(&S.lk);
    return buf[0] != 0;
}

static int utf8_valid(const unsigned char *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        unsigned c = s[i];
        int k = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (k < 0 || i + (size_t)k >= n)
            return 0;
        for (int j = 1; j <= k; j++)
            if ((s[i + (size_t)j] & 0xC0) != 0x80)
                return 0;
        i += (size_t)k + 1;
    }
    return 1;
}

static double srt_time(int h, int m, int s, int ms)
{
    return h * 3600.0 + m * 60.0 + s + ms / 1000.0;
}

int sub_load_srt(const char *path, int src)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    struct stat st;
    if (fstat(fileno(f), &st) < 0 || st.st_size <= 0 || st.st_size > 8 * 1024 * 1024) {
        fclose(f);
        return -1;
    }
    size_t n = (size_t)st.st_size;
    char *raw = xmalloc(n + 1);
    n = fread(raw, 1, n, f);
    fclose(f);
    raw[n] = 0;
    char *text = raw;
    if (!utf8_valid((unsigned char *)raw, n)) { /* Windows-1252 / Latin-1 file */
        text = xmalloc(n * 2 + 1);
        size_t o = 0;
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)raw[i];
            if (c < 0x80) {
                text[o++] = (char)c;
            } else {
                text[o++] = (char)(0xC0 | (c >> 6));
                text[o++] = (char)(0x80 | (c & 0x3F));
            }
        }
        text[o] = 0;
        free(raw);
        raw = text;
    }
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        text += 3;

    int count = 0;
    char cue[1024];
    double a = 0, b = 0;
    int in_cue = 0;
    size_t cl = 0;
    char *save = NULL;
    /* strtok_r skips empty lines, so cue ends are found by the next "-->" line */
    for (char *line = strtok_r(text, "\n", &save);; line = strtok_r(NULL, "\n", &save)) {
        if (line) {
            size_t ll = strlen(line);
            if (ll && line[ll - 1] == '\r')
                line[--ll] = 0;
        }
        int h1, m1, s1, ms1, h2, m2, s2, ms2;
        int is_time = line && strstr(line, "-->") &&
                      sscanf(line, "%d:%d:%d%*[,.]%d --> %d:%d:%d%*[,.]%d", &h1, &m1, &s1, &ms1, &h2, &m2, &s2,
                             &ms2) == 8;
        if (!line || is_time) {
            if (in_cue && cl) {
                /* the index line of the next cue ended up in this cue's text */
                char *last = strrchr(cue, '\n');
                const char *tail = last ? last + 1 : cue;
                int digits = *tail != 0;
                for (const char *p = tail; *p; p++)
                    if (!isdigit((unsigned char)*p))
                        digits = 0;
                if (digits && line) {
                    if (last)
                        *last = 0;
                    else
                        cue[0] = 0;
                }
                sub_add(src, a, b, cue);
                count++;
            }
            if (!line)
                break;
            a = srt_time(h1, m1, s1, ms1);
            b = srt_time(h2, m2, s2, ms2);
            in_cue = 1;
            cl = 0;
            cue[0] = 0;
            continue;
        }
        if (in_cue) {
            int w = snprintf(cue + cl, sizeof cue - cl, "%s%s", cl ? "\n" : "", line);
            if (w > 0 && (size_t)w < sizeof cue - cl)
                cl += (size_t)w;
        }
    }
    free(raw);
    return count;
}

static int cmp_label(const void *a, const void *b)
{
    return natcmp((const char *)a, (const char *)b);
}

int sub_find_files(const char *video, char (*paths)[1024], char (*labels)[48], int max)
{
    char *dir = path_dirname_dup(video);
    const char *base = path_basename(video);
    const char *dot = strrchr(base, '.');
    size_t bl = dot ? (size_t)(dot - base) : strlen(base);
    DIR *d = opendir(dir);
    int n = 0;
    struct {
        char name[512];
    } found[16];
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) && n < (int)ARRAY_LEN(found) && n < max) {
            const char *nm = de->d_name;
            size_t nl = strlen(nm);
            if (nl < bl + 4 || strncasecmp(nm, base, bl) || !str_ends_with_ci(nm, ".srt"))
                continue;
            if (nl > bl + 4 && nm[bl] != '.') /* "name2.srt" belongs to another video */
                continue;
            str_copy(found[n].name, sizeof found[n].name, nm);
            n++;
        }
        closedir(d);
    }
    qsort(found, (size_t)n, sizeof found[0], cmp_label);
    for (int i = 0; i < n; i++) {
        snprintf(paths[i], 1024, "%s/%s", dir, found[i].name);
        /* "name.en.srt" -> "English"; "name.srt" -> "Subtitles file" */
        char mid[64] = "";
        size_t ml = strlen(found[i].name) - bl - 4;
        if (ml > 1 && ml < sizeof mid) {
            memcpy(mid, found[i].name + bl + 1, ml - 1);
            mid[ml - 1] = 0;
            char *dot2 = strchr(mid, '.'); /* "en.forced" */
            if (dot2)
                *dot2 = 0;
        }
        const char *ln = lang_name(mid);
        snprintf(labels[i], 48, "%s", *ln ? ln : "Subtitles file");
    }
    free(dir);
    return n;
}

/* ------------------------------------------------------------------ */
/* self test                                                            */
/* ------------------------------------------------------------------ */

int video_decode_test(const char *path)
{
    media_init();
    AVFormatContext *fmt = NULL;
    vdec_t d;
    memset(&d, 0, sizeof d);
    AVPacket *pkt = av_packet_alloc();
    AVFrame *f = av_frame_alloc();
    uint32_t *px = NULL;
    size_t cap = 0;
    int ret = 1;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0) {
        printf("FAIL %s: cannot open\n", path);
        goto out;
    }
    avformat_find_stream_info(fmt, NULL);
    int vi = media_video_stream(fmt);
    if (vi < 0) {
        printf("FAIL %s: no video stream\n", path);
        goto out;
    }
    AVStream *st = fmt->streams[vi];
    char name[40] = "";
    /* TM_VIDEO_TEST_SECS=N: only N seconds, and every picture as a phone's screen on its side needs it */
    const char *lim = getenv("TM_VIDEO_TEST_SECS");
    if (lim)
        V.scr_w = 800, V.scr_h = 480;
    if (!dec_open_phone(&d, st->codecpar, st->time_base, name, sizeof name))
        d.cc = open_decoder(st->codecpar, st->time_base, 0, 0, &d.hw, name, sizeof name, NULL);
    if (!d.cc) {
        printf("FAIL %s: no decoder (%s)\n", path, name);
        goto out;
    }
    int ai = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, vi, NULL, 0);
    int rot = media_stream_rotation(st);
    double t0 = fmt->start_time != AV_NOPTS_VALUE ? fmt->start_time / (double)AV_TIME_BASE : 0;
    double dur = media_duration(fmt, vi);
    long frames = 0, apkts = 0, converted = 0, back = 0, through = 0, large = 0;
    int64_t c0 = now_ms(), prev = AV_NOPTS_VALUE;
    for (;;) {
        int r = av_read_frame(fmt, pkt), e;
        if (r >= 0 && pkt->stream_index == ai)
            apkts++;
    again:
        e = r < 0 ? dec_send(&d, NULL) : pkt->stream_index == vi ? dec_send(&d, pkt) : 0;
        while (dec_receive(&d, f) == 0) {
            int64_t ts = f->best_effort_timestamp;
            back += ts != AV_NOPTS_VALUE && prev != AV_NOPTS_VALUE && ts <= prev;
            prev = ts;
            large += f->width > st->codecpar->width || f->height > st->codecpar->height;
            if (lim) {
                int w, h;
                frames++;
                converted += render_frame(&d.cv, f, rot, 800, 480, VFIT_FIT, &px, &cap, &w, &h) == 0;
            } else if (frames++ % 10 == 0) { /* every conversion path: fit, fill, stretch */
                int w, h;
                if (render_frame(&d.cv, f, rot, 640, 360, (int)(frames / 10 % VFIT_COUNT), &px, &cap, &w, &h) == 0) {
                    converted++;
                    for (int i = 0; i < w * h; i++)
                        through += px[i] < 0xFF000000u;
                }
            }
            av_frame_unref(f);
        }
        if (e == AVERROR(EAGAIN))
            goto again;
        if (r >= 0)
            av_packet_unref(pkt);
        if (r < 0 || (lim && now_ms() - c0 > atoi(lim) * 1000))
            break;
    }
    double secs = (now_ms() - c0) / 1000.0;
    if (lim)
        printf("%s: %ld pictures of %dx%d decoded and scaled in %.1f s: %.1f/s\n", name, frames, st->codecpar->width, st->codecpar->height,
               secs, (double)frames / secs);
    /* seek to the middle: decode from the keyframe before it up to the target */
    double target = dur > 2 ? dur / 2 : 0, landed = -1;
    int64_t ts = (int64_t)((target + t0) * AV_TIME_BASE);
    avformat_seek_file(fmt, -1, INT64_MIN, ts, ts, 0);
    dec_flush(&d, target, t0, st->time_base);
    for (int i = 0; i < 2000 && landed < 0; i++) {
        int r = av_read_frame(fmt, pkt);
        int e;
    more:
        e = r < 0 ? dec_send(&d, NULL) : pkt->stream_index == vi ? dec_send(&d, pkt) : 0;
        while (landed < 0 && dec_receive(&d, f) == 0) {
            double t = f->best_effort_timestamp != AV_NOPTS_VALUE
                           ? f->best_effort_timestamp * av_q2d(st->time_base) - t0
                           : -1;
            if (t >= target - 0.001)
                landed = t;
            av_frame_unref(f);
        }
        if (e == AVERROR(EAGAIN) && landed < 0)
            goto more;
        if (r >= 0)
            av_packet_unref(pkt);
        if (r < 0)
            break;
    }
    int seek_ok = landed >= 0 && landed - target < 1.0;
    char spaths[4][1024], slabels[4][48];
    int nsub = sub_find_files(path, spaths, slabels, 4), ncues = 0;
    for (int i = 0; i < nsub; i++) {
        int c = sub_load_srt(spaths[i], SUB_SRC_FILE + i);
        if (c > 0)
            ncues += c;
    }
    int ntext = 0;
    for (unsigned i = 0; i < fmt->nb_streams; i++)
        ntext += fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE;
    char cue[256] = "";
    if (nsub)
        sub_text_at(SUB_SRC_FILE, 1.0, cue, sizeof cue);
    for (char *p = cue; *p; p++)
        if (*p == '\n')
            *p = '|';
    printf("OK   %s\n     video=%s %dx%d rot=%d fps=%.2f duration=%.2fs frames=%ld converted=%ld speed=%.1fx "
           "realtime\n     seek=%s (target %.2fs, first picture %.3fs) audio=%s (%ld packets) subtitle streams=%d "
           "srt files=%d cues=%d first='%s'\n",
           path, name, st->codecpar->width, st->codecpar->height, rot, av_q2d(st->avg_frame_rate), dur, frames,
           converted, secs > 0.001 && dur > 0 ? dur / secs : 0.0, seek_ok ? "ok" : "FAILED", target, landed,
           ai >= 0 ? avcodec_get_name(fmt->streams[ai]->codecpar->codec_id) : "none", apkts, ntext, nsub, ncues,
           cue);
    if (back && d.ph) /* FFmpeg's decoder only says what is in the file */
        printf("FAIL %ld pictures of the phone's decoder have a time before the one shown before them\n", back);
    if (large)
        printf("FAIL %ld pictures are larger than the video says: the rest of their blocks of 16 shows\n", large);
    if (through)
        printf("FAIL pictures with holes\n");
    ret = frames > 0 && converted > 0 && seek_ok && !(back && d.ph) && !large && !through ? 0 : 1;
out:
    free(px);
    conv_free(&d.cv);
    dec_close(&d);
    av_frame_free(&f);
    av_packet_free(&pkt);
    avformat_close_input(&fmt);
    sub_clear();
    return ret;
}

/* --skip-test: skips in a video with sound: the sound may only go on once the
 * first picture is there, and that one is where it should be. The output "null"
 * takes the sound at once, so a sound that does not wait is seen at once. */
int video_skip_selftest(const char *path)
{
    /* the clip has a key picture every 5 s: {from, to, where it has to end} */
    static const double at[][3] = { { 0, 14.4, 15 }, { 15, 8, 8 }, { 8, 9.5, 9.5 }, { 3, 18, 18 }, { 18, 0, 0 }, { 2, 5.2, 5.2 } };
    audio_output_t o = { .id = "null", .label = "null", .pcm = { "null" } };
    int bad = 0;
    if (audio_init() < 0 || video_init() < 0)
        return 1;
    audio_set_output(&o);
    video_set_screen(640, 360, VFIT_FIT);
    for (unsigned i = 0; i < sizeof at / sizeof *at; i++) {
        video_opts_t vo = { .astream = -1, .sstream = -1 };
        audio_status_t st;
        audio_play_video(path, at[i][0], 1, &vo);
        int64_t t0 = now_ms();
        do {
            usleep(2000);
            audio_get_status(&st);
        } while (st.state != AS_PAUSED && now_ms() - t0 < 5000);
        t0 = now_ms();
        audio_seek(at[i][1]);
        audio_set_paused(0);
        vframe_t f = { .pts = -1 };
        int early = 0, got = 0;
        while (!got && now_ms() - t0 < 6000) {
            double clk = audio_clock(); /* first the clock: when it has moved, the picture must be there */
            got = video_take(&f, NULL);
            early |= !got && clk > at[i][2] + 0.01;
            usleep(500);
        }
        int ms = (int)(now_ms() - t0), ok = got && !early && fabs(f.pts - at[i][2]) < 0.06;
        int goes = 0; /* or it is over already: "null" takes the last seconds in a moment */
        for (t0 = now_ms(); ok && !goes && now_ms() - t0 < 3000; usleep(1000)) {
            audio_get_status(&st);
            goes = audio_clock() >= at[i][2] + 0.2 || st.state == AS_STOPPED;
        }
        printf("skip from %.1f to %.1f s: picture %.2f s after %d ms, sound %s, %s\n", at[i][0], at[i][1], f.pts, ms,
               early ? "TOO EARLY" : goes ? "after it" : "MISSING", ok && goes ? "ok" : "WRONG");
        bad += !(ok && goes);
        audio_stop();
    }
    audio_shutdown();
    video_shutdown();
    return bad > 0;
}
