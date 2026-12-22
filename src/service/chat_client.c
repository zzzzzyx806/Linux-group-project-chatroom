#include "chat_service.h"
#include "protocol/chat_codec.h"
#include "net/tcp_stream.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CR_CLI_MAX_RECV 16

static volatile int g_running = 1;
static int g_cli_fd = -1;

typedef struct {
    int      active;
    int      failed;
    char     sender[CR_NAME_MAX];
    char     name[CR_FILE_NAME_MAX];
    char     path[CR_NAME_MAX + CR_FILE_NAME_MAX + 32];
    FILE    *fp;
    uint32_t total;
    uint32_t got;
} RecvFile;

static RecvFile g_recv_files[CR_CLI_MAX_RECV];

/* 将任意字符串净化为可以安全拼进文件名的片段 */
static const char *safe_component(const char *in, char *out, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; in && in[i] != '\0' && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
            (c >= 'A' && c <= 'Z') || c == '-' || c == '_') {
            out[j++] = (char)c;
        } else if (c == '.') {
            out[j++] = '_';
        } else {
            out[j++] = '_';
        }
    }
    if (j == 0) {
        snprintf(out, cap, "peer");
        return out;
    }
    out[j] = '\0';
    return out;
}

/* 以 O_EXCL 创建唯一接收文件，避免覆盖已有文件 */
static FILE *recv_open_unique(const char *sender, const char *name,
                              char *out_path, size_t cap) {
    char safe_sender[CR_NAME_MAX];
    char safe_name[CR_FILE_NAME_MAX];
    safe_component(sender, safe_sender, sizeof(safe_sender));
    safe_component(name, safe_name, sizeof(safe_name));

    for (int seq = 0; seq < 1000; seq++) {
        if (seq == 0) {
            snprintf(out_path, cap, "recv_%s_%s", safe_sender, safe_name);
        } else {
            snprintf(out_path, cap, "recv_%s_%d_%s", safe_sender, seq, safe_name);
        }
        int fd = open(out_path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd >= 0) {
            FILE *fp = fdopen(fd, "wb");
            if (!fp) {
                close(fd);
                unlink(out_path);
                return NULL;
            }
            return fp;
        }
        if (errno != EEXIST) return NULL;
    }
    return NULL;
}

static void recv_file_abort(RecvFile *rf) {
    if (!rf) return;
    int had_file = (rf->fp != NULL);
    if (rf->fp) {
        fclose(rf->fp);
        rf->fp = NULL;
    }
    if (had_file && rf->path[0] != '\0') unlink(rf->path);
    rf->path[0] = '\0';
    rf->active = 0;
    rf->failed = 0;
}

static RecvFile *recv_file_find(const char *sender) {
    for (int i = 0; i < CR_CLI_MAX_RECV; i++) {
        if (g_recv_files[i].active && strcmp(g_recv_files[i].sender, sender) == 0) {
            return &g_recv_files[i];
        }
    }
    return NULL;
}

static RecvFile *recv_file_new(const char *sender) {
    for (int i = 0; i < CR_CLI_MAX_RECV; i++) {
        if (!g_recv_files[i].active) {
            memset(&g_recv_files[i], 0, sizeof(g_recv_files[i]));
            g_recv_files[i].active = 1;
            snprintf(g_recv_files[i].sender, CR_NAME_MAX, "%s", sender);
            return &g_recv_files[i];
        }
    }
    return NULL;
}

static void recv_file_cleanup(void) {
    for (int i = 0; i < CR_CLI_MAX_RECV; i++) {
        if (g_recv_files[i].active) recv_file_abort(&g_recv_files[i]);
    }
}

static CrStatus send_frame(int fd, uint8_t type, const char *sender,
                           const uint8_t *payload, uint32_t len) {
    CrMsgHeader h;
    memset(&h, 0, sizeof(h));
    h.type = type;
    h.payload_len = len;
    snprintf(h.sender, CR_NAME_MAX, "%s", sender);

    uint8_t wire[CR_WIRE_HDR_SIZE];
    CrStatus st = cr_encode_header(&h, wire);
    if (st != CR_OK) return st;
    if (tcp_send_all(fd, wire, CR_WIRE_HDR_SIZE) != CR_OK) return CR_ERR_IO;
    if (len > 0 && tcp_send_all(fd, payload, len) != CR_OK) return CR_ERR_IO;
    return CR_OK;
}

