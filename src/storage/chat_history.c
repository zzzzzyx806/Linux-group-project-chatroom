#include "chat_history.h"
#include "protocol/chat_codec.h"
#include <sqlite3.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct CrHistory {
    sqlite3      *db;
    sqlite3_stmt *insert_stmt;
};

/* 单进程内历史库访问串行化（多个 peer 线程共用） */
static pthread_mutex_t g_history_mu = PTHREAD_MUTEX_INITIALIZER;

CrStatus cr_history_open(const char *path, CrHistory **out) {
    if (!path || !out) return CR_ERR_ARG;
    *out = NULL;

    sqlite3 *db = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return CR_ERR_IO;
    }
    sqlite3_busy_timeout(db, 5000);
    /* WAL + NORMAL：读写并发时不互相阻塞，降低多客户端同时登录时 SQLITE_BUSY */
    (void)sqlite3_exec(db, "PRAGMA journal_mode=WAL;", NULL, NULL, NULL);
    (void)sqlite3_exec(db, "PRAGMA synchronous=NORMAL;", NULL, NULL, NULL);

    const char *ddl =
        "CREATE TABLE IF NOT EXISTS messages ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "created_at TEXT NOT NULL DEFAULT (datetime('now','localtime')),"
        "sender TEXT NOT NULL,"
        "body TEXT NOT NULL"
        ");";
    char *errmsg = NULL;
    if (sqlite3_exec(db, ddl, NULL, NULL, &errmsg) != SQLITE_OK) {
        sqlite3_free(errmsg);
        sqlite3_close(db);
        return CR_ERR_IO;
    }

    CrHistory *h = (CrHistory *)calloc(1, sizeof(*h));
    if (!h) {
        sqlite3_close(db);
        return CR_ERR_NOMEM;
    }
    h->db = db;
    if (sqlite3_prepare_v2(db, "INSERT INTO messages(sender, body) VALUES(?, ?);",
                           -1, &h->insert_stmt, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        free(h);
        return CR_ERR_IO;
    }
    *out = h;
    return CR_OK;
}

void cr_history_close(CrHistory *h) {
    if (!h) return;
    pthread_mutex_lock(&g_history_mu);
    if (h->insert_stmt) sqlite3_finalize(h->insert_stmt);
    if (h->db) sqlite3_close(h->db);
    pthread_mutex_unlock(&g_history_mu);
    free(h);
}

CrStatus cr_history_append_text(CrHistory *h, const char *sender,
                                const char *text, uint32_t len) {
    if (!h || !sender || (!text && len > 0)) return CR_ERR_ARG;

    pthread_mutex_lock(&g_history_mu);
    sqlite3_reset(h->insert_stmt);
    sqlite3_clear_bindings(h->insert_stmt);
    sqlite3_bind_text(h->insert_stmt, 1, sender, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(h->insert_stmt, 2, text ? text : "", (int)len, SQLITE_TRANSIENT);
    int rc = sqlite3_step(h->insert_stmt);
    if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) {
        sqlite3_reset(h->insert_stmt);
        sqlite3_busy_timeout(h->db, 5000);
        rc = sqlite3_step(h->insert_stmt);
    }
    sqlite3_reset(h->insert_stmt);
    pthread_mutex_unlock(&g_history_mu);

    return (rc == SQLITE_DONE) ? CR_OK : CR_ERR_IO;
}

typedef struct {
    int64_t id;
    char    created_at[32];
    char    sender[CR_NAME_MAX];
    char    body[CR_MSG_MAX + 1];
} HistoryRow;

CrStatus cr_history_recent(CrHistory *h, int limit, CrHistoryRowFn cb, void *ud) {
    if (!h || !cb || limit <= 0) return CR_ERR_ARG;

    const char *sql =
        "SELECT id, created_at, sender, body FROM ("
        "SELECT id, created_at, sender, body FROM messages ORDER BY id DESC LIMIT ?"
        ") ORDER BY id ASC;";

    /* 只在持锁期间读取并复制结果，回调（可能做网络发送）放到锁外，避免阻塞 INSERT */
    pthread_mutex_lock(&g_history_mu);
    sqlite3_stmt *st = NULL;
    CrStatus status = CR_OK;
    HistoryRow *rows = NULL;
    int count = 0, cap = 0;

    if (sqlite3_prepare_v2(h->db, sql, -1, &st, NULL) != SQLITE_OK) {
        status = CR_ERR_IO;
    } else {
        sqlite3_bind_int(st, 1, limit);
        int rc;
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            if (count == cap) {
                int ncap = cap ? cap * 2 : 16;
                HistoryRow *nr = (HistoryRow *)realloc(rows, (size_t)ncap * sizeof(*nr));
                if (!nr) { status = CR_ERR_NOMEM; break; }
                rows = nr;
                cap = ncap;
            }
            HistoryRow *row = &rows[count];
            memset(row, 0, sizeof(*row));
            row->id = sqlite3_column_int64(st, 0);
            const char *ts = (const char *)sqlite3_column_text(st, 1);
            const char *sender = (const char *)sqlite3_column_text(st, 2);
            const char *body = (const char *)sqlite3_column_text(st, 3);
            snprintf(row->created_at, sizeof(row->created_at), "%s", ts ? ts : "");
            snprintf(row->sender, sizeof(row->sender), "%s", sender ? sender : "");
            int blen = sqlite3_column_bytes(st, 3);
            if (blen > CR_MSG_MAX) blen = CR_MSG_MAX;
            if (body && blen > 0) memcpy(row->body, body, (size_t)blen);
            row->body[blen] = '\0';
            count++;
        }
        if (rc != SQLITE_DONE && status == CR_OK) status = CR_ERR_IO;
        sqlite3_finalize(st);
    }
    pthread_mutex_unlock(&g_history_mu);

    for (int i = 0; i < count; i++) {
        cb(ud, rows[i].id, rows[i].created_at, rows[i].sender, rows[i].body);
    }
    free(rows);
    return status;
}
