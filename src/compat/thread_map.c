#include "thread_map.h"
#include "socket.h"
#include "service/chat_service.h"
#include "service/chat_media.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

CrAppConfig  g_app_cfg;
volatile int g_app_quit = 0;

/* 与旧框架一致：四个槽位直接对应 socket.c 的 tcp_server/tcp_client/udp_server/udp_client */
s_mapTh2Hnd g_mapTh2Hnd[CR_THREAD_COUNT] = {
    {0, 0, tcp_server},
    {0, 0, tcp_client},
    {0, 0, udp_server},
    {0, 0, udp_client}
};

static pthread_t g_tids[CR_THREAD_COUNT];
static int       g_started[CR_THREAD_COUNT];

int thread_create(void) {
    memset(g_started, 0, sizeof(g_started));
    for (int i = 0; i < CR_THREAD_COUNT; i++) {
        g_mapTh2Hnd[i].thread_quit_flag = 0;
        if (!g_mapTh2Hnd[i].start_flag) continue;
        if (pthread_create(&g_tids[i], NULL, g_mapTh2Hnd[i].thread_Handler, NULL) != 0) {
            fprintf(stderr, "[thread] 启动线程 #%d 失败\n", i);
            continue;
        }
        g_started[i] = 1;
        printf("[thread] 启动线程 #%d\n", i);
    }
    fflush(stdout);
    return 0;
}

int thread_wait(void) {
    for (int i = 0; i < CR_THREAD_COUNT; i++) {
        if (!g_started[i]) continue;
        pthread_join(g_tids[i], NULL);
        g_mapTh2Hnd[i].thread_quit_flag = 1;
        printf("[thread] 线程 #%d 已退出\n", i);
        fflush(stdout);
    }
    return 0;
}

void thread_request_quit(void) {
    g_app_quit = 1;
    chat_server_request_stop();
    chat_client_request_stop();
    chat_media_server_request_stop();
    chat_media_client_request_stop();
}
