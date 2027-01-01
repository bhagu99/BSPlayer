/* media.c - metadata probing and album-art decoding (FFmpeg) */
#include "media.h"
#include "util.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <math.h>

#include "gfx.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/log.h>
#include <libswscale/swscale.h>

void media_init(void)
{
    av_log_set_level(getenv("TINYMUSIC_FFMPEG_DEBUG") ? AV_LOG_INFO : AV_LOG_ERROR);
}

static const char *tag(AVFormatContext *fmt, int si, const char *key)
{
    AVDictionaryEntry *e = av_dict_get(fmt->metadata, key, NULL, 0);
    if ((!e || !e->value[0]) && si >= 0 && si < (int)fmt->nb_streams)
        e = av_dict_get(fmt->streams[si]->metadata, key, NULL, 0);
    return (e && e->value[0]) ? e->value : NULL;
}

void media_fill_tags(AVFormatContext *fmt, int si, media_info_t *mi)
{
    const char *t = tag(fmt, si, "title");
    const char *a = tag(fmt, si, "artist");
    if (!a)
        a = tag(fmt, si, "album_artist");
    if (!a)
        a = tag(fmt, si, "composer");
    const char *b = tag(fmt, si, "album");
    str_copy(mi->title, sizeof mi->title, t);
    str_copy(mi->artist, sizeof mi->artist, a);
    str_copy(mi->album, sizeof mi->album, b);
}

double media_duration(AVFormatContext *fmt, int si)
{
    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
        return fmt->duration / (double)AV_TIME_BASE;
    if (si >= 0 && si < (int)fmt->nb_streams) {
        AVStream *st = fmt->streams[si];
        if (st->duration != AV_NOPTS_VALUE && st->duration > 0)
            return st->duration * av_q2d(st->time_base);
    }
    return 0;
}

int media_probe(const char *path, media_info_t *mi)
{
    memset(mi, 0, sizeof *mi);
    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0)
        return -1;
    int si = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    double d = media_duration(fmt, si);
    if (d <= 0) {
        /* CBR MP3 without a Xing header: estimate from a few frames */
        if (avformat_find_stream_info(fmt, NULL) >= 0) {
            si = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
            d = media_duration(fmt, si);
        }
    }
    if (si < 0) {
        avformat_close_input(&fmt);
        return -1;
    }
    media_fill_tags(fmt, si, mi);
    mi->duration = (int)(d + 0.5);
    avformat_close_input(&fmt);
    return 0;
}

int media_video_stream(AVFormatContext *fmt)
{
    int best = -1;
    int64_t best_score = -1;
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        AVStream *st = fmt->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO || (st->disposition & AV_DISPOSITION_ATTACHED_PIC))
            continue;
        if (st->codecpar->codec_id == AV_CODEC_ID_MJPEG || st->codecpar->codec_id == AV_CODEC_ID_PNG) {
            /* cover art stored as a one-frame stream (no attached-pic flag) */
            if (st->nb_frames == 1)
                continue;
        }
        int64_t score = (int64_t)st->codecpar->width * st->codecpar->height;
        if (st->disposition & AV_DISPOSITION_DEFAULT)
            score += (int64_t)1 << 40;
        if (score > best_score) {
            best_score = score;
            best = (int)i;
        }
    }
    return best;
}

int media_stream_rotation(AVStream *st)
{
    const int32_t *m = NULL;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 30, 100)
    const AVPacketSideData *sd = av_packet_side_data_get(st->codecpar->coded_side_data,
                                                         st->codecpar->nb_coded_side_data,
                                                         AV_PKT_DATA_DISPLAYMATRIX);
    if (sd && sd->size >= 9 * sizeof(int32_t))
        m = (const int32_t *)sd->data;
#else
    m = (const int32_t *)av_stream_get_side_data(st, AV_PKT_DATA_DISPLAYMATRIX, NULL);
