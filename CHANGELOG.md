# 更新日志

格式参考 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，
版本号遵循 [语义化版本](https://semver.org/lang/zh-CN/)。

## [2.0.0] - 2026-12-31 · Fork 二改（MZSY233~）

### 新增

- **WebUI 控制面板**（`module/webroot/index.html`）：状态总览（服务 / 进程 PID 与运行时长 /
  接口 / 网关 / 转发拦截 / 80 重定向 / 端口 / 已放行数 / 程序版本）、已放行设备列表与单台下线、
  全部下线、访客与管理员口令在线修改、强制热点接口、日志查看（门户 / 模块、只看关键 / 显示全部）、
  打开管理后台与访客页、重启服务、停用 / 启用。
- **界面全部改为 Miuix（HyperOS）风格**：访客认证页、管理后台、WebUI 三处统一 token
  （`#3482FF` / `#F7F7F7` / 16px 圆角 / 分页滑轨 / 分段控件），支持亮暗色自动切换。
- **默认 Logo**：`assets/logo.jpg` 随模块发布，首装即带。
- 服务启动后自动刷新一次页面状态；重启 / 启用后轮询等待新 PID 再刷新。

### 变更

- 版本号 `1.2.1` → `2.0.0`（`versionCode` 4 → 20），包名 `hotspot-portal-2.0.0.zip`。
- 界面文案：`守护进程在跑` → `守护进程正在运行`；WebUI 底部地址区改成两行。
- 危险操作全部改为两段式确认（停用、全部下线、单台下线、重启服务），4 秒无操作自动复位。
- 接口识别增加兜底：规则被撤时按 `ap0/swlan0/wlan1/softap0/ap1` 反查，避免误报「热点未开启」。
- iptables 自检等待从 `-w 5` 改为 `-w 2`，减少执行桥同步调用阻塞。

### 修复

- **KernelSU WebUI 执行桥调用方式**：KernelSU 的 `window.ksu.exec` 是 `@JavascriptInterface`，
  只接受全局函数名的回调字符串（`exec(cmd)` / `exec(cmd, cbName)` / `exec(cmd, opts, cbName)`），
  不接受函数对象。现改为启动时探测 `cb3 / cb2 / sync / promise` 四种签名并复用结果，
  单次调用带超时，失败时明确提示而不是一直「读取中」。
- 「重启服务」在 `disabled` 存在时不会把服务拉起来（只 kill 不解除停用）；现改为
  清除 `disabled` + 结束旧进程 + 轮询等待新进程，超时给出提示。
- 管理后台分页指示块改用选中项的像素位置定位，修复隐藏分页下的反复空转。
- 访客表格由 `innerHTML` 拼接改为 DOM 节点构建；错误提示行与下一个元素的间距修正。
- 修改访客口令不再误触发管理后台登出（只有改管理员口令才登出）。

### 移除

- 移除默认字体配置（`font.ttf` 17.2 MB 超过服务端 16 MB 发送上限，默认加载不到）。

## [1.2.1] - 原作者版本

最初版本：iptables 拦截 + 80 重定向 + 按 MAC 双栈放行，
Magisk / KernelSU 模块（`service.sh` / `portalctl.sh` / `action.sh` / `uninstall.sh`），
访客认证页与管理后台（外观 / 文案 / 口令 / 访客）。
