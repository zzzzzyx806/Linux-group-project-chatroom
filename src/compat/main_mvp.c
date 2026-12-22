#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compat/thread_map.h"
#include "platform/watchdog.h"

static void on_sigint(int sig) {
    (void)sig;
    thread_request_quit();
}

/* 业务子进程入口：由看门狗 fork 出的子进程执行 */
static int business_work(void *ctx) {
    (void)ctx;
    thread_create();
    thread_wait();
    return 0;
}

static void usage(const char *prog) {
    fprintf(stderr,
        "用法:\n"
        "  %s server <tcp_port> [udp_port]         (udp_port 默认 %d)\n"
        "  %s client <ip> <port> <name> [mode]\n"
        "      mode 省略或为 1: 文字聊天(TCP, port 为 TCP 端口)\n"
        "      mode=2 语音 / mode=3 视频(UDP, port 为 UDP 端口)\n",
        prog, CR_DEFAULT_UDP_PORT, prog);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    if (strcmp(argv[1], "server") == 0) {
        if (argc < 3) {
            usage(argv[0]);
            return 1;
        }
        g_app_cfg.tcp_port = (uint16_t)atoi(argv[2]);
        g_app_cfg.udp_port = (argc >= 4) ? (uint16_t)atoi(argv[3]) : CR_DEFAULT_UDP_PORT;
        g_app_cfg.mode = 0;
        g_mapTh2Hnd[CR_THREAD_TCP_SERVER].start_flag = 1;
        g_mapTh2Hnd[CR_THREAD_UDP_SERVER].start_flag = 1;
    } else if (strcmp(argv[1], "client") == 0) {
        if (argc < 5) {
            usage(argv[0]);
            return 1;
        }
        snprintf(g_app_cfg.server_ip, sizeof(g_app_cfg.server_ip), "%s", argv[2]);
        int port = atoi(argv[3]);
        snprintf(g_app_cfg.user_name, sizeof(g_app_cfg.user_name), "%s", argv[4]);
        int mode = (argc >= 6) ? atoi(argv[5]) : 1;
        g_app_cfg.mode = mode;

        if (mode == 1) {
            g_app_cfg.tcp_port = (uint16_t)port;
            g_mapTh2Hnd[CR_THREAD_TCP_CLIENT].start_flag = 1;
        } else if (mode == 2 || mode == 3) {
            g_app_cfg.udp_port = (uint16_t)port;
            g_mapTh2Hnd[CR_THREAD_UDP_CLIENT].start_flag = 1;
        } else {
            fprintf(stderr, "无效模式: %d（只能是 1/2/3）\n", mode);
            return 1;
        }
    } else {
        usage(argv[0]);
        return 1;
    }

#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif

    int max_restarts = 3;
    const char *mr = getenv("CR_WD_MAX_RESTARTS");
    if (mr && *mr) max_restarts = atoi(mr);

    WatchdogConfig wd;
    memset(&wd, 0, sizeof(wd));
    wd.work_fn = business_work;
    wd.ctx = NULL;
    wd.max_restarts = max_restarts;
    wd.restart_delay_s = 1;
    wd.stable_secs = 10;
    wd.tag = "watchdog";
    wd.child_signal_handler = on_sigint;

    return watchdog_run(&wd);
}
