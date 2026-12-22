#ifndef CHATROOM_CHAT_HISTORY_H
#define CHATROOM_CHAT_HISTORY_H

#include <stdint.h>
#include "chatroom/error.h"

typedef struct CrHistory CrHistory;

/* 打开（必要时创建）历史消息库，并建好 messages 表 */
CrStatus cr_history_open(const char *path, CrHistory **out);
void     cr_history_close(CrHistory *h);

/* 追加一条文字消息（线程安全） */
CrStatus cr_history_append_text(CrHistory *h, const char *sender,
                                const char *text, uint32_t len);

/* 按时间正序回调最近 limit 条消息 */
typedef void (*CrHistoryRowFn)(void *ud, int64_t id, const char *created_at,
                               const char *sender, const char *text);
CrStatus cr_history_recent(CrHistory *h, int limit, CrHistoryRowFn cb, void *ud);

#endif
