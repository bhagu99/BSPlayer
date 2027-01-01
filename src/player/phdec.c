/* phdec.c - see phdec.h */
#include "phdec.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <libavcodec/bsf.h>

enum { NBUF = 5, MAX_WAITING = 8, NTIMES = 64 };
typedef struct {
    uint32_t op;
    int32_t a, b, c;
    int64_t pts;
    uint32_t size, pad;
} msg_t;

struct phdec {
    int fd;
    uint8_t *mem;
    size_t bufsz;
    AVBSFContext *bsf;
    AVRational tb, sar;
    enum AVColorSpace space;
    enum AVColorRange range;
    int w, h, full; /* the picture without the rest of its blocks; all 256 levels */
    /* A file without display times (AVI) has only the order of decoding: the times of the packets
     * that were sent, rising, go to the pictures in the order in which these come out */
    int64_t times[NTIMES], last;
    int ntimes, no_pts, delay;
    int waiting; /* packets on the way to the decoder */
    int end_sent, ended, flushed, err;
    long left_out;
    msg_t q[NBUF];
    int nq;
    uint8_t in[sizeof(msg_t)];
    size_t nin;
};
static const AVRational us = { 1, 1000000 };

int phdec_available(void)
{
    static int is = -1;
    if (is < 0)
        is = access("/sbin/bsp-codec", X_OK) == 0 || getenv("BSP_CODEC");
    return is;
}

static int put(phdec_t *d, const void *p, size_t n)
{
    for (const uint8_t *b = p; n && !d->err;) {
        ssize_t k = send(d->fd, b, n, MSG_NOSIGNAL);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0) {
            LOG("video: the phone's decoder takes no data: %s", strerror(errno));
            d->err = 1;
            break;
        }
        b += k;
        n -= (size_t)k;
    }
    return d->err ? -1 : 0;
}

static void say(phdec_t *d, uint32_t op, int a)
{
    msg_t m = { .op = op, .a = a };
    put(d, &m, sizeof m);
}

/* takes what the helper has said; waits for the first word up to ms */
static void pump(phdec_t *d, int ms)
{
    while (!d->err) {
        struct pollfd p = { .fd = d->fd, .events = POLLIN };
        int r = poll(&p, 1, ms);
        if (r <= 0)
            return;
        ssize_t n = recv(d->fd, d->in + d->nin, sizeof(msg_t) - d->nin, MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EINTR))
            continue;
        if (n <= 0) {
            LOG("video: the phone's decoder went away");
            d->err = 1;
            return;
        }
        d->nin += (size_t)n;
        if (d->nin < sizeof(msg_t))
            continue;
        d->nin = 0;
        ms = 0;
        msg_t m;
        memcpy(&m, d->in, sizeof m);
        switch (m.op) {
        case 'i': d->waiting -= d->waiting > 0; break;
        case 'e': d->ended = 1; break;
        case 'f': d->flushed = 1; break;
        case 's': d->left_out++; break;
        case 'x':
            LOG("video: the phone's decoder reports error %d", m.a);
            d->err = 1;
            break;
        case 'p':
            if (m.a < 0 || m.a >= NBUF || d->nq == NBUF || m.b < 1 || m.c < 1 || m.b > 4096 || m.c > 4096 ||
                (size_t)m.b * (size_t)m.c + 2 * (size_t)((m.b + 1) / 2) * (size_t)((m.c + 1) / 2) > d->bufsz)
                d->err = 1;
            else
                d->q[d->nq++] = m;
            break;
        }
    }
}