#endif
    if (!m)
        return 0;
    double r = -av_display_rotation_get(m);
    if (isnan(r))
        return 0;
    int d = (int)lround(r / 90.0) * 90;
    d %= 360;
    if (d < 0)
        d += 360;
    return d;
}

int media_probe_video(const char *path, media_info_t *mi)
{
    memset(mi, 0, sizeof *mi);
    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0)
        return -1;
    int vi = media_video_stream(fmt);
    double d = media_duration(fmt, vi);
    if (vi < 0 || fmt->streams[vi]->codecpar->width <= 0 || d <= 0) {
        /* MPEG-TS, AVI, ...: the header does not say everything */
        if (avformat_find_stream_info(fmt, NULL) >= 0) {
            vi = media_video_stream(fmt);
            d = media_duration(fmt, vi);
        }
    }
    if (vi < 0) {
        avformat_close_input(&fmt);
        return -1;
    }
    AVStream *st = fmt->streams[vi];
    media_fill_tags(fmt, vi, mi);
    mi->duration = (int)(d + 0.5);
    mi->is_video = 1;
    mi->width = st->codecpar->width;
    mi->height = st->codecpar->height;
    AVRational fr = st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0 ? st->avg_frame_rate : st->r_frame_rate;
    mi->fps = fr.num > 0 && fr.den > 0 ? av_q2d(fr) : 0;
    if (mi->fps > 1000)
        mi->fps = 0;
    mi->rotation = media_stream_rotation(st);
    const AVCodecDescriptor *cd = avcodec_descriptor_get(st->codecpar->codec_id);
    str_copy(mi->vcodec, sizeof mi->vcodec, cd ? cd->name : "unknown");
    avformat_close_input(&fmt);
    return 0;
}

/* ---------------- video thumbnails ---------------- */

/* next decoded picture of stream vi (after a seek) */
static int decode_one(AVFormatContext *fmt, AVCodecContext *cc, int vi, AVPacket *pkt, AVFrame *f)
{
    for (int n = 0; n < 900; n++) {
        int r = av_read_frame(fmt, pkt);
        if (r < 0) {
            avcodec_send_packet(cc, NULL);
            return avcodec_receive_frame(cc, f) == 0 ? 0 : -1;
        }
        if (pkt->stream_index != vi) {
            av_packet_unref(pkt);
            continue;
        }
        avcodec_send_packet(cc, pkt);
        av_packet_unref(pkt);
        if (avcodec_receive_frame(cc, f) == 0)
            return 0;
    }
    return -1;
}

/* frame -> tw x th 0xFFRRGGBB, upright and cropped to fill */
static uint32_t *thumb_pixels(const AVFrame *f, AVRational sar, int rot, int tw, int th)
{
    double dw = f->width, dh = f->height;
    if (sar.num > 0 && sar.den > 0)
        dw = dw * sar.num / sar.den;
    int quarter = rot == 90 || rot == 270;
    if (quarter) {
        double t = dw;
        dw = dh;
        dh = t;
    }
    double s = MAX(tw / dw, th / dh);
    int sw = MAX(tw, (int)ceil(dw * s)), sh = MAX(th, (int)ceil(dh * s));
    int cw = quarter ? sh : sw, ch = quarter ? sw : sh; /* size before rotation */
    struct SwsContext *sws = sws_getContext(f->width, f->height, (enum AVPixelFormat)f->format, cw, ch,
                                            AV_PIX_FMT_BGRA, SWS_BICUBIC, NULL, NULL, NULL);
    if (!sws)
        return NULL;
    uint32_t *a = malloc((size_t)cw * ch * 4), *b = malloc((size_t)sw * sh * 4), *out = NULL;
    if (a && b) {
        uint8_t *dst[4] = { (uint8_t *)a, NULL, NULL, NULL };
        int dls[4] = { cw * 4, 0, 0, 0 };
        sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, dls);
        const uint32_t *up = a;
        if (rot) {
            px_rotate(a, cw, ch, rot, b);
            up = b;
        }
        out = malloc((size_t)tw * th * 4);
        if (out) {
            int ox = (sw - tw) / 2, oy = (sh - th) / 2;
            for (int y = 0; y < th; y++)
                for (int x = 0; x < tw; x++)
                    out[(size_t)y * tw + x] = 0xFF000000u | up[(size_t)(y + oy) * sw + x + ox];
        }
    }
    free(a);
    free(b);
    sws_freeContext(sws);
    return out;
}

