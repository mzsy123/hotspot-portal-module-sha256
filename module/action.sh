#!/system/bin/sh
# 在 Root 管理器里点「操作」时执行：打印状态，并直接打开管理后台
DATA=/data/adb/hotspot-portal

gw=""
for i in ap0 swlan0 wlan1 softap0 ap1; do
  a=$(/system/bin/ip -4 -o addr show "$i" 2>/dev/null | sed -n 's/.*inet \([0-9][0-9.]*\)\/.*/\1/p' | head -n 1)
  if [ -n "$a" ]; then
    gw=$a
    iface=$i
    break
  fi
done

echo "热点门户认证"
echo "访客口令：$(cat "$DATA/secret" 2>/dev/null)"
echo "管理员口令：$(cat "$DATA/admin.secret" 2>/dev/null)"

# 管理后台始终走本机回环：热点开没开都能进
LOCAL=http://127.0.0.1:8080/admin

if [ -n "$gw" ]; then
  if /system/bin/iptables -w 5 -S CP_FWD >/dev/null 2>&1; then
    echo "规则状态：已生效（$iface $gw）"
  else
    echo "规则状态：未生效（热点刚开，几秒后重试）"
  fi
  echo "访客认证页：http://$gw/"
else
  echo "热点未开启：访客侧暂不可用，管理后台仍可进"
fi

echo "管理后台：$LOCAL"
echo "正在打开浏览器…"

/system/bin/am start -a android.intent.action.VIEW -d "$LOCAL" --user 0 >/dev/null 2>&1 \
  || /system/bin/am start -a android.intent.action.VIEW -d "$LOCAL" >/dev/null 2>&1 \
  || echo "自动打开失败，请手动访问 $LOCAL"
