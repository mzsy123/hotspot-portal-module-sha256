#!/system/bin/sh
# 热点门户 —— 查看运行状态（需要 root）
#
#   su -c "sh /sdcard/Download/hotspot-portal/status.sh"
set -u

DIR="${PORTAL_DIR:-/sdcard/Download/hotspot-portal}"
RUN="$DIR/run"
IFACE="${PORTAL_IFACE:-ap0}"

echo "==== 进程 ===="
if [ -f "$RUN/pid" ] && kill -0 "$(cat "$RUN/pid" 2>/dev/null)" 2>/dev/null; then
  echo "运行中  pid=$(cat "$RUN/pid")"
else
  echo "未运行"
fi

echo ""
echo "==== 热点 ===="
/system/bin/ip -4 -o addr show "$IFACE" 2>/dev/null | sed -n 's/.*inet \([0-9][0-9.]*\)\/\([0-9]*\).*/接口 '"$IFACE"'  地址 \1\/\2/p' || echo "接口 $IFACE 没有 IPv4"

echo ""
echo "==== iptables ===="
IPT=/system/bin/iptables
if [ -x "$IPT" ]; then
  if "$IPT" -w 5 -C FORWARD -i "$IFACE" -j CP_FWD 2>/dev/null; then
    echo "转发拦截: 已生效"
  else
    echo "转发拦截: 未生效（规则不在）"
  fi
  if "$IPT" -w 5 -t nat -C PREROUTING -i "$IFACE" -p tcp --dport 80 -j CP_NAT 2>/dev/null; then
    echo "80 重定向: 已生效"
  else
    echo "80 重定向: 未生效"
  fi
  echo "已放行设备:"
  "$IPT" -w 5 -S CP_ALLOW 2>/dev/null | sed -n 's/.*--mac-source \([0-9a-fA-F:]*\).*/  \1/p'
fi

echo ""
echo "==== 口令 ===="
echo "访客   : $(cat "$DIR/secret" 2>/dev/null)"
echo "管理员 : $(cat "$DIR/admin.secret" 2>/dev/null)"

echo ""
echo "==== 最近日志 ===="
tail -n 12 "$RUN/portal.log" 2>/dev/null || echo "(无日志)"