static int mean_luma(const uint32_t *px, int n)
{
    uint64_t sum = 0;
    int k = 0;
    for (int i = 0; i < n; i += 7, k++) {
        uint32_t p = px[i];
        sum += (((p >> 16) & 255) * 3 + ((p >> 8) & 255) * 6 + (p & 255)) / 10;
    }
    return k ? (int)(sum / (uint64_t)k) : 0;
}

static int write_jpeg(const uint32_t *px, int w, int h, const char *out)
{
    const AVCodec *enc = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (!enc)
        return -1;
    int ret = -1;
    AVCodecContext *ec = avcodec_alloc_context3(enc);
    AVFrame *f = av_frame_alloc();
    AVPacket *pkt = av_packet_alloc();
    struct SwsContext *sws = NULL;
    if (!ec || !f || !pkt)
        goto done;
    ec->width = w;
    ec->height = h;
    ec->pix_fmt = AV_PIX_FMT_YUVJ420P;
    ec->time_base = (AVRational){ 1, 25 };
    ec->flags |= AV_CODEC_FLAG_QSCALE;
    ec->global_quality = FF_QP2LAMBDA * 5;
    if (avcodec_open2(ec, enc, NULL) < 0)
        goto done;
    f->format = AV_PIX_FMT_YUVJ420P;
    f->width = w;
    f->height = h;
    if (av_frame_get_buffer(f, 0) < 0)
        goto done;
    sws = sws_getContext(w, h, AV_PIX_FMT_BGRA, w, h, AV_PIX_FMT_YUVJ420P, SWS_BICUBIC, NULL, NULL, NULL);
    if (!sws)
        goto done;
    const uint8_t *src[4] = { (const uint8_t *)px, NULL, NULL, NULL };
    int sls[4] = { w * 4, 0, 0, 0 };
    sws_scale(sws, src, sls, 0, h, f->data, f->linesize);
    f->pts = 0;
    f->quality = ec->global_quality;
    if (avcodec_send_frame(ec, f) < 0)
        goto done;
    avcodec_send_frame(ec, NULL);
    if (avcodec_receive_packet(ec, pkt) == 0 && pkt->size > 0)
        ret = write_file_atomic(out, pkt->data, (size_t)pkt->size);
done:
    sws_freeContext(sws);
    av_packet_free(&pkt);
    av_frame_free(&f);
    avcodec_free_context(&ec);
    return ret;
}

