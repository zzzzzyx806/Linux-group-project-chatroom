#!/bin/sh
# 最小联调脚本：一键起停服务端（含看门狗），并用模拟客户端跑模式 1/2/3。
# 用法：sh scripts/integration_test.sh
# 依赖：已在仓库根目录执行 make 生成 ./chatroom（脚本会自动尝试 make）。
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

if [ ! -x ./chatroom ]; then
    make all
fi

WORK=$(mktemp -d)
SRV_PID=""
cleanup() {
    if [ -n "$SRV_PID" ] && kill -0 "$SRV_PID" 2>/dev/null; then
        kill -TERM "$SRV_PID" 2>/dev/null || true
        wait "$SRV_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT INT TERM

TCP_PORT=${CR_TEST_TCP_PORT:-19000}
UDP_PORT=${CR_TEST_UDP_PORT:-19001}

cp ./chatroom "$WORK/chatroom"
cd "$WORK"
mkdir -p alice bob

# 准备测试文件
dd if=/dev/urandom of=payload.bin bs=1024 count=8 2>/dev/null

# ---------- 启动服务端（父进程看门狗 + 子进程业务线程） ----------
CR_HISTORY_DB="$WORK/chat_history.db" ./chatroom server "$TCP_PORT" "$UDP_PORT" >server.log 2>&1 &
SRV_PID=$!

i=0
while ! grep -q "listening on" server.log 2>/dev/null; do
    i=$((i + 1))
    if [ "$i" -gt 50 ] || ! kill -0 "$SRV_PID" 2>/dev/null; then
        echo "[FAIL] 服务端启动失败"
        cat server.log
        exit 1
    fi
    sleep 0.1
done
echo "[PASS] 服务端已启动 TCP=$TCP_PORT UDP=$UDP_PORT"

# ---------- 模式 1：文字聊天 + 文件发送 ----------
(
    cd alice
    { sleep 1; printf 'hello from alice\n'; sleep 1; printf '/send ../payload.bin\n'; sleep 1; printf '/quit\n'; } \
        | timeout 15 ../chatroom client 127.0.0.1 "$TCP_PORT" alice 1
) >alice.log 2>&1 &
A_PID=$!
(
    cd bob
    { sleep 4; printf '/quit\n'; } \
        | timeout 15 ../chatroom client 127.0.0.1 "$TCP_PORT" bob 1
) >bob.log 2>&1 &
B_PID=$!

wait "$A_PID" || true
wait "$B_PID" || true

grep -q "hello from alice" bob.log || { echo "[FAIL] 模式1 文字广播失败"; cat bob.log; exit 1; }
RECV=$(ls bob/recv_alice_* 2>/dev/null | head -n 1 || true)
if [ -z "$RECV" ] || ! cmp -s payload.bin "$RECV"; then
    echo "[FAIL] 模式1 文件接收不一致 ($RECV)"
    cat bob.log
    exit 1
fi
if grep -q "接收不完整" bob.log; then
    echo "[FAIL] 模式1 文件校验异常"
    cat bob.log
    exit 1
fi
echo "[PASS] 模式1 文字聊天与文件传输（$(basename "$RECV") 字节一致）"

# 历史回放：新客户端加入应收到之前的文字消息
{
    sleep 1
    printf '/quit\n'
} | timeout 10 ./chatroom client 127.0.0.1 "$TCP_PORT" carol 1 >carol.log 2>&1 || true
grep -q "hello from alice" carol.log || { echo "[FAIL] 历史消息回放失败"; cat carol.log; exit 1; }
echo "[PASS] 历史消息回放"

# ---------- 看门狗：强杀业务子进程后应自动重启并重新监听 ----------
CHILD_PID=$(sed -n 's/.*已启动业务子进程 pid=\([0-9][0-9]*\).*/\1/p' server.log | head -n 1)
if [ -n "$CHILD_PID" ]; then
    kill -9 "$CHILD_PID" 2>/dev/null || true
    i=0
    while [ "$(grep -c 'listening on' server.log)" -lt 2 ]; do
        i=$((i + 1))
        if [ "$i" -gt 50 ]; then
            echo "[FAIL] 看门狗未重启业务子进程"
            cat server.log
            exit 1
        fi
        sleep 0.2
    done
    grep -Eq "子进程被信号终止|子进程异常退出" server.log || { echo "[FAIL] 未记录异常退出"; cat server.log; exit 1; }
    echo "[PASS] 看门狗回收并重启业务子进程"
else
    echo "[WARN] 未解析到子进程 pid，跳过看门狗强杀测试"
fi

# ---------- 模式 2/3：UDP 媒体中继（无设备时自动模拟采集） ----------
CR_MEDIA_SIM=1 timeout 3 ./chatroom client 127.0.0.1 "$UDP_PORT" dave 2 >media2.log 2>&1 || true
CR_MEDIA_SIM=1 timeout 3 ./chatroom client 127.0.0.1 "$UDP_PORT" erin 3 >media3.log 2>&1 || true

grep -q "启动 语音 模式" media2.log || { echo "[FAIL] 模式2 启动失败"; cat media2.log; exit 1; }
grep -q "启动 视频 模式" media3.log || { echo "[FAIL] 模式3 启动失败"; cat media3.log; exit 1; }
grep -q "media-srv" server.log || { echo "[FAIL] 媒体中继未收到客户端注册"; cat server.log; exit 1; }
echo "[PASS] 模式2/3 UDP 媒体中继"

# 检查残留媒体子进程
if ps -eo args 2>/dev/null | grep -Eq '(^|/)(arecord|aplay|ffmpeg|ffplay)( |$)'; then
    echo "[FAIL] 存在残留的媒体子进程"
    ps -eo args | grep -E 'arecord|aplay|ffmpeg|ffplay' || true
    exit 1
fi
echo "[PASS] 无残留媒体子进程"

# ---------- 停止服务端 ----------
kill -TERM "$SRV_PID"
wait "$SRV_PID" || true
SRV_PID=""
grep -q "看门狗退出" server.log || { echo "[FAIL] 服务端未优雅停止"; cat server.log; exit 1; }
echo "[PASS] 服务端优雅停止"
echo "ALL PASS"
