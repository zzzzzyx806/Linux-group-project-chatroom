#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include "protocol/chat_codec.h"

int main(void) {
    CrMsgHeader in = { .type = CR_MSG_TEXT, .payload_len = 5 };
    snprintf(in.sender, CR_NAME_MAX, "alice");

    uint8_t wire[CR_WIRE_HDR_SIZE];
    assert(cr_encode_header(&in, wire) == CR_OK);

    CrMsgHeader out;
    assert(cr_decode_header(wire, &out) == CR_OK);
    assert(out.type == CR_MSG_TEXT);
    assert(strcmp(out.sender, "alice") == 0);
    assert(out.payload_len == 5);

    /* 越界长度必须拒绝 */
    in.payload_len = CR_MSG_MAX + 1;
    assert(cr_encode_header(&in, wire) == CR_ERR_PROTO);

    /* 文件元数据编解码往返 */
    uint8_t meta_buf[CR_MSG_MAX];
    uint32_t meta_len = 0;
    assert(cr_encode_file_meta("photo.png", 12345u, meta_buf, sizeof(meta_buf), &meta_len) == CR_OK);
    assert(meta_len == 4u + strlen("photo.png"));

    CrFileMeta meta;
    assert(cr_decode_file_meta(meta_buf, meta_len, &meta) == CR_OK);
    assert(meta.total_size == 12345u);
    assert(strcmp(meta.name, "photo.png") == 0);

    /* 文件名不能带路径分隔符或 .. */
    assert(cr_encode_file_meta("../evil", 1u, meta_buf, sizeof(meta_buf), &meta_len) == CR_ERR_ARG);
    assert(cr_encode_file_meta("a/b.txt", 1u, meta_buf, sizeof(meta_buf), &meta_len) == CR_ERR_ARG);

    /* 超过大小上限必须拒绝 */
    assert(cr_encode_file_meta("big.bin", CR_FILE_MAX + 1u, meta_buf, sizeof(meta_buf), &meta_len) == CR_ERR_PROTO);

    /* 解码侧拒绝被篡改的总长度 */
    uint32_t bad = htonl(CR_FILE_MAX + 1u);
    memcpy(meta_buf, &bad, 4);
    assert(cr_decode_file_meta(meta_buf, meta_len, &meta) == CR_ERR_PROTO);
    return 0;
}
