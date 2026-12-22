#include "chat_media.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifdef _WIN32
#include <windows.h>
#endif

#define CR_MEDIA_MAX_PEERS   64
#define CR_MEDIA_MAX_STREAMS 8

/* ===================== 媒体包头编解码 ===================== */
CrStatus cr_media_encode_header(const CrMediaHeader *hdr, uint8_t out[CR_MEDIA_WIRE_HDR_SIZE]) {
    if (!hdr || !out) return CR_ERR_ARG;
    if (hdr->payload_len > CR_MEDIA_MAX_PAYLOAD) return CR_ERR_PROTO;

    memset(out, 0, CR_MEDIA_WIRE_HDR_SIZE);
    out[0] = hdr->type;
    memcpy(out + 1, hdr->sender, CR_NAME_MAX);
    out[CR_NAME_MAX] = '\0';

    uint32_t net[4];
    net[0] = htonl(hdr->seq);
    net[1] = htonl(hdr->frag_idx);
    net[2] = htonl(hdr->frag_total);
    net[3] = htonl(hdr->payload_len);
    memcpy(out + 1 + CR_NAME_MAX, net, sizeof(net));
    return CR_OK;
}

CrStatus cr_media_decode_header(const uint8_t in[CR_MEDIA_WIRE_HDR_SIZE], CrMediaHeader *hdr) {
    if (!in || !hdr) return CR_ERR_ARG;

    memset(hdr, 0, sizeof(*hdr));
    hdr->type = in[0];
    memcpy(hdr->sender, in + 1, CR_NAME_MAX);
    hdr->sender[CR_NAME_MAX - 1] = '\0';

    uint32_t net[4];
    memcpy(net, in + 1 + CR_NAME_MAX, sizeof(net));
    hdr->seq = ntohl(net[0]);
    hdr->frag_idx = ntohl(net[1]);
    hdr->frag_total = ntohl(net[2]);
    hdr->payload_len = ntohl(net[3]);

    if (hdr->payload_len > CR_MEDIA_MAX_PAYLOAD) return CR_ERR_PROTO;
    return CR_OK;
}

static void media_sleep_ms(unsigned int ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    (void)nanosleep(&ts, NULL);
#endif
}

/* ===================== UDP 媒体中继服务器 ===================== */
typedef struct {
    int                active;
    char               name[CR_NAME_MAX];
    struct sockaddr_in addr;
} MediaPeer;

static MediaPeer      g_media_peers[CR_MEDIA_MAX_PEERS];
static volatile int   g_media_srv_running = 1;

static int media_addr_equal(const struct sockaddr_in *a, const struct sockaddr_in *b) {
    return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

int chat_media_server_run(uint16_t port) {
    g_media_srv_running = 1;
    memset(g_media_peers, 0, sizeof(g_media_peers));

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind udp");
        close(fd);
        return -1;
    }

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 200000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    printf("[media-srv] UDP 媒体中继监听端口 %u\n", (unsigned)port);
    fflush(stdout);

    uint8_t buf[65536];
    while (g_media_srv_running) {
        struct sockaddr_in src;
        socklen_t sl = sizeof(src);
        ssize_t n = recvfrom(fd, (char *)buf, sizeof(buf), 0,
                             (struct sockaddr *)&src, &sl);
        if (n < (ssize_t)CR_MEDIA_WIRE_HDR_SIZE) continue;

        CrMediaHeader mh;
        if (cr_media_decode_header(buf, &mh) != CR_OK) continue;
        if ((size_t)n < CR_MEDIA_WIRE_HDR_SIZE + (size_t)mh.payload_len) continue;

        int idx = -1;
        for (int i = 0; i < CR_MEDIA_MAX_PEERS; i++) {
            if (g_media_peers[i].active &&
                media_addr_equal(&g_media_peers[i].addr, &src)) {
                idx = i;
                break;
            }
        }
        if (idx < 0) {
            for (int i = 0; i < CR_MEDIA_MAX_PEERS; i++) {
                if (!g_media_peers[i].active) {
                    idx = i;
                    break;
                }
            }
            if (idx >= 0) {
                /* 同名发送者从新端口重新注册时，清掉旧地址条目 */
                for (int k = 0; k < CR_MEDIA_MAX_PEERS; k++) {
                    if (k != idx && g_media_peers[k].active &&
                        strcmp(g_media_peers[k].name, mh.sender) == 0) {
                        g_media_peers[k].active = 0;
                    }
                }
                g_media_peers[idx].active = 1;
                g_media_peers[idx].addr = src;
                snprintf(g_media_peers[idx].name, CR_NAME_MAX, "%s", mh.sender);
                printf("[media-srv] %s 加入 (%s:%u)\n", mh.sender,
                       inet_ntoa(src.sin_addr), (unsigned)ntohs(src.sin_port));
                fflush(stdout);
            }
        }

        if (mh.type == CR_MEDIA_REG || idx < 0) continue;

        for (int i = 0; i < CR_MEDIA_MAX_PEERS; i++) {
            if (!g_media_peers[i].active) continue;
            if (media_addr_equal(&g_media_peers[i].addr, &src)) continue;
            sendto(fd, (const char *)buf, (int)n, 0,
                   (const struct sockaddr *)&g_media_peers[i].addr,
                   sizeof(g_media_peers[i].addr));
        }
    }

    close(fd);
    printf("[media-srv] 媒体中继已停止\n");
    fflush(stdout);
    return 0;
}

