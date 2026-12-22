#include "chat_service.h"
#include "protocol/chat_codec.h"
#include "net/tcp_stream.h"
#include "storage/chat_history.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_PEERS 64
#define HISTORY_REPLAY_LIMIT 20

typedef struct {
    int  fd;
    int  active;
    char name[CR_NAME_MAX];
} Peer;

static Peer             g_peers[MAX_PEERS];
static pthread_mutex_t  g_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int     g_srv_running = 1;
static CrHistory       *g_history = NULL;

static int add_peer(int fd, const char *name) {
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!g_peers[i].active) {
            g_peers[i].fd = fd;
            g_peers[i].active = 1;
            snprintf(g_peers[i].name, CR_NAME_MAX, "%s", name);
            pthread_mutex_unlock(&g_mu);
            return i;
        }
    }
    pthread_mutex_unlock(&g_mu);
    return -1;
}

static void remove_peer_by_fd(int fd) {
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < MAX_PEERS; i++) {
        if (g_peers[i].active && g_peers[i].fd == fd) {
            g_peers[i].active = 0;
            g_peers[i].fd = -1;
            break;
        }
    }
    pthread_mutex_unlock(&g_mu);
}

static void broadcast_frame(int exclude_fd, const uint8_t *wire_hdr, const uint8_t *payload, uint32_t len) {
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!g_peers[i].active || g_peers[i].fd == exclude_fd) continue;
        tcp_send_all(g_peers[i].fd, wire_hdr, CR_WIRE_HDR_SIZE);
        if (len > 0) tcp_send_all(g_peers[i].fd, payload, len);
    }
    pthread_mutex_unlock(&g_mu);
}

/* 给刚加入的客户端回放最近的历史文字消息 */
typedef struct {
    int fd;
} HistorySendCtx;

static void send_history_row(void *ud, int64_t id, const char *created_at,
                             const char *sender, const char *text) {
    HistorySendCtx *ctx = (HistorySendCtx *)ud;
    (void)id;
    (void)created_at;
    size_t len = strlen(text);
    if (len > (size_t)CR_MSG_MAX) return;

    CrMsgHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.type = CR_MSG_TEXT;
    hdr.payload_len = (uint32_t)len;
    snprintf(hdr.sender, CR_NAME_MAX, "%s", sender);

    uint8_t wire[CR_WIRE_HDR_SIZE];
    if (cr_encode_header(&hdr, wire) != CR_OK) return;
    if (tcp_send_all(ctx->fd, wire, sizeof(wire)) != CR_OK) return;
    if (len > 0) (void)tcp_send_all(ctx->fd, text, len);
}

static void *peer_thread(void *arg) {
    int fd = *(int *)arg;
    free(arg);

    uint8_t wire[CR_WIRE_HDR_SIZE];
    CrMsgHeader hdr;
    if (tcp_recv_all(fd, wire, sizeof(wire)) != CR_OK || cr_decode_header(wire, &hdr) != CR_OK) {
        close(fd);
        return NULL;
    }
    if (hdr.type != CR_MSG_LOGIN || add_peer(fd, hdr.sender) < 0) {
        close(fd);
        return NULL;
    }
    printf("[srv] %s joined (fd=%d)\n", hdr.sender, fd);
    fflush(stdout);

    if (g_history) {
        HistorySendCtx ctx;
        ctx.fd = fd;
        (void)cr_history_recent(g_history, HISTORY_REPLAY_LIMIT, send_history_row, &ctx);
    }

    while (g_srv_running) {
        if (tcp_recv_all(fd, wire, sizeof(wire)) != CR_OK) break;
        if (cr_decode_header(wire, &hdr) != CR_OK) break;

        uint8_t *buf = NULL;
        if (hdr.payload_len > 0) {
            buf = (uint8_t *)malloc(hdr.payload_len);
            if (!buf || tcp_recv_all(fd, buf, hdr.payload_len) != CR_OK) {
                free(buf);
                break;
            }
        }

        if (hdr.type == CR_MSG_LOGOUT) {
            free(buf);
            break;
        }
        if (hdr.type == CR_MSG_TEXT) {
            printf("[msg] %s: %.*s\n", hdr.sender, (int)hdr.payload_len,
                   buf ? (char *)buf : "");
            fflush(stdout);
            if (g_history) {
                (void)cr_history_append_text(g_history, hdr.sender,
                                             buf ? (const char *)buf : "",
                                             hdr.payload_len);
            }
            broadcast_frame(fd, wire, buf, hdr.payload_len);
        } else if (hdr.type == CR_MSG_FILE_META) {
            CrFileMeta meta;
            if (cr_decode_file_meta(buf, hdr.payload_len, &meta) == CR_OK) {
                printf("[file] %s 开始发送 %s (%u 字节)\n", hdr.sender,
                       meta.name, (unsigned)meta.total_size);
                fflush(stdout);
                broadcast_frame(fd, wire, buf, hdr.payload_len);
            } else {
                printf("[file] %s 发送了非法的文件元数据\n", hdr.sender);
                fflush(stdout);
            }
        } else if (hdr.type == CR_MSG_FILE_CHUNK) {
            broadcast_frame(fd, wire, buf, hdr.payload_len);
        } else if (hdr.type == CR_MSG_FILE_END) {
            printf("[file] %s 文件发送结束\n", hdr.sender);
            fflush(stdout);
            broadcast_frame(fd, wire, buf, hdr.payload_len);
        }
        free(buf);
    }

    printf("[srv] %s left (fd=%d)\n", hdr.sender, fd);
    fflush(stdout);
    remove_peer_by_fd(fd);
    close(fd);
    return NULL;
}

int chat_server_run(uint16_t port) {
    g_srv_running = 1;
    memset(g_peers, 0, sizeof(g_peers));

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { perror("socket"); return -1; }

    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(srv, 16) < 0) {
        perror("bind/listen");
        close(srv);
        return -1;
    }

    const char *db_path = getenv("CR_HISTORY_DB");
    if (!db_path || !*db_path) db_path = "chat_history.db";
    if (cr_history_open(db_path, &g_history) == CR_OK) {
        printf("[srv] 历史消息库: %s\n", db_path);
    } else {
        g_history = NULL;
        fprintf(stderr, "[srv] 打开历史库失败，历史记录功能关闭\n");
    }
    fflush(stdout);

    printf("[srv] listening on %u\n", (unsigned)port);
    fflush(stdout);

    while (g_srv_running) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(srv, &rfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 200000;
        int r = select(srv + 1, &rfds, NULL, NULL, &tv);
        if (r <= 0) continue;
        if (!FD_ISSET(srv, &rfds)) continue;

        int *cfd = (int *)malloc(sizeof(int));
        if (!cfd) continue;
        *cfd = accept(srv, NULL, NULL);
        if (*cfd < 0) { free(cfd); continue; }

        pthread_t tid;
        if (pthread_create(&tid, NULL, peer_thread, cfd) == 0) {
            pthread_detach(tid);
        } else {
            close(*cfd);
            free(cfd);
        }
    }

    close(srv);
    if (g_history) {
        cr_history_close(g_history);
        g_history = NULL;
    }
    printf("[srv] 文字服务器已停止\n");
    fflush(stdout);
    return 0;
}

void chat_server_request_stop(void) {
    g_srv_running = 0;
}
