#!/system/bin/sh
# 卸载时收摊：终止门户进程（它会自行撤掉 iptables 规则）
DATA=/data/adb/hotspot-portal

if [ -f "$DATA/run/pid" ]; then
  PID=$(cat "$DATA/run/pid" 2>/dev/null)
  [ -n "$PID" ] && kill -TERM "$PID" 2>/dev/null
  sleep 1
  rm -f "$DATA/run/pid"
fi

# 兜底清理自己名下的链
for IPT in /system/bin/iptables /system/bin/ip6tables; do
  [ -x "$IPT" ] || continue
  "$IPT" -w 5 -F CP_FWD 2>/dev/null
  "$IPT" -w 5 -F CP_ALLOW 2>/dev/null
  "$IPT" -w 5 -X CP_FWD 2>/dev/null
  "$IPT" -w 5 -X CP_ALLOW 2>/dev/null
done
/system/bin/iptables -w 5 -t nat -F CP_NAT 2>/dev/null
/system/bin/iptables -w 5 -t nat -X CP_NAT 2>/dev/null

# 保留 $DATA 里的口令和图片，重装后设置不会丢