void chat_media_server_request_stop(void) {
    g_media_srv_running = 0;
}

/* ===================== UDP 媒体客户端 ===================== */
static volatile int g_media_cli_running = 1;

typedef struct {
    int      active;
    int      have_frame;
    char     sender[CR_NAME_MAX];
    uint32_t seq;
    uint32_t frag_total;
    int      got;
    time_t   last_used;
    int      lens[CR_MEDIA_MAX_FRAGS];
    uint8_t  data[CR_MEDIA_FRAME_SIZE];
} VideoStream;

typedef struct {
    int   sock;
    FILE *play;
    int   mode;
    char  name[CR_NAME_MAX];
} MediaRxCtx;

static void gen_sim(uint8_t *buf, int len, uint32_t seq) {
    for (int i = 0; i < len; i++) {
        buf[i] = (uint8_t)((seq + (uint32_t)i) & 0xffu);
    }
}

/* 每个发送者独占一个 jitter 重组缓冲；没有空槽时淘汰最久未使用的流 */
static VideoStream *find_stream(VideoStream *streams, const char *sender, time_t now) {
    VideoStream *free_slot = NULL;
    VideoStream *lru = NULL;
    for (int i = 0; i < CR_MEDIA_MAX_STREAMS; i++) {
        if (streams[i].active && strcmp(streams[i].sender, sender) == 0) {
            streams[i].last_used = now;
            return &streams[i];
        }
        if (!streams[i].active && !free_slot) free_slot = &streams[i];
        if (streams[i].active && (!lru || streams[i].last_used < lru->last_used)) {
            lru = &streams[i];
        }
    }
    VideoStream *slot = free_slot ? free_slot : lru;
    if (slot) {
        memset(slot, 0, sizeof(*slot));
        slot->active = 1;
        slot->last_used = now;
        snprintf(slot->sender, CR_NAME_MAX, "%s", sender);
    }
    return slot;
}

static void *media_recv_loop(void *arg) {
    MediaRxCtx *ctx = (MediaRxCtx *)arg;
    VideoStream *streams = (VideoStream *)calloc(CR_MEDIA_MAX_STREAMS, sizeof(*streams));
    uint8_t buf[65536];
    long long audio_bytes = 0;
    long long video_bytes = 0;
    time_t last = time(NULL);

    while (g_media_cli_running) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(ctx->sock, (char *)buf, sizeof(buf), 0,
                             (struct sockaddr *)&from, &fl);
        if (n < (ssize_t)CR_MEDIA_WIRE_HDR_SIZE) continue;

        CrMediaHeader mh;
        if (cr_media_decode_header(buf, &mh) != CR_OK) continue;
        if ((size_t)n < CR_MEDIA_WIRE_HDR_SIZE + (size_t)mh.payload_len) continue;
        const uint8_t *data = buf + CR_MEDIA_WIRE_HDR_SIZE;
        uint32_t len = mh.payload_len;

        if (mh.type == CR_MEDIA_AUDIO) {
            if (ctx->play) (void)fwrite(data, 1, len, ctx->play);
            audio_bytes += len;
        } else if (mh.type == CR_MEDIA_VIDEO) {
            if (!streams) continue;
            if (mh.frag_total == 0 || mh.frag_total > CR_MEDIA_MAX_FRAGS) continue;
            if (mh.frag_idx >= mh.frag_total) continue;
            VideoStream *st = find_stream(streams, mh.sender, time(NULL));
            if (!st) continue;

            if (!st->have_frame) {
                st->have_frame = 1;
                st->seq = mh.seq;
                st->frag_total = mh.frag_total;
                st->got = 0;
                memset(st->lens, 0, sizeof(st->lens));
            } else if ((int32_t)(mh.seq - st->seq) < 0) {
                continue; /* 上一帧的迟到分片，直接丢弃，避免回退当前重组缓冲 */
            } else if (mh.seq != st->seq || st->frag_total != mh.frag_total) {
                st->seq = mh.seq;
                st->frag_total = mh.frag_total;
                st->got = 0;
                memset(st->lens, 0, sizeof(st->lens));
            }
            size_t off = (size_t)mh.frag_idx * CR_MEDIA_VIDEO_CHUNK;
            if (off + len <= CR_MEDIA_FRAME_SIZE) {
                memcpy(st->data + off, data, len);
                if (st->lens[mh.frag_idx] == 0) st->got++;
                st->lens[mh.frag_idx] = (int)len;
            }
            if (st->got >= (int)st->frag_total) {
                uint32_t total = 0;
                for (uint32_t i = 0; i < st->frag_total; i++) total += (uint32_t)st->lens[i];
                if (ctx->play) (void)fwrite(st->data, 1, total, ctx->play);
                video_bytes += total;
                st->got = 0;
                memset(st->lens, 0, sizeof(st->lens));
            }
        }

        time_t now = time(NULL);
        if (now - last >= 2) {
            double secs = (double)(now - last);
            printf("[media] %s 收到 音频 %.1f KB/s 视频 %.1f KB/s\n",
                   ctx->name, audio_bytes / 1024.0 / secs, video_bytes / 1024.0 / secs);
            fflush(stdout);
            audio_bytes = 0;
            video_bytes = 0;
            last = now;
        }
    }

    free(streams);
    return NULL;
}

