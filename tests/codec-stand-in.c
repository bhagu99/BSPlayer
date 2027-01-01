/* What bsp-codec does on the phone (see br2-external/board/gti9082/src/bsp-codec.c), with FFmpeg's decoder:
 * for --video-test on a PC.   codec-stand-in [PICTURES]   stops with an error after that many pictures */
#define _GNU_SOURCE
#include <libavcodec/avcodec.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

enum { NBUF = 5 };
typedef struct { uint32_t op; int32_t a, b, c; int64_t pts; uint32_t size, pad; } msg_t;
static int fd, have[NBUF];

static void reply(uint32_t op, int a, int b, int c, int64_t pts)
{
    msg_t m = { op, a, b, c, pts, 0, 0 };
    if (send(fd, &m, sizeof m, MSG_NOSIGNAL) != sizeof m)
        perror("stand-in");
}

int main(int argc, char **argv)
{
    long limit = argc > 1 ? atol(argv[1]) : -1, total = 0;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path + 1, "bspcodec", 8);
    int l = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(l, (void *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 9)) || listen(l, 2))
        return perror("stand-in"), 1;
    puts("ready");
    fflush(stdout);
    while ((fd = accept(l, NULL, NULL)) >= 0) {
        msg_t m;
        union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int))]; } c;
        struct iovec io = { &m, sizeof m };
        struct msghdr mh = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = c.b, .msg_controllen = sizeof c.b };
        int mfd = -1;
        if (recvmsg(fd, &mh, 0) != sizeof m || m.op != 'O' || !CMSG_FIRSTHDR(&mh))
            return 1;
        memcpy(&mfd, CMSG_DATA(CMSG_FIRSTHDR(&mh)), sizeof mfd);
        int half = m.c == 2;
        size_t z = m.size;
        uint8_t *mem = mmap(NULL, NBUF * z, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
        AVCodecContext *cc = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
        cc->thread_count = 1;
        if (mem == MAP_FAILED || avcodec_open2(cc, NULL, NULL) < 0)
            return 1;
        reply('o', 0, 0, 0, 0);
        memset(have, 0, sizeof have);
        AVFrame *f = av_frame_alloc();
        AVPacket *p = av_packet_alloc();
        AVFrame *q[64];
        for (int i = 0; i < 64; i++)
            q[i] = av_frame_alloc();
        int64_t from = INT64_MIN;
        int nq = 0, owed = 0, ended = 0, over = 0, npic = 0;
        while (!over) {
            int b = -1;
            for (int i = 0; i < NBUF; i++)
                if (!have[i])
                    b = i;
            /* everything the decoder has, so that it never refuses a packet */
            while (nq < 64) {
                int r = avcodec_receive_frame(cc, q[nq]);
                if (r == AVERROR_EOF && !ended) {
                    ended = 1;
                    avcodec_flush_buffers(cc);
                }
                if (r)
                    break;
                nq++;
            }
            for (; owed && nq < 16; owed--) /* full: the player has to wait */
                reply('i', 0, 0, 0, 0);
            if (!nq && ended) {
                reply('e', 0, 0, 0, 0);
                ended = 0;
            }
            if (nq && b >= 0) {
                av_frame_move_ref(f, q[0]);
                AVFrame *x0 = q[0];
                memmove(q, q + 1, (size_t)--nq * sizeof *q);
                q[nq] = x0;
                if (f->pts != AV_NOPTS_VALUE && f->pts < from) { /* before the place of a seek */
                    reply('s', 0, 0, 0, f->pts);
                    av_frame_unref(f);
                    continue;
                }
                if (limit >= 0 && total++ >= limit) {
                    reply('x', 7, 0, 0, 0);
                    break;
                }
                /* whole blocks of 16, the rest without a picture: the chip's may come like that */
                int s = half ? 2 : 1, w = ((f->width + 15) & ~15) / s, h = ((f->height + 15) & ~15) / s;
                uint8_t *d = mem + (size_t)b * z;
                if ((size_t)(w * h * 3 / 2) > z)
                    return fprintf(stderr, "stand-in: %dx%d does not fit\n", w, h), 1;
                for (int k = 0; k < 3; k++)
                    for (int y = 0; y < (k ? (h + 1) / 2 : h); y++)
                        for (int x = 0; x < (k ? (w + 1) / 2 : w); x++)
                            *d++ = y * s < (k ? (f->height + 1) / 2 : f->height) && x * s < (k ? (f->width + 1) / 2 : f->width)
                                       ? f->data[k][y * s * f->linesize[k] + x * s] : 0;
                have[b] = 1;
                reply('p', b, w, h, f->pts);
                av_frame_unref(f);
                npic++;
                continue;
            }
            if (recv(fd, &m, sizeof m, MSG_WAITALL) != sizeof m)
                break;
            switch (m.op) {
            case 'P':
                av_new_packet(p, (int)m.size);
                p->pts = m.pts;
                if (recv(fd, p->data, m.size, MSG_WAITALL) != (ssize_t)m.size)
                    over = 1;
                if (avcodec_send_packet(cc, p) == AVERROR(EAGAIN))
                    fprintf(stderr, "stand-in: a packet was lost\n");
                av_packet_unref(p);
                owed++;
                break;
            case 'E': avcodec_send_packet(cc, NULL); reply('i', 0, 0, 0, 0); break;
            case 'F': avcodec_flush_buffers(cc); from = m.c ? m.pts : INT64_MIN; ended = nq = owed = 0; reply('f', 0, 0, 0, 0); break;
            case 'R': have[m.a] = 0; break;
            default: over = 1;
            }
        }
        printf("gave %d pictures%s\n", npic, half ? " of half the size" : "");
        fflush(stdout);
        av_frame_free(&f);
        for (int i = 0; i < 64; i++)
            av_frame_free(&q[i]);
        av_packet_free(&p);
        avcodec_free_context(&cc);
        munmap(mem, NBUF * z);
        close(mfd);
        close(fd);
    }
}
