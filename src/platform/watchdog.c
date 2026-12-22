#include "watchdog.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_wd_stop = 0;
static volatile sig_atomic_t g_wd_sig  = 0;

static void wd_parent_on_signal(int sig) {
    g_wd_stop = 1;
    g_wd_sig  = sig;
}

static void wd_default_child_on_signal(int sig) {
    (void)sig;
    _exit(0);
}

static void wd_sleep_secs(int secs) {
    for (int i = 0; i < secs * 10 && !g_wd_stop; i++) {
        struct timespec ts = { 0, 100000000L };
        nanosleep(&ts, NULL);
    }
}

static pid_t wd_spawn(const WatchdogConfig *cfg) {
    pid_t pid = fork();
    if (pid != 0) return pid;

    /* ---- 子进程：重置信号，执行真正的业务 ---- */
    g_wd_stop = 0;
    g_wd_sig  = 0;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = cfg->child_signal_handler ? cfg->child_signal_handler
                                              : wd_default_child_on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif

    int rc = cfg->work_fn ? cfg->work_fn(cfg->ctx) : 0;
    fflush(stdout);
    fflush(stderr);
    _exit(rc & 0xff);
}

/* 父进程回收并等待当前子进程结束；返回 waitpid 的 status */
static int wd_reap(pid_t pid) {
    int status = 0;
    for (;;) {
        pid_t r = waitpid(pid, &status, 0);
        if (r == pid) return status;
        if (r < 0 && errno == EINTR) continue;
        return 0;
    }
}

int watchdog_run(const WatchdogConfig *cfg) {
    if (!cfg || !cfg->work_fn) return 1;
    const char *tag = cfg->tag ? cfg->tag : "watchdog";
    int max_restarts = cfg->max_restarts;
    int delay_s = cfg->restart_delay_s > 0 ? cfg->restart_delay_s : 1;
    int stable_s = cfg->stable_secs > 0 ? cfg->stable_secs : 10;

    /* 父进程接管 SIGINT/SIGTERM，用于转发给子进程并优雅退出 */
    g_wd_stop = 0;
    g_wd_sig  = 0;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = wd_parent_on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif

    int restarts = 0;
    int exit_code = 0;

    for (;;) {
        time_t start = time(NULL);
        pid_t pid = wd_spawn(cfg);
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        printf("[%s] 已启动业务子进程 pid=%ld\n", tag, (long)pid);
        fflush(stdout);

        int status = 0;
        for (;;) {
            if (g_wd_stop) {
                int sig = g_wd_sig ? (int)g_wd_sig : SIGTERM;
                printf("[%s] 收到信号 %d，转发给子进程 pid=%ld\n", tag, sig, (long)pid);
                fflush(stdout);
                kill(pid, sig);
                status = wd_reap(pid);
                break;
            }
            pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid) break;
            if (r < 0 && errno != EINTR) break;
            struct timespec ts = { 0, 100000000L };
            nanosleep(&ts, NULL);
        }

        if (g_wd_stop) {
            printf("[%s] 子进程已回收，看门狗退出\n", tag);
            fflush(stdout);
            return 0;
        }

        if (WIFEXITED(status)) {
            exit_code = WEXITSTATUS(status);
            if (exit_code == 0) {
                printf("[%s] 子进程正常退出 (code=0)，不重启\n", tag);
                fflush(stdout);
                return 0;
            }
            printf("[%s] 子进程异常退出 (code=%d)\n", tag, exit_code);
        } else if (WIFSIGNALED(status)) {
            exit_code = 128 + WTERMSIG(status);
            printf("[%s] 子进程被信号终止 (sig=%d)\n", tag, WTERMSIG(status));
        } else {
            exit_code = 1;
            printf("[%s] 子进程异常结束 (status=0x%x)\n", tag, status);
        }
        fflush(stdout);

        if ((int)(time(NULL) - start) >= stable_s) restarts = 0;

        if (max_restarts >= 0 && restarts >= max_restarts) {
            printf("[%s] 达到最大重启次数 %d，放弃重启\n", tag, max_restarts);
            fflush(stdout);
            return exit_code ? exit_code : 1;
        }
        restarts++;
        printf("[%s] %d 秒后重启子进程（第 %d 次）\n", tag, delay_s, restarts);
        fflush(stdout);
        wd_sleep_secs(delay_s);
        if (g_wd_stop) {
            printf("[%s] 等待期间收到退出信号，看门狗退出\n", tag);
            fflush(stdout);
            return 0;
        }
    }
}
