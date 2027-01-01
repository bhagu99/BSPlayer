/* phdec.h - the H.264 decoder of a phone's chip, behind the helper bsp-codec
 * (br2-external/board/gti9082/src/bsp-codec.c describes the messages). Works
 * like an FFmpeg decoder: send packets, receive pictures. */
#ifndef TM_PHDEC_H
#define TM_PHDEC_H

#include <libavcodec/avcodec.h>

typedef struct phdec phdec_t;

int phdec_available(void);
/* longest = the longer side of the screen: much larger pictures come at half their size */
phdec_t *phdec_open(const AVCodecParameters *par, AVRational tb, int longest);
int phdec_send(phdec_t *d, const AVPacket *pkt); /* as avcodec_send_packet(); NULL = the end */
int phdec_receive(phdec_t *d, AVFrame *f);       /* as avcodec_receive_frame() */
/* from = pictures before this time (in the stream's unit) are not wanted, AV_NOPTS_VALUE: all are */
void phdec_flush(phdec_t *d, int64_t from);
long phdec_left_out(const phdec_t *d); /* how many of them came so far */
void phdec_close(phdec_t **d); /* no picture of it may be in use any more */

#endif
