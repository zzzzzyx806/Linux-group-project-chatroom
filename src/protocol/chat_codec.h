#ifndef CHATROOM_CHAT_CODEC_H
#define CHATROOM_CHAT_CODEC_H

#include <stddef.h>
#include <stdint.h>
#include "chatroom/error.h"

#define CR_NAME_MAX 32
#define CR_MSG_MAX  4096

#define CR_FILE_NAME_MAX 64
#define CR_FILE_MAX      (8u * 1024u * 1024u)
#define CR_FILE_CHUNK    CR_MSG_MAX

typedef enum {
    CR_MSG_LOGIN      = 1,
    CR_MSG_TEXT       = 2,
    CR_MSG_LOGOUT     = 3,
    CR_MSG_FILE_META  = 4,
    CR_MSG_FILE_CHUNK = 5,
    CR_MSG_FILE_END   = 6
} CrMsgType;

typedef struct {
    uint8_t  type;
    char     sender[CR_NAME_MAX];
    uint32_t payload_len; /* 主机序 */
} CrMsgHeader;

/* 将头部序列化为 37 字节线缆格式（大端长度，避免结构体对齐差异） */
#define CR_WIRE_HDR_SIZE (1 + CR_NAME_MAX + 4)

CrStatus cr_encode_header(const CrMsgHeader *hdr, uint8_t out[CR_WIRE_HDR_SIZE]);
CrStatus cr_decode_header(const uint8_t in[CR_WIRE_HDR_SIZE], CrMsgHeader *hdr);

/* 文件元数据载荷：4 字节大端文件总长度 + 文件名（不含结尾 '\0'） */
typedef struct {
    char     name[CR_FILE_NAME_MAX];
    uint32_t total_size;
} CrFileMeta;

CrStatus cr_encode_file_meta(const char *name, uint32_t total_size,
                             uint8_t *out, uint32_t out_cap, uint32_t *out_len);
CrStatus cr_decode_file_meta(const uint8_t *payload, uint32_t len, CrFileMeta *meta);

#endif
