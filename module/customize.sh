#!/system/bin/sh
# 安装脚本：Magisk / KernelSU 通用
ui_print "*******************************"
ui_print "  热点门户认证 (hotspot-portal)"
ui_print "*******************************"

# KernelSU 可能没有 set_perm，补一个最小实现
if ! command -v set_perm >/dev/null 2>&1; then
  set_perm() { chmod "$4" "$1" 2>/dev/null; }
fi
if ! command -v set_perm_recursive >/dev/null 2>&1; then
  set_perm_recursive() {
    find "$1" -type d -exec chmod 0755 {} + 2>/dev/null
    find "$1" -type f -exec chmod 0644 {} + 2>/dev/null
  }
fi

set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/portal" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755
set_perm "$MODPATH/portalctl.sh" 0 0 0755
set_perm "$MODPATH/action.sh" 0 0 0755

mkdir -p /data/adb/hotspot-portal/run /data/adb/hotspot-portal/assets 2>/dev/null

ui_print "- 安装完成，重启手机生效"
ui_print "- 之后只要打开热点，门户自动生效（换设备也不用配置）"
ui_print "- 管理后台: http://<热点网关>/admin"
ui_print "- 默认口令: 访客 8888 / 管理员 admin888"
