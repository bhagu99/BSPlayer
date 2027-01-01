/* bsp-codec: the video decoder of the Galaxy Grand Duos for the player.
 *
 * The chip's H.264 decoder is reached through Android's media library, which
 * only works with Android's C library: this program uses it for the player,
 * over the abstract socket "bspcodec". Pictures go back through memory that
 * the player made and sent along, as planar YUV 4:2:0 without gaps.
 *
 * Every message is a msg_t; "P" has SIZE bytes after it.
 * player:  O a=width b=height c=1, or 2 for pictures of half the size; with the memory's file: NBUF times SIZE bytes
 *          P pts size    one picture of the stream, with start codes
 *          F c=1 pts     forget everything (seek); with c the pictures before pts are only counted, see 's'
 *          E             no more: the rest of the pictures, please
 *          R a=buffer    shown, can be used again
 * answers: o a=0 or an error, i a packet was taken, p a=buffer b=width c=height pts, f forgotten, s a picture from before the place of the seek, e that was the last, x error */
#define BSP_MAIN
#include "android.h"
#include <arm_neon.h>
#include "codec-warm.h"

enum { NBUF = 5 };
typedef struct { uint32_t op; int32_t a, b, c; int64_t pts; uint32_t size, pad; } msg_t;
typedef struct item { struct item *next; msg_t m; uint8_t d[]; } item_t;
typedef struct { int32_t off, size; int64_t pts; uint32_t fl; } info_t;

static struct {
    void *(*create)(const char *);
    int (*configure)(void *, void *, void *, void *, uint32_t), (*start)(void *), (*stop)(void *), (*del)(void *), (*flush)(void *);
    int (*in)(void *, int64_t), (*queue)(void *, size_t, int32_t, size_t, uint64_t, uint32_t);
    int (*out)(void *, info_t *, int64_t), (*release)(void *, size_t, uint8_t);
    uint8_t *(*inbuf)(void *, size_t, size_t *), *(*outbuf)(void *, size_t, size_t *);
    void *(*outfmt)(void *);
    void *(*fnew)(void);
    int (*fdel)(void *);
    void (*fstr)(void *, const char *, const char *), (*fint)(void *, const char *, int32_t);
    uint8_t (*fget)(void *, const char *, int32_t *);
} A;

static lock_t lk, cv, out_lk;
static int fd = -1, quit, have[NBUF];
static item_t *head, **tail = &head;

static int load(void)
{
    void *h = dlopen("libmediandk.so", 2), *b = dlopen("libbinder.so", 2);
    if (!h || !b)
        return say("codec: no media library"), -1;
    static const struct { void *p; const char *n; } f[] = {
        { &A.create, "AMediaCodec_createCodecByName" }, { &A.configure, "AMediaCodec_configure" }, { &A.start, "AMediaCodec_start" },
        { &A.stop, "AMediaCodec_stop" }, { &A.del, "AMediaCodec_delete" }, { &A.flush, "AMediaCodec_flush" },
        { &A.in, "AMediaCodec_dequeueInputBuffer" }, { &A.queue, "AMediaCodec_queueInputBuffer" },
        { &A.out, "AMediaCodec_dequeueOutputBuffer" }, { &A.release, "AMediaCodec_releaseOutputBuffer" },
        { &A.inbuf, "AMediaCodec_getInputBuffer" }, { &A.outbuf, "AMediaCodec_getOutputBuffer" },
        { &A.outfmt, "AMediaCodec_getOutputFormat" }, { &A.fnew, "AMediaFormat_new" }, { &A.fdel, "AMediaFormat_delete" },
        { &A.fstr, "AMediaFormat_setString" }, { &A.fint, "AMediaFormat_setInt32" }, { &A.fget, "AMediaFormat_getInt32" },
    };
    for (unsigned i = 0; i < sizeof f / sizeof *f; i++)
        if (!(*(void **)f[i].p = dlsym(h, f[i].n)))
            return say("codec: the media library has no %s", f[i].n), -1;
    /* ProcessState::self()->startThreadPool(): answers of the decoder come over Android's binder */
    void (*self)(void **) = NULL, (*pool)(void *) = NULL;
    *(void **)&self = dlsym(b, "_ZN7android12ProcessState4selfEv");
    *(void **)&pool = dlsym(b, "_ZN7android12ProcessState15startThreadPoolEv");
    static void *ps;
    if (!self || !pool)
        return -1;
    self(&ps);
    pool(ps);
    /* The decoder belongs to the service "media.player". Android's mediaserver has it, but it also
     * takes the sound device, and BSPlayer runs without it. Then the service lives in this program. */
    void (*sm)(void **) = NULL;
    *(void **)&sm = dlsym(b, "_ZN7android21defaultServiceManagerEv");
    void *s = NULL, *found = NULL;
    if (sm) {
        /* sp<IBinder> IServiceManager::checkService(const String16&): the third of its own functions */
        void (*s16)(void *, const char *) = NULL;
        void *u = dlopen("libutils.so", 2);
        if (u)
            *(void **)&s16 = dlsym(u, "_ZN7android8String16C1EPKc");
        sm(&s);
        if (s && s16) {
            void *name[2] = { NULL, NULL };
            s16(name, "media.player");
            void **vt = *(void ***)s;
            void (*check)(void **, void *, void *) = NULL;
            int32_t k = -1;
            /* the place in the table, found by comparing with the library's own function */
            void *fn = dlsym(b, "_ZN7android16BpServiceManager12checkServiceERKNS_8String16E");
            for (int i = 0; fn && i < 24 && k < 0; i++)
                if (vt[i] == fn)
                    k = i;
            if (k >= 0) {
                *(void **)&check = vt[k];
                check(&found, s, name);
            }
        }
    }
    if (!found) {
        void *p = dlopen("libmediaplayerservice.so", 2);
        void (*inst)(void) = NULL;
        if (p)
            *(void **)&inst = dlsym(p, "_ZN7android18MediaPlayerService11instantiateEv");
        if (!inst)
            return say("codec: no service for the decoder"), -1;
        inst();
    }
    say("codec: ready, the decoder's service is %s", found ? "Android's" : "in this program");
    return 0;
}