/* 关闭 popen 管道并回收子进程，避免残留 arecord/ffmpeg/ffplay */
static void media_pipe_close(FILE **pf) {
    if (pf && *pf) {
        (void)pclose(*pf);
        *pf = NULL;
    }
}

static void media_send_packet(int sock, const struct sockaddr_in *dst,
                              const CrMediaHeader *hdr, const uint8_t *data, uint32_t len) {
    if (len > CR_MEDIA_MAX_PAYLOAD) len = CR_MEDIA_MAX_PAYLOAD;
    uint8_t pkt[CR_MEDIA_WIRE_HDR_SIZE + CR_MEDIA_MAX_PAYLOAD];
    if (cr_media_encode_header(hdr, pkt) != CR_OK) return;
    if (len > 0) memcpy(pkt + CR_MEDIA_WIRE_HDR_SIZE, data, len);
    (void)sendto(sock, (const char *)pkt, (int)(CR_MEDIA_WIRE_HDR_SIZE + len), 0,
                 (const struct sockaddr *)dst, sizeof(*dst));
}

int chat_media_client_run(const char *ip, uint16_t port, const char *name, int mode) {
    if (!ip || !name || (mode != 2 && mode != 3)) {
        fprintf(stderr, "[media] 参数无效（mode 只能是 2=语音 或 3=视频）\n");
        return -1;
    }
    g_media_cli_running = 1;

    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        perror("socket");
        return -1;
    }

    struct sockaddr_in srv;
    memset(&srv, 0, sizeof(srv));
    srv.sin_family = AF_INET;
    srv.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &srv.sin_addr) <= 0) {
        fprintf(stderr, "[media] 无效服务器 IP: %s\n", ip);
        close(sock);
        return -1;
    }

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 200000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    CrMediaHeader reg;
    memset(&reg, 0, sizeof(reg));
    reg.type = CR_MEDIA_REG;
    reg.frag_total = 1;
    snprintf(reg.sender, CR_NAME_MAX, "%s", name);
    media_send_packet(sock, &srv, &reg, NULL, 0);

    int simulate = (getenv("CR_MEDIA_SIM") != NULL);
    FILE *cap = NULL;
    FILE *play = NULL;
    if (!simulate) {
        if (mode == 2) {
            cap = popen("exec arecord -q -f S16_LE -r 16000 -c 1 -t raw -", "r");
            play = popen("exec aplay -q -f S16_LE -r 16000 -c 1 -t raw -", "w");
        } else {
            char cmd[256];
            snprintf(cmd, sizeof(cmd),
                     "exec ffmpeg -hide_banner -loglevel error -f v4l2 -i /dev/video0 "
                     "-f rawvideo -pix_fmt rgb24 -s %dx%d -r 10 -",
                     CR_MEDIA_FRAME_W, CR_MEDIA_FRAME_H);
            cap = popen(cmd, "r");
            snprintf(cmd, sizeof(cmd),
                     "exec ffplay -hide_banner -loglevel error -f rawvideo -pix_fmt rgb24 "
                     "-s %dx%d -i -",
                     CR_MEDIA_FRAME_W, CR_MEDIA_FRAME_H);
            play = popen(cmd, "w");
        }
        if (!cap) {
            simulate = 1;
            media_pipe_close(&play);
        } else if (!play) {
            media_pipe_close(&cap);
        }
    }

    MediaRxCtx rx;
    rx.sock = sock;
    rx.play = play;
    rx.mode = mode;
    snprintf(rx.name, CR_NAME_MAX, "%s", name);
    pthread_t rx_tid;
    if (pthread_create(&rx_tid, NULL, media_recv_loop, &rx) != 0) {
        fprintf(stderr, "[media] 启动接收线程失败\n");
        media_pipe_close(&play);
        media_pipe_close(&cap);
        close(sock);
        return -1;
    }

    printf("[media] %s 启动 %s 模式: server=%s port=%u (%s)\n", name,
           (mode == 2) ? "语音" : "视频", ip, (unsigned)port,
           simulate ? "模拟采集" : "真实设备采集");
    fflush(stdout);

    uint8_t *frame = (uint8_t *)malloc(CR_MEDIA_FRAME_SIZE);
    if (!frame) {
        g_media_cli_running = 0;
        pthread_join(rx_tid, NULL);
        media_pipe_close(&play);
        media_pipe_close(&cap);
        close(sock);
        return -1;
    }

    uint32_t seq = 0;
    while (g_media_cli_running) {
        if (seq > 0 && seq % 50u == 0) media_send_packet(sock, &srv, &reg, NULL, 0);

        if (mode == 2) {
            uint32_t len = CR_MEDIA_AUDIO_CHUNK;
            if (!simulate) {
                if (!cap) {
                    simulate = 1;
                } else {
                    size_t n = fread(frame, 1, len, cap);
                    if (n == 0) {
                        media_pipe_close(&cap);
                        simulate = 1;
                        printf("[media] 采集设备不可用，切换为模拟模式\n");
                        fflush(stdout);
                    } else {
                        len = (uint32_t)n;
                    }
                }
            }
            if (simulate) {
                gen_sim(frame, CR_MEDIA_AUDIO_CHUNK, seq);
                len = CR_MEDIA_AUDIO_CHUNK;
            }
            CrMediaHeader h;
            memset(&h, 0, sizeof(h));
            h.type = CR_MEDIA_AUDIO;
            snprintf(h.sender, CR_NAME_MAX, "%s", name);
            h.seq = seq++;
            h.frag_idx = 0;
            h.frag_total = 1;
            h.payload_len = len;
            media_send_packet(sock, &srv, &h, frame, len);
            media_sleep_ms(20);
        } else {
            uint32_t len = CR_MEDIA_FRAME_SIZE;
            if (!simulate) {
                if (!cap) {
                    simulate = 1;
                } else {
                    size_t n = fread(frame, 1, len, cap);
                    if (n < len) {
                        media_pipe_close(&cap);
                        simulate = 1;
                        printf("[media] 采集设备不可用，切换为模拟模式\n");
                        fflush(stdout);
                    } else {
                        len = (uint32_t)n;
                    }
                }
            }
            if (simulate) {
                gen_sim(frame, CR_MEDIA_FRAME_SIZE, seq);
                len = CR_MEDIA_FRAME_SIZE;
            }
            uint32_t total = (len + CR_MEDIA_VIDEO_CHUNK - 1u) / CR_MEDIA_VIDEO_CHUNK;
            for (uint32_t i = 0; i < total && g_media_cli_running; i++) {
                uint32_t off = i * CR_MEDIA_VIDEO_CHUNK;
                uint32_t part = (off + CR_MEDIA_VIDEO_CHUNK <= len)
                                    ? CR_MEDIA_VIDEO_CHUNK
                                    : (len - off);
                CrMediaHeader h;
                memset(&h, 0, sizeof(h));
                h.type = CR_MEDIA_VIDEO;
                snprintf(h.sender, CR_NAME_MAX, "%s", name);
                h.seq = seq;
                h.frag_idx = i;
                h.frag_total = total;
                h.payload_len = part;
                media_send_packet(sock, &srv, &h, frame + off, part);
            }
            seq++;
            media_sleep_ms(100);
        }
    }

    g_media_cli_running = 0;
    pthread_join(rx_tid, NULL);
    /* 先关闭播放端（发送 EOF），再回收采集端，确保不残留子进程 */
    media_pipe_close(&play);
    media_pipe_close(&cap);
    free(frame);
    close(sock);
    printf("[media] %s 客户端已停止\n", name);
    fflush(stdout);
    return 0;
}

void chat_media_client_request_stop(void) {
    g_media_cli_running = 0;
}
