CC ?= gcc
CFLAGS := -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O2 -Iinclude -Isrc -pthread
LDLIBS := -pthread -lsqlite3

SRCS_LIB := src/protocol/chat_codec.c \
            src/net/tcp_stream.c \
            src/service/chat_server.c \
            src/service/chat_client.c \
            src/service/chat_media.c \
            src/storage/chat_history.c \
            src/platform/watchdog.c \
            src/compat/socket.c \
            src/compat/thread_map.c
OBJS_LIB := $(SRCS_LIB:.c=.o)

all: chatroom test_codec test_history

chatroom: $(OBJS_LIB) src/compat/main_mvp.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

test_codec: src/protocol/chat_codec.o tests/test_chat_codec.o
	$(CC) $(CFLAGS) -o $@ $^
	./test_codec

test_history: src/storage/chat_history.o tests/test_history.o
	$(CC) $(CFLAGS) -o $@ $^ -pthread -lsqlite3
	./test_history

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS_LIB) src/compat/main_mvp.o tests/test_chat_codec.o tests/test_history.o chatroom test_codec test_history