int media_video_thumb(const char *path, double dur, int tw, int th, const char *out)
{
    if (!avcodec_find_encoder(AV_CODEC_ID_MJPEG))
        return -1;
    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0)
        return -1;
    int ret = -1;
    AVCodecContext *cc = NULL;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *f = av_frame_alloc();
    uint32_t *px = NULL;
    int vi = media_video_stream(fmt);
    if (vi < 0 && avformat_find_stream_info(fmt, NULL) >= 0)
        vi = media_video_stream(fmt);
    if (vi < 0 || !pkt || !f)
        goto done;
    AVStream *st = fmt->streams[vi];
    for (unsigned i = 0; i < fmt->nb_streams; i++)
        if ((int)i != vi)
            fmt->streams[i]->discard = AVDISCARD_ALL;
    const AVCodec *dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec || !(cc = avcodec_alloc_context3(dec)) || avcodec_parameters_to_context(cc, st->codecpar) < 0)
        goto done;
    cc->pkt_timebase = st->time_base;
    cc->thread_count = 1; /* background job; one frame needed */
    if (avcodec_open2(cc, dec, NULL) < 0)
        goto done;
    int rot = media_stream_rotation(st);
    double t0 = fmt->start_time != AV_NOPTS_VALUE ? fmt->start_time / (double)AV_TIME_BASE : 0;
    static const double frac[] = { 0.10, 0.30, 0.50 };
    for (int k = 0; k < 3; k++) {
        double at = dur > 0 ? MIN(dur * frac[k], 90.0 + 120.0 * k) : 4.0 * k;
        int64_t ts = (int64_t)((at + t0) * AV_TIME_BASE);
        if (at > 0 && avformat_seek_file(fmt, -1, INT64_MIN, ts, ts, 0) < 0)
            av_seek_frame(fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(cc);
        if (decode_one(fmt, cc, vi, pkt, f) < 0)
            continue;
        AVRational sar = f->sample_aspect_ratio.num ? f->sample_aspect_ratio : st->sample_aspect_ratio;
        uint32_t *p = thumb_pixels(f, sar, rot, tw, th);
        av_frame_unref(f);
        if (!p)
            continue;
        free(px);
        px = p;
        if (mean_luma(px, tw * th) >= 28) /* not a black title card */
            break;
    }
    if (px)
        ret = write_jpeg(px, tw, th, out);
done:
    free(px);
    av_frame_free(&f);
    av_packet_free(&pkt);
    avcodec_free_context(&cc);
    avformat_close_input(&fmt);
    return ret;
}

/* lowres: a JPEG is decoded at 1/2, 1/4 or 1/8 of its size, which is much faster */
static int decode_image(const uint8_t *data, size_t size, int maxdim, int lowres, uint32_t **px, int *w, int *h)
{
    enum AVCodecID id;
    if (size > 4 && data[0] == 0xFF && data[1] == 0xD8)
        id = AV_CODEC_ID_MJPEG;
    else if (size > 8 && !memcmp(data, "\x89PNG", 4))
        id = AV_CODEC_ID_PNG;
    else
        return -1;
    if (size > 32 * 1024 * 1024)
        return -1;

    const AVCodec *codec = avcodec_find_decoder(id);
    if (!codec)
        return -1;
    int ret = -1;
    AVCodecContext *cc = avcodec_alloc_context3(codec);
    AVPacket *pkt = av_packet_alloc();
    AVFrame *f = av_frame_alloc();
    struct SwsContext *sws = NULL;
    uint32_t *out = NULL;
    if (!cc || !pkt || !f)
        goto done;
    cc->lowres = id == AV_CODEC_ID_MJPEG ? MIN(lowres, codec->max_lowres) : 0;
    /* Refused before there is memory for it: a small file can be a giant picture. FFmpeg compares the size
     * before lowres; 16 bits a colour (in the PNG's head) need twice as much. */
    if (id == AV_CODEC_ID_MJPEG)
        cc->max_pixels = MIN(40000000LL << (2 * cc->lowres), 250000000LL);
    else
        cc->max_pixels = size > 24 && data[24] == 16 ? 20000000 : 40000000;
    if (avcodec_open2(cc, codec, NULL) < 0)
        goto done;
    if (av_new_packet(pkt, (int)size) < 0) /* allocates the required zero padding */
        goto done;
    memcpy(pkt->data, data, size);
    if (avcodec_send_packet(cc, pkt) < 0)
        goto done;
    avcodec_send_packet(cc, NULL);
    if (avcodec_receive_frame(cc, f) < 0)
        goto done;

    int sw = f->width, sh = f->height;
    if (sw <= 0 || sh <= 0 || sw > 10000 || sh > 10000)
        goto done;
    int dw = sw, dh = sh;
    if (dw > maxdim || dh > maxdim) {
        if (sw >= sh) {
            dw = maxdim;
            dh = (int)((int64_t)sh * maxdim / sw);
        } else {
            dh = maxdim;
            dw = (int)((int64_t)sw * maxdim / sh);
        }
    }
    dw = MAX(dw, 1);
    dh = MAX(dh, 1);
    sws = sws_getContext(sw, sh, (enum AVPixelFormat)f->format, dw, dh, AV_PIX_FMT_BGRA,
                         SWS_AREA, NULL, NULL, NULL);
    if (!sws)
        goto done;
    out = malloc((size_t)dw * dh * 4 + 256); /* swscale writes whole blocks: past the end of the last line */
    if (!out)
        goto done;
    uint8_t *dst[4] = { (uint8_t *)out, NULL, NULL, NULL };
    int dls[4] = { dw * 4, 0, 0, 0 };
    sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, sh, dst, dls);
    /* flatten any alpha onto the dark UI background */
    for (size_t i = 0, n = (size_t)dw * dh; i < n; i++) {
        uint32_t p = out[i], a = p >> 24;
        if (a != 255) {
            uint32_t bg = 0x1A1E25;
            uint32_t r = (((p >> 16) & 255) * a + ((bg >> 16) & 255) * (255 - a)) / 255;
            uint32_t g = (((p >> 8) & 255) * a + ((bg >> 8) & 255) * (255 - a)) / 255;
            uint32_t b = ((p & 255) * a + (bg & 255) * (255 - a)) / 255;
            p = (r << 16) | (g << 8) | b;
        }
        out[i] = 0xFF000000u | (p & 0xFFFFFF);
    }
    *px = out;
    *w = dw;
    *h = dh;
    out = NULL;
    ret = 0;
