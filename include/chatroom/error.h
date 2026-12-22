#ifndef CHATROOM_ERROR_H
#define CHATROOM_ERROR_H

typedef enum {
    CR_OK = 0,
    CR_ERR_ARG = -1,
    CR_ERR_IO = -2,
    CR_ERR_EOF = -3,
    CR_ERR_PROTO = -4,
    CR_ERR_NOMEM = -5
} CrStatus;

#endif
