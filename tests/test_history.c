#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "storage/chat_history.h"

typedef struct {
    int  count;
    char last_sender[32];
    char last_body[64];
} RowCtx;

static void on_row(void *ud, int64_t id, const char *created_at,
                   const char *sender, const char *body) {
    RowCtx *ctx = (RowCtx *)ud;
    (void)id;
    (void)created_at;
    ctx->count++;
    snprintf(ctx->last_sender, sizeof(ctx->last_sender), "%s", sender);
    snprintf(ctx->last_body, sizeof(ctx->last_body), "%s", body);
}

int main(void) {
    const char *path = "test_history.db";
    remove(path);

    CrHistory *h = NULL;
    assert(cr_history_open(path, &h) == CR_OK);
    assert(cr_history_append_text(h, "alice", "hello", 5) == CR_OK);
    assert(cr_history_append_text(h, "bob", "hi alice", 8) == CR_OK);

    RowCtx ctx = {0};
    assert(cr_history_recent(h, 10, on_row, &ctx) == CR_OK);
    assert(ctx.count == 2);
    assert(strcmp(ctx.last_sender, "bob") == 0);
    assert(strcmp(ctx.last_body, "hi alice") == 0);

    cr_history_close(h);
    remove(path);
    return 0;
}
