#include "tcp_stream.h"
#include <errno.h>
#include <stdint.h>
#include <sys/socket.h>

CrStatus tcp_send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return CR_ERR_IO;
        }
        if (n == 0) return CR_ERR_EOF;
        sent += (size_t)n;
    }
    return CR_OK;
}

CrStatus tcp_recv_all(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return CR_ERR_IO;
        }
        if (n == 0) return (got == 0) ? CR_ERR_EOF : CR_ERR_PROTO;
        got += (size_t)n;
    }
    return CR_OK;
}