done:
    free(out);
    sws_freeContext(sws);
    av_frame_free(&f);
    av_packet_free(&pkt);
    avcodec_free_context(&cc);
    return ret;
}

int media_decode_image(const uint8_t *data, size_t size, int maxdim, uint32_t **px, int *w, int *h)
{
    return decode_image(data, size, maxdim, 0, px, w, h);
}

static int load_file_max(const char *path, uint8_t **data, size_t *size, long long most)
{
    FILE *f = fopen(path, "rbe");
    if (!f)
        return -1;
    struct stat st;
    if (fstat(fileno(f), &st) < 0 || st.st_size <= 0 || st.st_size > most) {
        fclose(f);
        return -1;
    }
    uint8_t *buf = malloc((size_t)st.st_size);
    if (!buf) {
        fclose(f);
        return -1;
    }
    size_t n = fread(buf, 1, (size_t)st.st_size, f);
    fclose(f);
    if (n != (size_t)st.st_size) {
        free(buf);
        return -1;
    }
    *data = buf;
    *size = n;
    return 0;
}

static int load_file(const char *path, uint8_t **data, size_t *size)
{
    return load_file_max(path, data, size, 12 * 1024 * 1024);
}

/* what a JPEG says about itself: its size, how a viewer must turn it, the small picture inside */
typedef struct {
    int w, h, turn, mirror, steps; /* steps: progressive */
    const uint8_t *thumb;
    size_t thumb_n;
} jpeg_t;
static void exif_read(const uint8_t *t, size_t n, jpeg_t *j)
{
    int le = n > 8 && t[0] == 'I';
#define E16(o) ((size_t)(o) + 2 > n ? 0u : le ? t[o] | (unsigned)t[(o) + 1] << 8 : (unsigned)t[o] << 8 | t[(o) + 1])
#define E32(o) (le ? E16(o) | E16((o) + 2) << 16 : E16(o) << 16 | E16((o) + 2))
    size_t d = E32(4), to = 0, tn = 0;
    for (int k = 0; k < 2 && d && d < n; k++) {
        unsigned c = E16(d);
        for (unsigned i = 0; i < c && d + 2 + 12 * (i + 1) <= n; i++) {
            size_t e = d + 2 + 12 * i;
            unsigned tag = E16(e), v = E16(e + 8);
            if (!k && tag == 0x112 && v >= 1 && v <= 8) {
                static const int turn[9] = { 0, 0, 0, 180, 180, 90, 90, 270, 270 };
                j->turn = turn[v];
                j->mirror = v == 2 || v == 4 || v == 5 || v == 7;
            } else if (k && tag == 0x201)
                to = E32(e + 8);
            else if (k && tag == 0x202)
                tn = E32(e + 8);
        }
        d = E32(d + 2 + 12 * (size_t)c);
    }
    if (to && tn > 100 && to < n && tn <= n - to)
        j->thumb = t + to, j->thumb_n = tn;
#undef E16
#undef E32
}
static int jpeg_read(const uint8_t *p, size_t n, jpeg_t *j)
{
    memset(j, 0, sizeof *j);
    if (n < 4 || p[0] != 0xFF || p[1] != 0xD8)
        return -1;
    for (size_t i = 2; i + 9 < n && p[i] == 0xFF;) {
        int m = p[i + 1];
        size_t l = (size_t)p[i + 2] << 8 | p[i + 3];
        if (m == 0xFF) {
            i++;
            continue;
        }
        if (l < 2 || i + 2 + l > n)
            break;
        if (m == 0xE1 && l > 16 && !memcmp(p + i + 4, "Exif\0", 6) && !j->thumb)
            exif_read(p + i + 10, l - 8, j);
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            j->h = p[i + 5] << 8 | p[i + 6];
            j->w = p[i + 7] << 8 | p[i + 8];
            j->steps = (m & 3) == 2;
            return 0;
        }
        i += 2 + l;
    }
    return -1;
}

