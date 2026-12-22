# chatroom_mvp

基于 Linux 多进程看门狗 + 多线程的局域网聊天室 MVP，支持文字聊天、文件收发、语音与视频中继，并将历史消息持久化到 SQLite。

## 目录结构

```
include/chatroom/error.h    统一错误码 CrStatus
src/protocol/chat_codec.*   TCP 文本/文件协议帧头与文件元数据编解码
src/net/tcp_stream.*        TCP 全量收发（处理 EINTR / 短读写 / MSG_NOSIGNAL）
src/service/chat_server.c   TCP 文字/文件服务器（每连接一个 peer 线程）
src/service/chat_client.c   文字客户端（接收线程 + 终端输入）
src/service/chat_media.*    UDP 媒体中继服务器与语音/视频客户端
src/storage/chat_history.*  SQLite 历史消息存储
src/platform/watchdog.*     fork() 多进程看门狗
src/compat/thread_map.*     g_mapTh2Hnd[] 线程映射表与 thread_create/thread_wait
src/compat/socket.c         对齐旧框架的 tcp_server/tcp_client/udp_server/udp_client 壳
src/compat/main_mvp.c       命令行入口
tests/                      协议编解码与历史库单元测试
scripts/integration_test.sh 一键联调脚本（模式 1/2/3 + 看门狗）
```

## 进程与线程模型

```
main
 └─ watchdog 父进程（src/platform/watchdog.c）
     ├─ fork → 业务子进程：thread_create() → thread_wait()
     │            ├─ [0] tcp_server → chat_server_run()        （服务端）
     │            ├─ [1] tcp_client → chat_client_run()        （模式 1）
     │            ├─ [2] udp_server → chat_media_server_run()  （服务端）
     │            └─ [3] udp_client → chat_media_client_run()  （模式 2/3）
     └─ waitpid 回收、按策略重启、转发 SIGINT/SIGTERM
```

- 服务端 socket（TCP `bind/listen`、UDP `bind`）都在业务子进程的线程里创建，父进程不持有任何监听 fd。子进程异常退出后内核释放端口，重启不会出现端口占用或僵尸进程。
- 父进程收到 `SIGINT`/`SIGTERM` 时转发给子进程并阻塞 `waitpid` 回收，随后退出；子进程收到信号后调用 `thread_request_quit()` 优雅停止各线程。
- 异常退出（非 0 退出码或被信号终止）自动重启，默认最多 3 次、间隔 1 秒，可用环境变量 `CR_WD_MAX_RESTARTS` 调整；子进程正常返回 0 时父进程直接退出，不再重启。
- `g_mapTh2Hnd[]` 的四个槽位与旧框架一致，`socket.c` 只做转发，不改动 protocol/net/service/storage。

## 协议

### TCP 文字/文件协议（37 字节帧头，网络字节序）

| 字段 | 长度 | 说明 |
| --- | --- | --- |
| type | 1 | 1=LOGIN 2=TEXT 3=LOGOUT 4=FILE_META 5=FILE_CHUNK 6=FILE_END |
| sender | 32 | 发送者昵称（`CR_NAME_MAX`） |
| payload_len | 4 | 大端载荷长度，上限 `CR_MSG_MAX`（4096） |

- `FILE_META` 载荷：4 字节大端文件总大小（上限 8 MB）+ 文件名（不含 `\0`，禁止 `/`、`\`、`..`）。
- `FILE_CHUNK` 每帧不超过 4096 字节；`FILE_END` 无载荷。
- 客户端登录后，服务端会回放最近 20 条文字历史消息。

### UDP 媒体协议

帧头 49 字节：`type(1) + sender(32) + seq(4) + frag_idx(4) + frag_total(4) + payload_len(4)`（后四项网络字节序）。

- `type`：1=REG（注册/保活）、2=AUDIO、3=VIDEO。
- 音频每包 1024 字节；视频每帧 160x120 RGB24（57600 字节），按 1200 字节分片，最多 256 片。
- 中继服务器按来源地址维护 peer 表，收到数据后转发给其他所有已注册 peer。
- 媒体客户端按发送者隔离 jitter 重组缓冲（最多 8 路，LRU 淘汰），丢弃上一帧的迟到分片。

## 构建与运行

需要 Linux 环境（或 Docker 容器 `chatroom-test:latest`）：`gcc`、`make`、`libsqlite3-dev`。

```sh
make            # 构建 chatroom 并运行 test_codec / test_history
./chatroom server <tcp_port> [udp_port]
./chatroom client <ip> <tcp_port> <name> 1   # 文字聊天，/send <文件>，/quit
./chatroom client <ip> <udp_port> <name> 2   # 语音
./chatroom client <ip> <udp_port> <name> 3   # 视频
```

无采集设备时可设置 `CR_MEDIA_SIM=1` 使用模拟音视频数据。

### Docker 联调

```sh
docker build -t chatroom-test .
docker run --rm -v "${PWD}:/app" chatroom-test sh -c "make clean && make && sh scripts/integration_test.sh"
```

## 关键边界与说明

- **文件接收**：保存为 `recv_<发送者>_<文件名>`，以 `O_CREAT|O_EXCL` 创建并按序号避让，不覆盖已有文件；`FILE_END` 时校验累计字节数与 `META` 声明一致，不一致或超长即删除残缺文件。
- **媒体并发**：每个视频发送者独立重组缓冲，发送者同名重新注册会清理旧地址条目；`popen` 启动的 `arecord/ffmpeg/ffplay` 使用 `exec` 避免多余 shell，退出路径统一 `pclose` 回收。
- **SQLite**：启用 `WAL`、`busy_timeout=5000`，历史查询在锁内复制结果、锁外回调，避免回放期间阻塞 `INSERT`。
- **测试产物**：`*.db`、`recv_*`、`*.o`、可执行文件与日志均已在 `.gitignore` 忽略。