phdec_t *phdec_open(const AVCodecParameters *par, AVRational tb, int longest)
{
    if (par->codec_id != AV_CODEC_ID_H264 || par->width < 64 || par->height < 64 || par->width > 1920 || par->height > 1920 ||
        par->width * par->height > 1920 * 1088 || (par->format != AV_PIX_FMT_YUV420P && par->format != AV_PIX_FMT_YUVJ420P) ||
        (par->field_order != AV_FIELD_UNKNOWN && par->field_order != AV_FIELD_PROGRESSIVE))
        return NULL;
    phdec_t *d = calloc(1, sizeof *d);
    if (!d)
        return NULL;
    d->fd = -1;
    d->mem = MAP_FAILED;
    d->tb = tb;
    d->sar = par->sample_aspect_ratio;
    d->space = par->color_space;
    d->range = par->color_range;
    d->full = par->format == AV_PIX_FMT_YUVJ420P || par->color_range == AVCOL_RANGE_JPEG;
    d->no_pts = -1;
    d->delay = MAX(par->video_delay, 0);
    d->last = INT64_MIN;
    /* the chip's pictures are whole blocks of 16 */
    int half = MAX(par->width, par->height) >= 2 * longest - 32 ? 2 : 1;
    size_t w = (size_t)((par->width + 15) & ~15) / (size_t)half, h = (size_t)((par->height + 15) & ~15) / (size_t)half;
    d->w = par->width / half;
    d->h = par->height / half;
    d->bufsz = (w * h * 3 / 2 + 4095) & ~(size_t)4095;
    /* a file in memory that both programs see; it has no name any more */
    char name[] = "/tmp/bspcodec-XXXXXX";
    int mfd = mkostemp(name, O_CLOEXEC);
    if (mfd < 0)
        goto fail;
    unlink(name);
    if (ftruncate(mfd, (off_t)(NBUF * d->bufsz)) < 0)
        goto fail;
    d->mem = mmap(NULL, NBUF * d->bufsz, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
    const AVBitStreamFilter *bf = av_bsf_get_by_name("h264_mp4toannexb");
    if (d->mem == MAP_FAILED || !bf || av_bsf_alloc(bf, &d->bsf) < 0 || avcodec_parameters_copy(d->bsf->par_in, par) < 0)
        goto fail;
    d->bsf->time_base_in = tb;
    if (av_bsf_init(d->bsf) < 0)
        goto fail;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path + 1, "bspcodec", 8);
    struct timeval tv = { 2, 0 };
    d->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    setsockopt(d->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    setsockopt(d->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (connect(d->fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 9)) < 0) {
        LOG("video: the phone's decoder is not running");
        goto fail;
    }
    msg_t m = { .op = 'O', .a = par->width, .b = par->height, .c = half, .size = (uint32_t)d->bufsz };
    struct iovec io = { &m, sizeof m };
    union {
        struct cmsghdr h;
        char b[CMSG_SPACE(sizeof(int))];
    } c;
    memset(&c, 0, sizeof c);
    struct msghdr mh = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = c.b, .msg_controllen = sizeof c.b };
    struct cmsghdr *ch = CMSG_FIRSTHDR(&mh);
    ch->cmsg_level = SOL_SOCKET;
    ch->cmsg_type = SCM_RIGHTS;
    ch->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(ch), &mfd, sizeof mfd);
    if (sendmsg(d->fd, &mh, MSG_NOSIGNAL) != sizeof m || recv(d->fd, &m, sizeof m, MSG_WAITALL) != sizeof m || m.op != 'o' || m.a != 0) {
        LOG("video: the phone's decoder cannot be opened");
        goto fail;
    }
    close(mfd);
    return d;
fail:
    if (mfd >= 0)
        close(mfd);
    phdec_close(&d);
    return NULL;
}

void phdec_close(phdec_t **pd)
{
    phdec_t *d = *pd;
    if (!d)
        return;
    if (d->fd >= 0)
        close(d->fd);
    if (d->mem != MAP_FAILED)
        munmap(d->mem, NBUF * d->bufsz);
    av_bsf_free(&d->bsf);
    free(d);
    *pd = NULL;
}

static void time_drop(phdec_t *d) /* the first one */
{
    memmove(d->times, d->times + 1, (size_t)--d->ntimes * sizeof *d->times);
}

static void time_sent(phdec_t *d, const AVPacket *p, int64_t t)
{
    if (p->pts != AV_NOPTS_VALUE)
        d->no_pts = 0;
    else if (d->no_pts < 0 && p->dts != AV_NOPTS_VALUE)
        d->no_pts = 1;
    if (d->no_pts != 1 || p->dts == AV_NOPTS_VALUE)
        return;
    if (d->ntimes == NTIMES)
        time_drop(d);
    int i = d->ntimes++;
    for (; i > 0 && d->times[i - 1] > t; i--)
        d->times[i] = d->times[i - 1];
    d->times[i] = t;
}

/* the time of a picture whose packet had the time t */
static int64_t time_shown(phdec_t *d, int64_t t)
{
    if (d->no_pts != 1)
        return t;
    /* no more than "delay" pictures come before one that was sent earlier: the rest was lost */
    int before = 0;
    while (before < d->ntimes && d->times[before] < t)
        before++;
    for (; before > d->delay; before--)
        time_drop(d);
    if (d->ntimes) {
        t = d->times[0];
        time_drop(d);
    }
    return d->last = MAX(t, d->last);
}