static void send_file(int fd, const char *sender, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror("打开文件失败");
        return;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fprintf(stderr, "无法读取文件大小\n");
        fclose(f);
        return;
    }
    long sz = ftell(f);
    if (sz < 0 || (unsigned long)sz > (unsigned long)CR_FILE_MAX) {
        fprintf(stderr, "文件大小不合法（上限 %u 字节）: %s\n", (unsigned)CR_FILE_MAX, path);
        fclose(f);
        return;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return;
    }

    const char *base = strrchr(path, '/');
    const char *bs = strrchr(path, '\\');
    if (bs && (!base || bs > base)) base = bs;
    base = base ? base + 1 : path;
    if (*base == '\0') {
        fprintf(stderr, "文件路径无效\n");
        fclose(f);
        return;
    }

    uint8_t meta_buf[CR_MSG_MAX];
    uint32_t meta_len = 0;
    if (cr_encode_file_meta(base, (uint32_t)sz, meta_buf, sizeof(meta_buf), &meta_len) != CR_OK) {
        fprintf(stderr, "文件名不合法: %s\n", base);
        fclose(f);
        return;
    }
    if (send_frame(fd, CR_MSG_FILE_META, sender, meta_buf, meta_len) != CR_OK) {
        fprintf(stderr, "发送文件元数据失败\n");
        fclose(f);
        return;
    }

    uint8_t chunk[CR_FILE_CHUNK];
    uint32_t sent = 0;
    int failed = 0;
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (send_frame(fd, CR_MSG_FILE_CHUNK, sender, chunk, (uint32_t)n) != CR_OK) {
            failed = 1;
            break;
        }
        sent += (uint32_t)n;
    }
    fclose(f);

    if (!failed && send_frame(fd, CR_MSG_FILE_END, sender, NULL, 0) != CR_OK) {
        failed = 1;
    }
    if (failed) {
        printf("[file] 发送失败/中断: %s (%u/%lu 字节)\n", base,
               (unsigned)sent, (unsigned long)sz);
    } else {
        printf("[file] 发送完成: %s (%u 字节)\n", base, (unsigned)sent);
    }
    fflush(stdout);
}

static void *recv_loop(void *arg) {
    int fd = *(int *)arg;
    while (g_running) {
        uint8_t wire[CR_WIRE_HDR_SIZE];
        CrMsgHeader hdr;
        if (tcp_recv_all(fd, wire, sizeof(wire)) != CR_OK || cr_decode_header(wire, &hdr) != CR_OK) {
            if (g_running) {
                printf("\n[cli] disconnected\n");
                fflush(stdout);
            }
            g_running = 0;
            break;
        }
        char *buf = (char *)malloc(hdr.payload_len + 1);
        if (!buf) {
            g_running = 0;
            break;
        }
        if (hdr.payload_len > 0 && tcp_recv_all(fd, buf, hdr.payload_len) != CR_OK) {
            free(buf);
            g_running = 0;
            break;
        }
        buf[hdr.payload_len] = '\0';

        if (hdr.type == CR_MSG_TEXT) {
            printf("%s: %s\n", hdr.sender, buf);
            fflush(stdout);
        } else if (hdr.type == CR_MSG_FILE_META) {
            CrFileMeta meta;
            if (cr_decode_file_meta((const uint8_t *)buf, hdr.payload_len, &meta) == CR_OK) {
                RecvFile *rf = recv_file_find(hdr.sender);
                if (rf) recv_file_abort(rf);
                else rf = recv_file_new(hdr.sender);
                if (rf) {
                    memset(rf, 0, sizeof(*rf));
                    rf->active = 1;
                    snprintf(rf->sender, CR_NAME_MAX, "%s", hdr.sender);
                    snprintf(rf->name, CR_FILE_NAME_MAX, "%s", meta.name);
                    rf->total = meta.total_size;
                    rf->got = 0;
                    rf->fp = recv_open_unique(hdr.sender, meta.name,
                                              rf->path, sizeof(rf->path));
                    if (rf->fp) {
                        printf("[file] 开始接收 %s 的 %s (%u 字节) -> %s\n",
                               hdr.sender, meta.name, (unsigned)meta.total_size, rf->path);
                    } else {
                        printf("[file] 无法创建接收文件 (发送者=%s 文件=%s)\n",
                               hdr.sender, meta.name);
                        rf->active = 0;
                    }
                    fflush(stdout);
                }
            }
        } else if (hdr.type == CR_MSG_FILE_CHUNK) {
            RecvFile *rf = recv_file_find(hdr.sender);
            if (rf && rf->fp && !rf->failed && hdr.payload_len > 0) {
                if (rf->got + hdr.payload_len > rf->total) {
                    printf("[file] %s 的 %s 超出声明长度 (%u)，丢弃本次接收\n",
                           hdr.sender, rf->name, (unsigned)rf->total);
                    fflush(stdout);
                    recv_file_abort(rf);
                } else {
                    size_t w = fwrite(buf, 1, hdr.payload_len, rf->fp);
                    if (w != hdr.payload_len) {
                        printf("[file] 写入失败，丢弃 %s 的 %s\n", hdr.sender, rf->name);
                        fflush(stdout);
                        recv_file_abort(rf);
                    } else {
                        rf->got += (uint32_t)w;
                    }
                }
            }
        } else if (hdr.type == CR_MSG_FILE_END) {
            RecvFile *rf = recv_file_find(hdr.sender);
            if (rf) {
                if (rf->fp) {
                    fclose(rf->fp);
                    rf->fp = NULL;
                    if (rf->failed || rf->got != rf->total) {
                        printf("[file] 接收不完整: %s 的 %s 收到 %u / 声明 %u 字节，已丢弃\n",
                               hdr.sender, rf->name, (unsigned)rf->got,
                               (unsigned)rf->total);
                        unlink(rf->path);
                    } else {
                        printf("[file] 已接收 %s 的文件 %s -> %s (%u 字节)\n",
                               hdr.sender, rf->name, rf->path, (unsigned)rf->got);
                    }
                    fflush(stdout);
                }
                rf->active = 0;
                rf->failed = 0;
            }
        }
        free(buf);
    }
    return NULL;
}

