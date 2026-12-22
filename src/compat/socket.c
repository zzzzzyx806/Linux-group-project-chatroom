#include "socket.h"
#include "thread_map.h"
#include "service/chat_service.h"
#include "service/chat_media.h"

void *tcp_server(void *arg) {
    (void)arg;
    chat_server_run(g_app_cfg.tcp_port);
    g_mapTh2Hnd[CR_THREAD_TCP_SERVER].thread_quit_flag = 1;
    return NULL;
}

void *tcp_client(void *arg) {
    (void)arg;
    chat_client_run(g_app_cfg.server_ip, g_app_cfg.tcp_port, g_app_cfg.user_name);
    g_mapTh2Hnd[CR_THREAD_TCP_CLIENT].thread_quit_flag = 1;
    return NULL;
}

void *udp_server(void *arg) {
    (void)arg;
    chat_media_server_run(g_app_cfg.udp_port);
    g_mapTh2Hnd[CR_THREAD_UDP_SERVER].thread_quit_flag = 1;
    return NULL;
}

void *udp_client(void *arg) {
    (void)arg;
    chat_media_client_run(g_app_cfg.server_ip, g_app_cfg.udp_port,
                          g_app_cfg.user_name, g_app_cfg.mode);
    g_mapTh2Hnd[CR_THREAD_UDP_CLIENT].thread_quit_flag = 1;
    return NULL;
}
