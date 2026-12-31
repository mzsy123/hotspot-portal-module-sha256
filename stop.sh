#!/system/bin/sh
# 热点门户 —— 停止脚本（需要 root）
#
#   su -c "sh /sdcard/Download/hotspot-portal/stop.sh"
#
# 结束守护进程：它会自己撤掉 iptables 规则（重定向 + 转发拦截），
# 若进程已不在，则在这里兜底清理。
set -u

DIR="${PORTAL_DIR:-/sdcard/Download/hotspot-portal}"
RUN="$DIR/run"
IFACE="${PORTAL_IFACE:-ap0}"
PORT="${PORTAL_PORT:-8080}"

if [ "$(/system/bin/id -u 2>/dev/null)" != "0" ]; then
  echo "✗ 需要 root：su -c \"sh $DIR/stop.sh\""
  exit 1
fi

PID=""
[ -f "$RUN/pid" ] && PID="$(cat "$RUN/pid" 2>/dev/null)"

if [ -n "${PID:-}" ] && kill -0 "$PID" 2>/dev/null; then
  echo "· 正在停止 pid=$PID …"
  kill -TERM "$PID" 2>/dev/null
  i=0
  while [ $i -lt 6 ] && kill -0 "$PID" 2>/dev/null; do
    sleep 0.5
    i=$((i + 1))
  done
  if kill -0 "$PID" 2>/dev/null; then
    echo "· 未响应，强制结束"
    kill -9 "$PID" 2>/dev/null
  fi
else
  echo "· 进程不在运行"
fi
rm -f "$RUN/pid" 2>/dev/null

# 兜底：进程被强杀时规则可能残留
IPT=/system/bin/iptables
IPT6=/system/bin/ip6tables
if [ -x "$IPT" ]; then
  n=0
  while "$IPT" -w 5 -C FORWARD -i "$IFACE" -j CP_FWD 2>/dev/null && [ $n -lt 5 ]; do
    "$IPT" -w 5 -D FORWARD -i "$IFACE" -j CP_FWD 2>/dev/null
    n=$((n + 1))
  done
  n=0
  while "$IPT" -w 5 -t nat -C PREROUTING -i "$IFACE" -p tcp --dport 80 -j CP_NAT 2>/dev/null && [ $n -lt 5 ]; do
    "$IPT" -w 5 -t nat -D PREROUTING -i "$IFACE" -p tcp --dport 80 -j CP_NAT 2>/dev/null
    n=$((n + 1))
  done
  "$IPT" -w 5 -F CP_FWD 2>/dev/null
  "$IPT" -w 5 -F CP_ALLOW 2>/dev/null
  "$IPT" -w 5 -X CP_FWD 2>/dev/null
  "$IPT" -w 5 -X CP_ALLOW 2>/dev/null
  "$IPT" -w 5 -t nat -F CP_NAT 2>/dev/null
  "$IPT" -w 5 -t nat -X CP_NAT 2>/dev/null
fi
if [ -x "$IPT6" ]; then
  n=0
  while "$IPT6" -w 5 -C FORWARD -i "$IFACE" -j CP_FWD 2>/dev/null && [ $n -lt 5 ]; do
    "$IPT6" -w 5 -D FORWARD -i "$IFACE" -j CP_FWD 2>/dev/null
    n=$((n + 1))
  done
  "$IPT6" -w 5 -F CP_FWD 2>/dev/null
  "$IPT6" -w 5 -F CP_ALLOW 2>/dev/null
  "$IPT6" -w 5 -X CP_FWD 2>/dev/null
  "$IPT6" -w 5 -X CP_ALLOW 2>/dev/null
fi

echo "✓ 已停止，网络限制已解除"