int chat_client_run(const char *ip, uint16_t port, const char *name) {
    g_running = 1;
    memset(g_recv_files, 0, sizeof(g_recv_files));

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return -1; }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) <= 0 ||
        connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect");
        close(fd);
        return -1;
    }
    g_cli_fd = fd;

    if (send_frame(fd, CR_MSG_LOGIN, name, NULL, 0) != CR_OK) {
        fprintf(stderr, "发送登录包失败\n");
        close(fd);
        g_cli_fd = -1;
        return -1;
    }

    printf("已连接到 %s:%u，昵称: %s\n", ip, (unsigned)port, name);
    printf("命令: 输入文字发送 | /send <文件> 发送图片/语音文件 | /quit 退出\n");
    fflush(stdout);

    pthread_t tid;
    if (pthread_create(&tid, NULL, recv_loop, &fd) != 0) {
        perror("pthread_create");
        close(fd);
        g_cli_fd = -1;
        return -1;
    }

    char line[CR_MSG_MAX];
    while (g_running && fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0') continue;

        if (strcmp(line, "/quit") == 0) {
            send_frame(fd, CR_MSG_LOGOUT, name, NULL, 0);
            break;
        }
        if (strcmp(line, "/help") == 0) {
            printf("命令: 输入文字发送 | /send <文件> 发送图片/语音文件 | /quit 退出\n");
            fflush(stdout);
            continue;
        }
        if (strncmp(line, "/send ", 6) == 0) {
            const char *path = line + 6;
            while (*path == ' ') path++;
            if (*path == '\0') {
                fprintf(stderr, "用法: /send <文件路径>\n");
                continue;
            }
            send_file(fd, name, path);
            continue;
        }
        if (strcmp(line, "/send") == 0) {
            fprintf(stderr, "用法: /send <文件路径>\n");
            continue;
        }

        uint32_t len = (uint32_t)strlen(line);
        send_frame(fd, CR_MSG_TEXT, name, (const uint8_t *)line, len);
    }

    g_running = 0;
    g_cli_fd = -1;
    shutdown(fd, SHUT_RDWR);
    pthread_join(tid, NULL);
    recv_file_cleanup();
    close(fd);
    return 0;
}

void chat_client_request_stop(void) {
    g_running = 0;
    int fd = g_cli_fd;
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
}
