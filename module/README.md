# 热点门户认证 · Root 模块

> 原作者：B站9008深度刷机　·　Fork 二改：MZSY233~

刷入即用：不需要改脚本、不需要配接口名、不需要装 Python 或 Termux。
换到别的手机上刷同一个包就能跑。

## 安装

1. Magisk / KernelSU 里「从本地安装」本 zip；
2. 重启一次；
3. 打开热点，等 5 秒。

之后：访客连上热点 → 打开任意 http 网页 → 自动跳到认证页 → 输口令 → 能上网。
关掉热点，放行名单自动清空。

## 在 Root 管理器里打开

模块列表里点本模块，有两种入口：

- **操作**（Action）：打印状态并直接在浏览器打开管理后台（走 `127.0.0.1:8080`，热点没开也能进）；
- **打开**（WebUI）：模块内置的控制面板 —— 服务状态 / 进程与运行时长 / 接口 / 网关 /
  规则是否生效 / 口令（可在线改）/ 已放行设备（可单台或全部下线）/ 日志（门户与模块）/
  重启服务 / 停用启用 / 强制指定接口。

## 管理后台

- 地址：`http://<热点网关>/admin`（网关地址在 `portalctl status` 里能看到）
- 默认口令：访客 `8888` / 管理员 `admin888` —— **装好第一件事就是改掉**
- 可以改：主题色、背景图、Logo、字体文件、字号、文字对齐、卡片位置、全部文案、两个口令
- 访客页：`http://<热点网关>/`

## 常用操作

```sh
sh /data/adb/hotspot-portal/portalctl status    # 状态：进程/接口/规则/口令/已放行/日志
sh /data/adb/hotspot-portal/portalctl stop      # 停用（同时撤规则）
sh /data/adb/hotspot-portal/portalctl start     # 重新启用
sh /data/adb/hotspot-portal/portalctl log       # 看日志
```

## 数据在哪

`/data/adb/hotspot-portal/`

| 文件 | 内容 |
|---|---|
| `config.json` | 文案、配色、排版、图片路径 |
| `secret` / `admin.secret` | 访客口令 / 管理员口令 |
| `assets/` | 背景图、Logo、字体（首装自带默认 bg.jpg / logo.jpg） |
| `run/portal.log` | 门户日志（每个请求一行 REQ） |
| `run/module.log` | 模块启停日志 |
| `iface` | 可选：强制指定热点接口名 |
| `disabled` | 存在即表示已停用 |

升级模块不会覆盖这里的内容。

## 自动识别接口

程序会自己找热点接口：先按默认路由排除上游网卡，再按名字给
`softap*` / `swlan*` / `ap*` / `wlan1..` 打分。找不到就安静等待，不会误抓 Wi-Fi 网卡。

如果某台设备识别不到（极少见），把正确的接口名写进 `iface` 文件再重启服务：

```sh
echo ap0 > /data/adb/hotspot-portal/iface
```

## 卸载

模块卸载会自动结束进程并清理 `CP_FWD` / `CP_ALLOW` / `CP_NAT` 三条链；
`/data/adb/hotspot-portal/` 会保留，重装后口令和图片还在。
