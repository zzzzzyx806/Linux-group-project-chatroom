#ifndef CHATROOM_CHAT_MEDIA_H
#define CHATROOM_CHAT_MEDIA_H

#include <stdint.h>
#include "chatroom/error.h"
#include "protocol/chat_codec.h"

/* UDP 媒体包头线缆格式：type(1) + sender(32) + seq/frag_idx/frag_total/payload_len(4*4) */
#define CR_MEDIA_WIRE_HDR_SIZE (1 + CR_NAME_MAX + 4 * 4)

#define CR_MEDIA_AUDIO_CHUNK   1024
#define CR_MEDIA_VIDEO_CHUNK   1200
#define CR_MEDIA_MAX_PAYLOAD   1400
#define CR_MEDIA_FRAME_W       160
#define CR_MEDIA_FRAME_H       120
#define CR_MEDIA_FRAME_SIZE    (CR_MEDIA_FRAME_W * CR_MEDIA_FRAME_H * 3)
#define CR_MEDIA_MAX_FRAGS     256

typedef enum {
    CR_MEDIA_REG   = 1,
    CR_MEDIA_AUDIO = 2,
    CR_MEDIA_VIDEO = 3
} CrMediaType;

typedef struct {
    uint8_t  type;
    char     sender[CR_NAME_MAX];
    uint32_t seq;
    uint32_t frag_idx;
    uint32_t frag_total;
    uint32_t payload_len; /* 主机序 */
} CrMediaHeader;

CrStatus cr_media_encode_header(const CrMediaHeader *hdr, uint8_t out[CR_MEDIA_WIRE_HDR_SIZE]);
CrStatus cr_media_decode_header(const uint8_t in[CR_MEDIA_WIRE_HDR_SIZE], CrMediaHeader *hdr);

/* mode: 2=语音 / 3=视频 */
int  chat_media_server_run(uint16_t port);
int  chat_media_client_run(const char *ip, uint16_t port, const char *name, int mode);
void chat_media_server_request_stop(void);
void chat_media_client_request_stop(void);

#endif
