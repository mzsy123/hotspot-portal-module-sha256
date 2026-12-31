#!/system/bin/sh
# 热点门户 —— 启动脚本（必须用 root 执行）
#
#   su -c "sh /sdcard/Download/hotspot-portal/start.sh"
#
# 作用：把静态程序复制到 /data/local/tmp 可执行区，拉起守护进程，
#       由它接管 ap0 的 80 端口重定向和未认证设备的转发拦截。
set -u

DIR="${PORTAL_DIR:-/sdcard/Download/hotspot-portal}"
RUN="$DIR/run"
BIN=/data/local/tmp/hotspot-portal
IFACE="${PORTAL_IFACE:-}"
PORT="${PORTAL_PORT:-8080}"

if [ "$(/system/bin/id -u 2>/dev/null)" != "0" ]; then
  echo "✗ 需要 root 权限。请这样执行："
  echo "    su -c \"sh $DIR/start.sh\""
  exit 1
fi

[ -f "$DIR/portal" ] || { echo "✗ 找不到 $DIR/portal"; exit 1; }

mkdir -p "$RUN" 2>/dev/null

# 先停掉旧进程，避免端口和 iptables 规则叠加
if [ -f "$RUN/pid" ]; then
  OLD="$(cat "$RUN/pid" 2>/dev/null)"
  if [ -n "${OLD:-}" ]; then
    kill -TERM "$OLD" 2>/dev/null
    sleep 1
  fi
fi

# 没指定就自动找一个已经拿到 IPv4 的热点接口
if [ -z "${IFACE:-}" ]; then
  for cand in ap0 swlan0 wlan1 softap0 ap1; do
    if /system/bin/ip -4 -o addr show "$cand" 2>/dev/null | grep -q "inet "; then
      IFACE="$cand"
      break
    fi
  done
  [ -z "${IFACE:-}" ] && IFACE=ap0
fi

cp -f "$DIR/portal" "$BIN" || { echo "✗ 复制失败：$BIN"; exit 1; }
chmod 755 "$BIN"

# 日志超过 2MB 就先留个尾巴，避免长期跑撑大
LOG="$RUN/portal.log"
if [ -f "$LOG" ] && [ "$(wc -c < "$LOG" 2>/dev/null || echo 0)" -gt 2097152 ]; then
  tail -n 300 "$LOG" > "$LOG.tmp" 2>/dev/null && mv -f "$LOG.tmp" "$LOG"
fi

echo "· 启动门户（接口 $IFACE，端口 $PORT）…"
nohup "$BIN" --dir "$DIR" --iface "$IFACE" --port "$PORT" >> "$RUN/portal.log" 2>&1 &
PID=$!
echo "$PID" > "$RUN/pid"
sleep 1

if ! kill -0 "$PID" 2>/dev/null; then
  echo "✗ 启动失败，最后几行日志："
  tail -n 20 "$RUN/portal.log" 2>/dev/null
  exit 1
fi

GW="$(/system/bin/ip -4 -o addr show "$IFACE" 2>/dev/null | sed -n 's/.*inet \([0-9][0-9.]*\)\/.*/\1/p' | head -n 1)"
if [ -z "${GW:-}" ]; then
  GW="(热点未开启)"
fi

echo ""
echo "✓ 门户已运行  pid=$PID"
echo "  访客认证页 : http://$GW/"
echo "  管理后台   : http://$GW/admin"
echo "  访客口令   : $(cat "$DIR/secret" 2>/dev/null)"
echo "  管理员口令 : $(cat "$DIR/admin.secret" 2>/dev/null)"
echo "  日志       : $RUN/portal.log"
echo ""
echo "提示：口令、文案、背景图都可以在管理后台里改，改完访客刷新即可。"
echo "停止：sh $DIR/stop.sh"
