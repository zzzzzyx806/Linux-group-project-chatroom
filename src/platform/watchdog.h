#ifndef CHATROOM_WATCHDOG_H
#define CHATROOM_WATCHDOG_H

/*
 * 多进程看门狗：
 *   watchdog_run() 由 main() 调用：父进程 fork 出业务子进程，子进程执行
 *   work_fn()；父进程负责 waitpid 回收、按策略重启异常退出的子进程、
 *   转发/处理 SIGINT 与 SIGTERM。子进程内再走 thread_create()/thread_wait()。
 */

typedef int (*WatchdogWorkFn)(void *ctx);

typedef struct {
    WatchdogWorkFn work_fn;
    void          *ctx;
    int            max_restarts;   /* 最大重启次数；< 0 表示不限制，0 表示不重启 */
    int            restart_delay_s;/* 异常退出后等待多久再重启（秒） */
    int            stable_secs;    /* 子进程连续存活超过该秒数，清零已重启计数 */
    const char    *tag;            /* 日志前缀 */
    void         (*child_signal_handler)(int); /* 子进程 SIGINT/SIGTERM 处理，可为 NULL */
} WatchdogConfig;

/* 仅在子进程中返回（返回后调用方执行 work_fn 并退出）；父进程在此函数内
 * 完成全部回收与重启循环后才返回。返回值用于 main() 退出码。 */
int watchdog_run(const WatchdogConfig *cfg);

#endif
