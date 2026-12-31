#!/system/bin/sh
# 热点门户认证 —— 模块服务（开机常驻，守护门户进程）
#
# 行为：
#   - 开机后拉起门户守护进程；进程意外退出会自动重启
#   - 热点接口由程序自己识别（ap0 / swlan0 / wlan1 / softap0 …），
#     热点开→自动下发规则，热点关→自动撤规则
#   - 想强制指定接口：把接口名写进 /data/adb/hotspot-portal/iface
#   - 想临时停用：/data/adb/hotspot-portal/disabled 文件存在即不启动
MODDIR=${0%/*}
DATA=/data/adb/hotspot-portal
LOG=$DATA/run/module.log
PORT=8080

log() { echo "[$(date '+%m-%d %H:%M:%S')] $*" >> "$LOG"; }

mkdir -p "$DATA/run" "$DATA/assets" 2>/dev/null

# 首次安装铺默认配置（已存在则保留用户设置）
[ -f "$DATA/config.json" ]   || cp -f "$MODDIR/default/config.json"   "$DATA/config.json"   2>/dev/null
[ -f "$DATA/secret" ]        || cp -f "$MODDIR/default/secret"        "$DATA/secret"        2>/dev/null
[ -f "$DATA/admin.secret" ]  || cp -f "$MODDIR/default/admin.secret"  "$DATA/admin.secret"  2>/dev/null
[ -f "$DATA/assets/bg.jpg" ]   || cp -f "$MODDIR/default/assets/bg.jpg"   "$DATA/assets/bg.jpg"   2>/dev/null
[ -f "$DATA/assets/logo.jpg" ] || cp -f "$MODDIR/default/assets/logo.jpg" "$DATA/assets/logo.jpg" 2>/dev/null

# 网页跟随模块目录，升级模块后刷新页面即生效
ln -sfn "$MODDIR/web" "$DATA/web"
ln -sfn "$MODDIR/portalctl.sh" "$DATA/portalctl"
chmod 755 "$MODDIR/portal" 2>/dev/null

# 等系统开机完成（最多 6 分钟）
i=0
while [ "$(getprop sys.boot_completed 2>/dev/null)" != "1" ] && [ $i -lt 120 ]; do
  sleep 3
  i=$((i + 1))
done
sleep 2

IFACE=auto
[ -s "$DATA/iface" ] && IFACE=$(cat "$DATA/iface" 2>/dev/null)
log "模块服务启动，接口=$IFACE 端口=$PORT"

while true; do
  if [ -f "$DATA/disabled" ]; then
    sleep 5
    continue
  fi

  PID=""
  [ -f "$DATA/run/pid" ] && PID=$(cat "$DATA/run/pid" 2>/dev/null)

  if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null; then
    sleep 5
    continue
  fi

  # 接口文件可能被用户改过，每轮重读
  IFACE=auto
  [ -s "$DATA/iface" ] && IFACE=$(cat "$DATA/iface" 2>/dev/null)

  "$MODDIR/portal" --dir "$DATA" --iface "$IFACE" --port "$PORT" >> "$DATA/run/portal.log" 2>&1 &
  echo $! > "$DATA/run/pid"
  log "门户已启动 pid=$! 接口=$IFACE"
  sleep 5
done
