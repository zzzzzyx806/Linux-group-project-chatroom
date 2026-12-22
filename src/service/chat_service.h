#ifndef CHATROOM_CHAT_SERVICE_H
#define CHATROOM_CHAT_SERVICE_H

#include <stdint.h>

int chat_server_run(uint16_t port);
int chat_client_run(const char *ip, uint16_t port, const char *name);
void chat_server_request_stop(void);
void chat_client_request_stop(void);

#endif