int phdec_send(phdec_t *d, const AVPacket *pkt)
{
    pump(d, 0);
    if (d->waiting >= MAX_WAITING && !d->nq) /* with pictures to fetch there is no time to lose */
        pump(d, 10);
    if (d->err)
        return AVERROR_EXTERNAL;
    if (d->end_sent)
        return AVERROR_EOF;
    if (!pkt) { /* needs no free place */
        say(d, 'E', 0);
        d->end_sent = 1;
        return d->err ? AVERROR_EXTERNAL : 0;
    }
    if (d->waiting >= MAX_WAITING)
        return AVERROR(EAGAIN);
    AVPacket *p = av_packet_clone(pkt);
    if (!p)
        return AVERROR(ENOMEM);
    int r = av_bsf_send_packet(d->bsf, p);
    while (r >= 0 && (r = av_bsf_receive_packet(d->bsf, p)) >= 0) {
        int64_t t = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
        msg_t m = { .op = 'P', .size = (uint32_t)p->size, .pts = t == AV_NOPTS_VALUE ? 0 : av_rescale_q(t, d->tb, us) };
        time_sent(d, p, m.pts);
        put(d, &m, sizeof m);
        put(d, p->data, (size_t)p->size);
        d->waiting++;
        av_packet_unref(p);
    }
    av_packet_free(&p);
    return d->err ? AVERROR_EXTERNAL : r == AVERROR(EAGAIN) || r == AVERROR_EOF ? 0 : AVERROR_INVALIDDATA;
}

static void picture_free(void *o, uint8_t *data)
{
    phdec_t *d = o;
    say(d, 'R', (int)((size_t)(data - d->mem) / d->bufsz));
}

int phdec_receive(phdec_t *d, AVFrame *f)
{
    pump(d, 0);
    for (int i = 0; d->end_sent && !d->ended && !d->nq && !d->err && i < 20; i++)
        pump(d, 50);
    if (!d->nq)
        return d->err ? AVERROR_EXTERNAL : d->end_sent ? AVERROR_EOF : AVERROR(EAGAIN);
    msg_t m = d->q[0];
    memmove(d->q, d->q + 1, (size_t)--d->nq * sizeof *d->q);
    av_frame_unref(f);
    uint8_t *p = d->mem + (size_t)m.a * d->bufsz;
    f->buf[0] = av_buffer_create(p, d->bufsz, picture_free, d, AV_BUFFER_FLAG_READONLY);
    if (!f->buf[0])
        return AVERROR(ENOMEM);
    f->format = d->full ? AV_PIX_FMT_YUVJ420P : AV_PIX_FMT_YUV420P; /* the scaler looks at this, not at color_range */
    f->width = MIN(m.b, d->w); /* the helper may give whole blocks of 16 */
    f->height = MIN(m.c, d->h);
    f->linesize[0] = m.b;
    f->linesize[1] = f->linesize[2] = (m.b + 1) / 2;
    f->data[0] = p;
    f->data[1] = p + m.b * m.c;
    f->data[2] = f->data[1] + f->linesize[1] * ((m.c + 1) / 2);
    f->pts = f->best_effort_timestamp = av_rescale_q(time_shown(d, m.pts), us, d->tb);
    f->sample_aspect_ratio = d->sar;
    f->colorspace = d->space;
    f->color_range = d->range;
    return 0;
}

long phdec_left_out(const phdec_t *d) { return d->left_out; }

void phdec_flush(phdec_t *d, int64_t from)
{
    if (d->err)
        return;
    msg_t m = { .op = 'F' };
    if (from != AV_NOPTS_VALUE && d->no_pts == 0) { /* without display times the packets' times say nothing */
        m.c = 1;
        m.pts = av_rescale_q(from, d->tb, us);
    }
    put(d, &m, sizeof m);
    d->flushed = 0;
    for (int i = 0; !d->flushed && !d->err && i < 20; i++) {
        pump(d, 50);
        while (d->nq) /* pictures from before */
            say(d, 'R', d->q[--d->nq].a);
    }
    if (!d->flushed && !d->err) {
        LOG("video: the phone's decoder does not answer");
        d->err = 1;
    }
    d->waiting = d->end_sent = d->ended = 0;
    d->ntimes = 0;
    d->last = INT64_MIN;
    av_bsf_flush(d->bsf);
}
