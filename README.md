# 热点门户认证 · hotspot-portal

[简体中文](README.md) · **English** → [README.en.md](README.en.md)

![version](https://img.shields.io/badge/version-2.0.0-blue)
![platform](https://img.shields.io/badge/platform-Android%20aarch64-success)
![module](https://img.shields.io/badge/Magisk%20%2F%20KernelSU-module-orange)
![license](https://img.shields.io/badge/license-MIT-green)

给手机热点加一道「认证页」：访客连上 Wi-Fi 后不能直接上网，先打开浏览器输入口令，
通过后才放行，直到热点关闭。口令、文案、配色、背景图、Logo 都能在管理后台里改。

- **单文件 C 守护进程**（静态链接 arm64，不依赖 Python / Termux / 任何运行库）
- **Magisk / KernelSU 模块**：热点开自动拉起，热点关自动收摊，重启不丢
- **Miuix（HyperOS）风格界面**：访客认证页、管理后台、模块 WebUI 三处统一
- **WebUI 控制面板**：在 Root 管理器里直接看状态、改口令、踢设备、重启 / 停用服务
- **自动识别热点接口**：`ap0` / `swlan0` / `wlan1` / `softap0`… 换手机不用改配置

> 原作者：B站9008深度刷机　·　Fork 二改：**MZSY233~**

---

## 目录

- [工作流程](#工作流程)
- [安装](#安装)
- [使用](#使用)
- [编译](#编译)
- [仓库结构](#仓库结构)
- [它改了哪些网络规则](#它改了哪些网络规则)
- [数据目录](#数据目录)
- [常见问题](#常见问题)
- [已知限制](#已知限制)
- [致谢与许可](#致谢与许可)

---

## 工作流程

```
访客连上热点
  └─ 打开任意 http 网页 / 系统弹出「登录网络」
       └─ 跳到 http://192.168.x.1/     ← 门户认证页
            └─ 输入口令 → 按 MAC 放行这台设备（IPv4 + IPv6）
                 └─ 正常上网，直到热点关闭
```

## 安装

### 方式一：Root 模块（推荐）

1. 从 [Releases](../../releases)（或自行 `make zip`）拿到 `hotspot-portal-2.0.0.zip`；
2. Magisk / KernelSU 里「从本地安装」；
3. 重启一次；
4. 打开热点，等 5 秒。

之后不用再跑任何命令。数据在 `/data/adb/hotspot-portal/`，升级模块不丢。

**模块列表里的两个入口**

| 入口 | 作用 |
|---|---|
| 操作（Action） | 打印状态，`am start` 打开管理后台（走 `127.0.0.1:8080`，热点没开也能进） |
| 打开（WebUI） | 模块内置控制面板：状态 / 口令 / 已放行设备 / 日志 / 重启 / 停用 |

### 方式二：手动启动（root 终端）

```sh
# 1. 打开热点
# 2. 用任意 root 终端执行
su -c "sh /sdcard/Download/hotspot-portal/start.sh"

# 停止
su -c "sh /sdcard/Download/hotspot-portal/stop.sh"

# 看状态：进程 / 规则是否生效 / 已放行设备 / 日志
su -c "sh /sdcard/Download/hotspot-portal/status.sh"
```

> 手动方式和模块方式**不要同时开**：先 `stop.sh` 再装模块。

## 使用

### 访客侧

- 连上热点后打开任意 http 网页，会跳到认证页；
- 输入口令（**支持中文**，如「欢迎光临888」），点连接；
- 通过后显示「已连接」，按 MAC 放行到热点关闭；
- 热点一关，放行名单自动清空。

### 管理后台 `/admin`

- 地址：`http://<热点网关>/admin`（网关地址在 `portalctl status` 里能看到）
- 默认口令：访客 `8888` / 管理员 `admin888` —— **装好第一件事就是改掉**

| 分页 | 能改什么 |
|---|---|
| 外观 | 主题色、背景图、Logo、字体文件、字号、文字对齐、卡片位置、背景压暗程度 |
| 文案 | 主标题、副标题、输入框提示、按钮、成功页标题 / 说明、页脚 |
| 口令 | 访客口令、管理员口令（改完需重新登录） |
| 访客 | 已放行设备（MAC / IP / 时间），单个下线、全部下线 |

### 命令行

```sh
sh /data/adb/hotspot-portal/portalctl status    # 状态总览
sh /data/adb/hotspot-portal/portalctl start     # 启用
sh /data/adb/hotspot-portal/portalctl stop      # 停用（同时撤规则）
sh /data/adb/hotspot-portal/portalctl restart   # 重启
sh /data/adb/hotspot-portal/portalctl log       # 看日志
```

## 编译

需要 `gcc` 或交叉编译器（静态 arm64）：

```sh
# 本机就是 aarch64
gcc -static -O2 -Wall -Wextra -pthread portal.c -o portal

# 在 x86_64 主机上交叉编译
aarch64-linux-gnu-gcc -static -O2 -Wall -Wextra -pthread portal.c -o portal

# 打包成模块 zip
make zip        # 或 CC=aarch64-linux-gnu-gcc make zip
```

`make module` 会把 `portal`、`web/*.html`、`default/*`（`config.json`、口令、`assets/`）铺进 `module/`，
`make zip` 再打包成 `hotspot-portal-2.0.0.zip`。CI 工作流见 `.github/workflows/build.yml`。

## 仓库结构

```
hotspot-portal-src/
├── portal.c                守护进程源码（C，单文件）
├── Makefile                编译 / 铺模块 / 打包
├── web/
│   ├── index.html          访客认证页（Miuix 风格）
│   └── admin.html          管理后台（外观 / 文案 / 口令 / 访客）
├── assets/                 默认资源：bg.jpg、logo.jpg
├── config.json             默认页面配置
├── secret / admin.secret   默认访客口令 / 管理员口令
├── start.sh                手动启动（root）
├── stop.sh                 手动停止（root）
├── status.sh               手动查状态（root）
└── module/                 模块骨架
    ├── module.prop         Magisk / KernelSU 模块信息
    ├── customize.sh        安装脚本
    ├── service.sh          开机常驻，守护 portal 进程
    ├── portalctl.sh        命令行控制 / 自检
    ├── action.sh           Root 管理器里点「操作」时执行
    ├── uninstall.sh        卸载时清进程与规则
    ├── web/                页面（构建时由 web/ 拷入）
    ├── webroot/index.html  模块 WebUI 控制面板
    └── default/            default/config.json、口令、assets/
```

## 它改了哪些网络规则

只动热点接口（下文以 `ap0` 为例），不碰手机自身联网：

| 表 | 规则 | 作用 |
|---|---|---|
| filter/FORWARD | `-i ap0 -j CP_FWD` | 热点来的转发先过门户链 |
| filter/CP_FWD | `ESTABLISHED,RELATED → ACCEPT`；53 端口 → ACCEPT；`-j CP_ALLOW`；`-j REJECT` | 未认证设备除 DNS 外一律拒绝 |
| filter/CP_ALLOW | 每台已认证设备一条 `-m mac --mac-source xx -j ACCEPT` | 放行名单 |
| nat/PREROUTING | `-i ap0 -p tcp --dport 80 -j CP_NAT` | 把 80 端口抓给门户 |
| nat/CP_NAT | 已认证设备 `RETURN`，其余 `REDIRECT --to-ports 8080` | 只拦未认证的 HTTP |
| filter/INPUT | 放行热点接口的 8080、80 | 门户自己能访问 |
| ip6tables | 同样的 `CP_FWD` / `CP_ALLOW` | 堵住 IPv6 绕行 |

`stop.sh`、模块卸载、程序退出（SIGTERM）都会把这些规则拆干净。

## 数据目录

`/data/adb/hotspot-portal/`（升级模块不覆盖）

| 文件 | 内容 |
|---|---|
| `config.json` | 文案、配色、排版、图片路径 |
| `secret` / `admin.secret` | 访客口令 / 管理员口令 |
| `assets/` | 背景图、Logo、字体（首装自带默认 bg.jpg / logo.jpg） |
| `run/portal.log` | 门户日志（每个请求一行 REQ） |
| `run/module.log` | 模块启停日志 |
| `run/pid` | 守护进程 PID |
| `iface` | 可选：强制指定热点接口名 |
| `disabled` | 存在即表示已停用 |

## 常见问题

**打开网页能直接上网，没跳认证页？**
跑一次 `portalctl status`，「转发拦截 / 80 重定向」两项应为「已生效」。
确认热点已开启后再看；热点重启过也没关系，守护进程每 20 秒抽查一次规则会自己补回去。

**输入口令没反应 / 提示「读取不到设备地址」？**
客户端刚连上时 ARP 表可能还没建立，重试一两次即可；仍不行看 `run/portal.log`。

**跳转不生效？**
先看 `portalctl status`，再访问 `http://<网关>/api/admin/debug`（需登录，返回路由表、
每条 iptables 规则的包计数器、ARP 表）。`CP_FWD` 计数在涨而 `CP_NAT` 为 0 → 重定向没命中；
两边都 0 → 流量没进 netfilter。日志里每个请求都有一行 `REQ <IP> <方法> <路径> host=<域名>`。

**想换端口或接口？**

```sh
su -c "PORTAL_PORT=8080 PORTAL_IFACE=ap0 sh /sdcard/Download/hotspot-portal/start.sh"
```

**接口识别不到（极少见）？**

```sh
echo ap0 > /data/adb/hotspot-portal/iface    # 写死接口名，重启服务生效
```

**卸载**：卸载模块会自动结束进程并清理 `CP_FWD` / `CP_ALLOW` / `CP_NAT` 三条链，
`/data/adb/hotspot-portal/` 保留。手动方式先 `stop.sh` 再删目录。

## 已知限制

- 只拦 HTTP（80）。未认证时 HTTPS 直接不通、不跳转 —— 没有证书前提下这是唯一安全的做法；
  系统自带的「登录网络」提示用的是 HTTP，能正常弹。
- 认证状态按 MAC 记录（双栈）；客户端换 IP / 换 MAC 需要重新认证。
- 放行名单在热点关闭时清空（设计意图）。
- 访客设备开启「随机 MAC」时每次连接都要重新认证，可让对方关掉「私有地址」。
- 8080 被占用会自动顺延到 9080、10080…，日志会写明实际端口，重定向跟着改。
- 字体文件服务端上限 16 MB（`send_file` 的 `st_size` 判断）；管理后台上传限制是 20 MB，
  超过 16 MB 的字体能传上去但读不到，浏览器会回退到系统字体。

## 致谢与许可

- 原始项目作者：**B站9008深度刷机**。本仓库为其 fork 二改版（UI、WebUI、控制逻辑、版本）。
- Fork 二改：**MZSY233~**。改动列表见 [CHANGELOG.md](CHANGELOG.md)。
- 界面设计参考 [compose-miuix-ui/miuix](https://github.com/compose-miuix-ui/miuix) 的 Miuix 设计 token（HyperOS 风格）。
- 本项目以 **MIT License** 发布，全文见 [LICENSE](LICENSE)。