int media_load_photo(const char *path, int atleast, int maxdim, int thumb, uint32_t **px, int *w, int *h)
{
    uint8_t *data;
    size_t size;
    if (load_file_max(path, &data, &size, 32 * 1024 * 1024) < 0)
        return -1;
    jpeg_t j, t;
    int low = 0, r = -1;
    if (jpeg_read(data, size, &j) == 0) {
        if (thumb && j.thumb && jpeg_read(j.thumb, j.thumb_n, &t) == 0 && MIN(t.w, t.h) >= atleast &&
            abs(t.w * 100 / t.h - j.w * 100 / MAX(j.h, 1)) < 4) /* not one with black borders */
            r = decode_image(j.thumb, j.thumb_n, maxdim, 0, px, w, h);
        while (low < 3 && MIN(j.w, j.h) >> (low + 1) >= atleast)
            low++;
    }
    /* a progressive one needs 3 bytes and more for each pixel of its full size, also with lowres */
    if (r < 0 && !(j.steps && (long long)j.w * j.h > 40000000))
        r = decode_image(data, size, maxdim, low, px, w, h);
    free(data);
    if (r == 0 && j.turn) {
        uint32_t *o = malloc((size_t)*w * (size_t)*h * 4);
        if (o) {
            px_rotate(*px, *w, *h, j.turn, o);
            free(*px);
            *px = o;
            if (j.turn % 180) {
                int k = *w;
                *w = *h;
                *h = k;
            }
        }
    }
    for (int y = 0; r == 0 && j.mirror && y < *h; y++)
        for (uint32_t *a = *px + (size_t)y * (size_t)*w, *b = a + *w - 1; a < b; a++, b--) {
            uint32_t k = *a;
            *a = *b;
            *b = k;
        }
    return r;
}

int media_load_image_file(const char *path, int maxdim, uint32_t **px, int *w, int *h)
{
    uint8_t *data;
    size_t size;
    if (load_file(path, &data, &size) < 0)
        return -1;
    int r = media_decode_image(data, size, maxdim, px, w, h);
    free(data);
    return r;
}

