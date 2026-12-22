#include "chat_codec.h"
#include <string.h>
#include <arpa/inet.h>

static int file_name_ok(const char *name) {
    if (!name || name[0] == '\0') return 0;
    if (strchr(name, '/') || strchr(name, '\\')) return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;
    return 1;
}

CrStatus cr_encode_header(const CrMsgHeader *hdr, uint8_t out[CR_WIRE_HDR_SIZE]) {
    if (!hdr || !out) return CR_ERR_ARG;
    if (hdr->payload_len > CR_MSG_MAX) return CR_ERR_PROTO;

    memset(out, 0, CR_WIRE_HDR_SIZE);
    out[0] = hdr->type;
    memcpy(out + 1, hdr->sender, CR_NAME_MAX);
    out[CR_NAME_MAX] = '\0';

    uint32_t net_len = htonl(hdr->payload_len);
    memcpy(out + 1 + CR_NAME_MAX, &net_len, sizeof(net_len));
    return CR_OK;
}

CrStatus cr_decode_header(const uint8_t in[CR_WIRE_HDR_SIZE], CrMsgHeader *hdr) {
    if (!in || !hdr) return CR_ERR_ARG;

    memset(hdr, 0, sizeof(*hdr));
    hdr->type = in[0];
    memcpy(hdr->sender, in + 1, CR_NAME_MAX);
    hdr->sender[CR_NAME_MAX - 1] = '\0';

    uint32_t net_len = 0;
    memcpy(&net_len, in + 1 + CR_NAME_MAX, sizeof(net_len));
    hdr->payload_len = ntohl(net_len);

    if (hdr->payload_len > CR_MSG_MAX) return CR_ERR_PROTO;
    return CR_OK;
}

CrStatus cr_encode_file_meta(const char *name, uint32_t total_size,
                             uint8_t *out, uint32_t out_cap, uint32_t *out_len) {
    if (!name || !out || !out_len) return CR_ERR_ARG;
    if (!file_name_ok(name)) return CR_ERR_ARG;
    if (total_size > CR_FILE_MAX) return CR_ERR_PROTO;

    size_t n = strlen(name);
    if (n >= CR_FILE_NAME_MAX) return CR_ERR_ARG;
    uint32_t need = 4u + (uint32_t)n;
    if (need > CR_MSG_MAX || out_cap < need) return CR_ERR_ARG;

    uint32_t net_size = htonl(total_size);
    memcpy(out, &net_size, 4);
    memcpy(out + 4, name, n);
    *out_len = need;
    return CR_OK;
}

CrStatus cr_decode_file_meta(const uint8_t *payload, uint32_t len, CrFileMeta *meta) {
    if (!payload || !meta) return CR_ERR_ARG;
    if (len < 5u || len > CR_MSG_MAX) return CR_ERR_PROTO;

    memset(meta, 0, sizeof(*meta));
    uint32_t net_size = 0;
    memcpy(&net_size, payload, 4);
    meta->total_size = ntohl(net_size);
    if (meta->total_size > CR_FILE_MAX) return CR_ERR_PROTO;

    size_t n = (size_t)len - 4u;
    if (n >= CR_FILE_NAME_MAX) return CR_ERR_PROTO;
    memcpy(meta->name, payload + 4, n);
    meta->name[n] = '\0';
    if (!file_name_ok(meta->name)) return CR_ERR_PROTO;
    return CR_OK;
}