static int put(const void *p, size_t n)
{
    for (const uint8_t *b = p; n;) {
        ssize_t_ k = send(fd, b, n, 0x4000);
        if (k < 0 && errno == 4)
            continue;
        if (k <= 0)
            return -1;
        b += k, n -= (size_t)k;
    }
    return 0;
}
static int get(void *p, size_t n)
{
    for (uint8_t *b = p; n;) {
        ssize_t_ k = recv(fd, b, n, 0);
        if (k < 0 && errno == 4)
            continue;
        if (k <= 0)
            return -1;
        b += k, n -= (size_t)k;
    }
    return 0;
}
static void reply(uint32_t op, int a, int b, int c, int64_t pts)
{
    msg_t m = { op, a, b, c, pts, 0, 0 };
    LOCK(out_lk);
    put(&m, sizeof m);
    UNLOCK(out_lk);
}

/* rows of a plane; half: every 2x2 points become one */
static void plane(uint8_t *d, const uint8_t *s, int stride, int w, int h, int half)
{
    if (!half) {
        for (int y = 0; y < h; y++)
            memcpy(d + y * w, s + y * stride, (size_t)w);
        return;
    }
    int ow = w / 2;
    for (int y = 0; y < h / 2; y++, d += ow) {
        const uint8_t *a = s + 2 * y * stride, *b = a + stride;
        int x = 0;
        for (; x + 8 <= ow; x += 8) {
            __builtin_prefetch(a + 2 * x + 64);
            __builtin_prefetch(b + 2 * x + 64);
            vst1_u8(d + x, vrshrn_n_u16(vpaddlq_u8(vrhaddq_u8(vld1q_u8(a + 2 * x), vld1q_u8(b + 2 * x))), 1));
        }
        for (; x < ow; x++)
            d[x] = (uint8_t)((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
    }
}

static void *reader(void *arg)
{
    (void)arg;
    msg_t m;
    while (get(&m, sizeof m) == 0) {
        if (m.op == 'R' && m.a >= 0 && m.a < NBUF) {
            LOCK(lk);
            have[m.a] = 0;
            pthread_cond_signal(&cv);
            UNLOCK(lk);
            continue;
        }
        if (m.op == 'P' && m.size > 8u << 20)
            break;
        item_t *i = malloc(sizeof *i + (m.op == 'P' ? m.size : 0));
        if (!i)
            break;
        i->m = m;
        i->next = NULL;
        if (m.op == 'P' && get(i->d, m.size)) {
            free(i);
            break;
        }
        LOCK(lk);
        if (m.op == 'F') /* what waits is not wanted any more */
            for (item_t *o; (o = head);) {
                head = o->next;
                free(o);
            }
        if (!head)
            tail = &head;
        *tail = i;
        tail = &i->next;
        pthread_cond_signal(&cv);
        UNLOCK(lk);
    }
    LOCK(lk);
    quit = 1;
    pthread_cond_signal(&cv);
    UNLOCK(lk);
    return NULL;
}

static void *codec_open(int w, int h)
{
    void *k = A.create("OMX.BRCM.vc4.decoder.avc");
    if (!k)
        return say("codec: the decoder cannot be created"), NULL;
    void *f = A.fnew();
    A.fstr(f, "mime", "video/avc");
    A.fint(f, "width", w);
    A.fint(f, "height", h);
    A.fint(f, "max-input-size", 3 << 19);
    int r = A.configure(k, f, NULL, NULL, 0), q = r ? 0 : A.start(k);
    A.fdel(f);
    say("codec: %dx%d: configure %d, start %d", w, h, r, q);
    if (!r && !q)
        return k;
    A.del(k);
    return NULL;
}

static void session(const msg_t *o, uint8_t *mem, size_t bufsz)
{
    void *k = codec_open(o->a, o->b);
    reply('o', k ? 0 : -1, 0, 0, 0);
    if (!k)
        return;
    LOCK(lk);
    for (item_t *i; (i = head);) {
        head = i->next;
        free(i);
    }
    tail = &head;
    quit = 0;
    memset(have, 0, sizeof have);
    UNLOCK(lk);
    unsigned long th;
    if (pthread_create(&th, NULL, reader, NULL)) { /* without it nobody would ever say that it is over */
        say("codec: no thread for the player's messages");
        reply('x', -1, 0, 0, 0);
        A.stop(k);
        A.del(k);
        return;
    }
    int w = o->a, h = o->b, st = w, sl = h, half = o->c == 2, err = 0, still = 0;
    long npic = 0;
    int64_t copy = 0, from = -1LL << 62; /* pictures before this time are not wanted */
    item_t *i = NULL; /* taken from the queue: the reader empties that one at a seek */
    while (!err) {
        int did = 0, b = -1;
        LOCK(lk);
        if (!i && (i = head)) {
            head = i->next;
            if (!head)
                tail = &head;
        }
        for (int j = 0; j < NBUF && b < 0; j++)
            if (!have[j])
                b = j;
        int over = quit;
        if (!over && ((!i && still > 50) || (b < 0 && (!i || still > 50)))) { /* nothing to do */
            pthread_cond_wait(&cv, &lk);
            still = 0;
            UNLOCK(lk);
            continue;
        }
        UNLOCK(lk);
        if (over)
            break;
        if (i) {
            int done = 1;
            if (i->m.op == 'F') {
                err = A.flush(k);
                from = i->m.c ? i->m.pts : -1LL << 62;
                reply('f', 0, 0, 0, 0);
            } else {
                int n = A.in(k, 0);
                done = n >= 0;
                if (n >= 0) {
                    size_t cap = 0;
                    uint8_t *d = A.inbuf(k, (size_t)n, &cap);
                    uint32_t z = i->m.op == 'P' ? i->m.size : 0;
                    if (!d || z > cap) {
                        say("codec: a packet of %u bytes does not fit in %u", z, (unsigned)cap);
                        err = 1;
                        z = 0;
                    }
                    memcpy(d, i->d, z);
                    A.queue(k, (size_t)n, 0, z, (uint64_t)i->m.pts, i->m.op == 'E' ? 4 : 0);
                    reply('i', 0, 0, 0, 0);
                } else if (n != -1)
                    err = n;
            }
            if (done) {
                did = 1;
                free(i);
                i = NULL;
            }
        }
        if (b >= 0) {
            info_t in;
            int n = A.out(k, &in, did ? 0 : 4000);
            if (n >= 0) {
                size_t z = 0;
                uint8_t *s = in.size ? A.outbuf(k, (size_t)n, &z) : NULL;
                int ow = half ? w / 2 : w, oh = half ? h / 2 : h, cw = (ow + 1) / 2, ch = (oh + 1) / 2;
                if (s && in.pts < from) {
                    reply('s', 0, 0, 0, in.pts);
                } else if (s && (size_t)(ow * oh + 2 * cw * ch) <= bufsz && (size_t)in.off + (size_t)(st * sl * 3 / 2) <= z + (size_t)st * 32) {
                    int64_t t = ms();
                    uint8_t *d = mem + (size_t)b * bufsz;
                    s += in.off;
                    plane(d, s, st, half ? ow * 2 : w, half ? oh * 2 : h, half);
                    d += ow * oh;
                    s += st * sl;
                    plane(d, s, st / 2, half ? cw * 2 : cw, half ? ch * 2 : ch, half);
                    plane(d + cw * ch, s + (st / 2) * (sl / 2), st / 2, half ? cw * 2 : cw, half ? ch * 2 : ch, half);
                    copy += ms() - t;
                    npic++;
                    LOCK(lk);
                    have[b] = 1;
                    UNLOCK(lk);
                    reply('p', b, ow, oh, in.pts);
                } else if (in.size) {
                    say("codec: a picture that does not fit: %dx%d, %d x %d, %d bytes", w, h, st, sl, in.size);
                    err = 1;
                }
                A.release(k, (size_t)n, 0);
                if (in.fl & 4)
                    reply('e', 0, 0, 0, 0);
                did = 1;
            } else if (n == -2) {
                void *f = A.outfmt(k);
                int32_t c = 0;
                A.fget(f, "width", &w), A.fget(f, "height", &h);
                if (!A.fget(f, "stride", &st))
                    st = w;
                if (!A.fget(f, "slice-height", &sl))
                    sl = h;
                A.fget(f, "color-format", &c);
                A.fdel(f);
                say("codec: pictures %dx%d in %d x %d, format %d", w, h, st, sl, c);
                if (c != 19)
                    err = 1;
                did = 1;
            } else if (n != -1 && n != -3)
                err = n;
        }
        still = did ? 0 : still + 1;
        if (!did && b < 0)
            usleep(3000);
    }
    free(i);
    say("codec: over after %d pictures, %d ms of copying, error %d", (int)npic, (int)copy, err);
    if (err)
        reply('x', err, 0, 0, 0);
    shutdown(fd, 2); /* ends the reader */
    LOCK(lk);
    while (!quit)
        pthread_cond_wait(&cv, &lk);
    UNLOCK(lk);
    pthread_join(th, NULL); /* or its stack stays, 1 MB for every video */
    A.stop(k);
    A.del(k);
    if (err)
        _exit(1); /* started again: nothing of this is left */
}

/* The first video after a start had 20 to 60 pictures come too late: the library and the chip set up much only when
 * they are used. So a few grey pictures go through before anybody waits for one. */
static void warm(void)
{
    enum { W = 1920, H = 1080, N = sizeof warm_len / sizeof *warm_len };
    int64_t t = ms();
    void *k = codec_open(W, H);
    uint8_t *to = k ? malloc(W * H / 4) : NULL;
    int sent = 0, at = 0, got = 0, end = 0;
    while (to && !end && ms() - t < 5000) {
        int n = sent <= N ? A.in(k, 0) : -1;
        if (n >= 0) {
            size_t cap = 0, z = sent < N ? warm_len[sent] : 0;
            uint8_t *d = A.inbuf(k, (size_t)n, &cap);
            if (!d || z > cap)
                break;
            memcpy(d, warm_pic + at, z);
            A.queue(k, (size_t)n, 0, z, (uint64_t)sent * 41667, sent < N ? 0 : 4);
            at += (int)z;
            sent++;
        }
        info_t in;
        n = A.out(k, &in, 10000);
        if (n >= 0) {
            size_t z = 0;
            uint8_t *s = in.size ? A.outbuf(k, (size_t)n, &z) : NULL;
            if (s && z >= (size_t)in.off + W * H) {
                plane(to, s + in.off, W, W, H, 1);
                got++;
            }
            A.release(k, (size_t)n, 0);
            end = in.fl & 4;
        } else if (n != -1 && n != -2 && n != -3) {
            break;
        }
    }
    free(to);
    if (k) {
        A.stop(k);
        A.del(k);
    }
    say("codec: warmed up with %d pictures in %d ms", got, (int)(ms() - t));
}

int main(int c, char **v)
{
    (void)v;
    signal(13, (void *)1);
    if (c == 1) {
        int f = open("/data/bsplayer/log/codec.log", 01 | 0100 | 01000, 0644);
        if (f >= 0)
            dup2(f, 1), dup2(f, 2);
    }
    int l = abstract_listen("bspcodec");
    if (l < 0 || load() < 0)
        return 1;
    pollfd_t p = { l, P_IN, 0 };
    if (!poll(&p, 1, 3000)) /* unless a video is waiting already; the home screen first */
        warm();
    for (;;) {
        fd = root_accept(l);
        if (fd < 0) {
            usleep(100000);
            continue;
        }
        msg_t m = { 0 };
        struct { uint32_t len; int level, type, fd; } ct = { 0, 0, 0, -1 };
        struct { void *p; size_t n; } io = { &m, sizeof m };
        struct { void *name; unsigned nl; void *iov; size_t niov; void *ctl; size_t nctl; int fl; } mh = { NULL, 0, &io, 1, &ct, sizeof ct, 0 };
        ssize_t_ n = recvmsg(fd, &mh, 0x40000000);
        uint8_t *mem = (void *)-1;
        int ok = n == sizeof m && m.op == 'O' && ct.fd >= 0 && ct.type == 1 && m.a >= 16 && m.a <= 1920 && m.b >= 16 && m.b <= 1920 &&
                 m.size >= 64 && m.size <= 4u << 20;
        if (ok)
            mem = mmap(NULL, (size_t)NBUF * m.size, 3, 1, ct.fd, 0);
        if (mem != (void *)-1) {
            session(&m, mem, m.size);
            munmap(mem, (size_t)NBUF * m.size);
        }
        if (ct.fd >= 0)
            close(ct.fd);
        close(fd);
    }
}
