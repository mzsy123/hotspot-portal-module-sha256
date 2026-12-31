#!/system/bin/sh
# 热点门户 —— 手动控制 / 自检
#   sh /data/adb/hotspot-portal/portalctl status
#   sh /data/adb/hotspot-portal/portalctl stop|start|restart|log
DATA=/data/adb/hotspot-portal
LOG=$DATA/run/portal.log
MLOG=$DATA/run/module.log

pid() { [ -f "$DATA/run/pid" ] && cat "$DATA/run/pid" 2>/dev/null; }
alive() { P=$(pid); [ -n "$P" ] && kill -0 "$P" 2>/dev/null; }

case "$1" in
  status)
    echo "== 进程 =="
    if alive; then echo "运行中 pid=$(pid)"; else echo "未运行"; fi
    [ -f "$DATA/disabled" ] && echo "（已被 disabled 标记停用）"

    echo ""
    echo "== 热点接口 =="
    IF=$(cat "$DATA/iface" 2>/dev/null)
    [ -z "$IF" ] && IF=auto
    echo "配置：$IF"
    /system/bin/ip -4 -o addr 2>/dev/null | sed -n 's/^[0-9]*: \([a-z0-9_.]*\) *inet \([0-9.]*\)\/\([0-9]*\).*/  \1  \2\/\3/p'

    echo ""
    echo "== 规则 =="
    IPT=/system/bin/iptables
    if [ -x "$IPT" ]; then
      "$IPT" -w 5 -S CP_FWD >/dev/null 2>&1 && echo "门户链：已建立" || echo "门户链：未建立（热点未开或规则未下发）"
      "$IPT" -w 5 -t nat -S CP_NAT >/dev/null 2>&1 && echo "重定向链：已建立" || echo "重定向链：未建立"
    else
      echo "找不到 iptables"
    fi

    echo ""
    echo "== 口令 =="
    echo "访客   : $(cat "$DATA/secret" 2>/dev/null)"
    echo "管理员 : $(cat "$DATA/admin.secret" 2>/dev/null)"

    echo ""
    echo "== 已放行 =="
    if [ -s "$DATA/run/clients.tsv" ]; then cat "$DATA/run/clients.tsv"; else echo "（暂无）"; fi

    echo ""
    echo "== 最近日志 =="
    tail -n 10 "$LOG" 2>/dev/null
    ;;

  start)
    rm -f "$DATA/disabled"
    echo "已启用；若进程没在跑，服务会在 5 秒内拉起"
    ;;

  stop)
    touch "$DATA/disabled"
    P=$(pid)
    [ -n "$P" ] && kill -TERM "$P" 2>/dev/null
    echo "已停止，规则会被撤掉"
    ;;

  restart)
    rm -f "$DATA/disabled"
    P=$(pid)
    [ -n "$P" ] && kill -TERM "$P" 2>/dev/null
    echo "已重启，约 5 秒后恢复"
    ;;

  log)
    tail -n 80 "$LOG" 2>/dev/null
    echo "---- 模块日志 ----"
    tail -n 20 "$MLOG" 2>/dev/null
    ;;

  *)
    echo "用法: sh $0 {status|start|stop|restart|log}"
    ;;
esac
