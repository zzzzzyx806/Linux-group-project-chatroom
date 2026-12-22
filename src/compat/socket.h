#ifndef CHATROOM_SOCKET_H
#define CHATROOM_SOCKET_H

/*
 * 与旧框架 socket.c 对齐的四个线程入口壳：
 *   [0] tcp_server  -> chat_server_run()
 *   [1] tcp_client  -> chat_client_run()
 *   [2] udp_server  -> chat_media_server_run()
 *   [3] udp_client  -> chat_media_client_run()
 * 由 g_mapTh2Hnd[] 直接引用，核心 protocol/net/service/storage 不做改动。
 */
void *tcp_server(void *arg);
void *tcp_client(void *arg);
void *udp_server(void *arg);
void *udp_client(void *arg);

#endif
