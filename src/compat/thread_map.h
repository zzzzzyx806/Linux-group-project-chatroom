#ifndef CHATROOM_THREAD_MAP_H
#define CHATROOM_THREAD_MAP_H

#include <stdint.h>

#define CR_DEFAULT_UDP_PORT 8890

/* 线程位：与框架 g_mapTh2Hnd[] 的四个槽位一一对应 */
#define CR_THREAD_TCP_SERVER 0
#define CR_THREAD_TCP_CLIENT 1
#define CR_THREAD_UDP_SERVER 2
#define CR_THREAD_UDP_CLIENT 3
#define CR_THREAD_COUNT      4

typedef struct tagthread2handler {
    int   start_flag;        /* 1 = 启动该线程 */
    int   thread_quit_flag;  /* 线程退出后置 1 */
    void *(*thread_Handler)(void *);
} s_mapTh2Hnd;

typedef struct {
    char     server_ip[64];
    uint16_t tcp_port;
    uint16_t udp_port;
    char     user_name[32];
    int      mode;           /* 1=文字 2=语音 3=视频 */
} CrAppConfig;

extern CrAppConfig  g_app_cfg;
extern volatile int g_app_quit;
extern s_mapTh2Hnd  g_mapTh2Hnd[];

/* 按照 start_flag 创建线程，并 join 所有已启动线程 */
int  thread_create(void);
int  thread_wait(void);
/* 通知所有服务线程退出（可在 SIGINT 处理中调用） */
void thread_request_quit(void);

#endif
