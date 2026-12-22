#ifndef CHATROOM_TCP_STREAM_H
#define CHATROOM_TCP_STREAM_H

#include <stddef.h>
#include "chatroom/error.h"

CrStatus tcp_send_all(int fd, const void *buf, size_t len);
CrStatus tcp_recv_all(int fd, void *buf, size_t len);

#endif