static int folder_art(const char *path, int maxdim, uint32_t **px, int *w, int *h)
{
    static const char *names[] = { "cover", "folder", "front", "album", "albumart",
                                   "albumartlarge", "albumartsmall", "thumb" };
    char *dir = path_dirname_dup(path);
    DIR *d = opendir(dir);
    if (!d) {
        free(dir);
        return -1;
    }
    char best[512] = "";
    int best_rank = 1000;
    struct dirent *de;
    while ((de = readdir(d))) {
        const char *n = de->d_name;
        const char *dot = strrchr(n, '.');
        if (!dot || n[0] == '.')
            continue;
        if (strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg") && strcasecmp(dot, ".png"))
            continue;
        size_t bl = (size_t)(dot - n);
        for (int i = 0; i < (int)ARRAY_LEN(names); i++) {
            if (bl == strlen(names[i]) && !strncasecmp(n, names[i], bl) && i < best_rank) {
                best_rank = i;
                str_copy(best, sizeof best, n);
            }
        }
    }
    closedir(d);
    int ret = -1;
    if (best[0]) {
        char *full = xasprintf("%s/%s", dir, best);
        uint8_t *data;
        size_t size;
        if (load_file(full, &data, &size) == 0) {
            ret = media_decode_image(data, size, maxdim, px, w, h);
            free(data);
        }
        free(full);
    }
    free(dir);
    return ret;
}

int media_load_art(AVFormatContext *fmt, const char *path, int maxdim, uint32_t **px, int *w,
                   int *h)
{
    if (fmt) {
        for (unsigned i = 0; i < fmt->nb_streams; i++) {
            AVStream *st = fmt->streams[i];
            if ((st->disposition & AV_DISPOSITION_ATTACHED_PIC) && st->attached_pic.size > 0 &&
                media_decode_image(st->attached_pic.data, (size_t)st->attached_pic.size, maxdim,
                                   px, w, h) == 0)
                return 0;
        }
    }
    return folder_art(path, maxdim, px, w, h);
}

int media_cover_thumb(const char *path, int sz, const char *out)
{
    AVFormatContext *fmt = NULL;
    uint32_t *px = NULL;
    int w = 0, h = 0, r = -1;
    if (!avcodec_find_encoder(AV_CODEC_ID_MJPEG) || avformat_open_input(&fmt, path, NULL, NULL) < 0)
        return -1;
    if (media_load_art(fmt, path, sz * 2, &px, &w, &h) == 0 && px && w > 0 && h > 0) {
        int side = MIN(w, h), ox = (w - side) / 2, oy = (h - side) / 2;
        uint32_t *sq = xmalloc((size_t)side * side * 4);
        for (int y = 0; y < side; y++)
            memcpy(sq + (size_t)y * side, px + (size_t)(y + oy) * w + ox, (size_t)side * 4);
        uint32_t *sm = image_scale(sq, side, side, sz, sz);
        r = write_jpeg(sm, sz, sz, out);
        free(sm);
        free(sq);
    }
    free(px);
    avformat_close_input(&fmt);
    return r;
}

#define LYRICS_MAX (256 * 1024)

char *media_lyrics(const char *path)
{
    const char *dot = strrchr(path, '.'), *sl = strrchr(path, '/');
    if (path[0] != '/')
        return NULL;
    char *lrc = xasprintf("%.*s.lrc", (int)(dot && dot > sl ? dot - path : (long)strlen(path)), path);
    FILE *f = fopen(lrc, "r");
    free(lrc);
    if (f) {
        char *b = xmalloc(LYRICS_MAX);
        size_t n = fread(b, 1, LYRICS_MAX - 1, f);
        fclose(f);
        b[n] = 0;
        if (n)
            return b;
        free(b);
    }
    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0)
        return NULL;
    char *r = NULL;
    for (int i = -1; i < (int)fmt->nb_streams && !r; i++) {
        const AVDictionaryEntry *e = NULL;
        while ((e = av_dict_get(i < 0 ? fmt->metadata : fmt->streams[i]->metadata, "", e, AV_DICT_IGNORE_SUFFIX)))
            if ((!strncasecmp(e->key, "lyrics", 6) || !strcasecmp(e->key, "unsyncedlyrics") || !strcasecmp(e->key, "syncedlyrics")) &&
                e->value[0] && strlen(e->value) < LYRICS_MAX) {
                r = xstrdup(e->value);
                break;
            }
    }
    avformat_close_input(&fmt);
    return r;
}
