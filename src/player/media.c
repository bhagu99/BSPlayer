/* media.c - metadata probing and album-art decoding (FFmpeg) */
#include "media.h"
#include "util.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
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

int media_decode_image(const uint8_t *data, size_t size, int maxdim, uint32_t **px, int *w,
                       int *h)
{
    enum AVCodecID id;
    if (size > 4 && data[0] == 0xFF && data[1] == 0xD8)
        id = AV_CODEC_ID_MJPEG;
    else if (size > 8 && !memcmp(data, "\x89PNG", 4))
        id = AV_CODEC_ID_PNG;
    else
        return -1;
    if (size > 16 * 1024 * 1024)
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
    out = malloc((size_t)dw * dh * 4);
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

static int load_file(const char *path, uint8_t **data, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    struct stat st;
    if (fstat(fileno(f), &st) < 0 || st.st_size <= 0 || st.st_size > 12 * 1024 * 1024) {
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
