# hotspot-portal · Captive Portal for Android Hotspot

![version](https://img.shields.io/badge/version-2.0.0-blue)
![platform](https://img.shields.io/badge/platform-Android%20aarch64-success)
![module](https://img.shields.io/badge/Magisk%20%2F%20KernelSU-module-orange)
![license](https://img.shields.io/badge/license-MIT-green)

**English** · [简体中文](README.md)

Put a login page in front of your Android hotspot: guests who join the Wi-Fi cannot get
online until they open a browser and enter the passphrase. Once accepted, that device is
allowed through until the hotspot is turned off. Passphrase, copy, colours, background
image and logo are all editable from the admin page.

- **Single-file C daemon** — statically linked arm64, no Python / Termux / runtime deps
- **Magisk / KernelSU module** — starts when the hotspot comes up, tears down when it goes away, survives reboots
- **Miuix (HyperOS) style UI** — guest page, admin page and module WebUI share one design system
- **WebUI control panel** — status, passphrase editing, kick devices, restart / disable, right inside the root manager
- **Automatic hotspot interface detection** — `ap0` / `swlan0` / `wlan1` / `softap0`…, no per-device config

> Original author: **B站9008深度刷机** · Fork rework: **MZSY233~**

---

## Table of contents

- [How it works](#how-it-works)
- [Install](#install)
- [Usage](#usage)
- [Build](#build)
- [Repository layout](#repository-layout)
- [Network rules it installs](#network-rules-it-installs)
- [Data directory](#data-directory)
- [Troubleshooting](#troubleshooting)
- [Known limitations](#known-limitations)
- [Credits and license](#credits-and-license)

---

## How it works

```
Guest joins the hotspot
  └─ opens any http site / OS shows "Sign in to network"
       └─ redirected to http://192.168.x.1/     ← portal page
            └─ enters passphrase → device allowed by MAC (IPv4 + IPv6)
                 └─ full internet access until the hotspot is turned off
```

## Install

### Option 1: Root module (recommended)

1. Grab `hotspot-portal-2.0.0.zip` from [Releases](../../releases) (or build it with `make zip`);
2. Magisk / KernelSU → *Install from storage*;
3. Reboot once;
4. Turn the hotspot on and wait ~5 seconds.

Nothing else to run afterwards. All data lives in `/data/adb/hotspot-portal/`, so a module
upgrade keeps your settings.

**Two entry points in the module list**

| Entry | What it does |
|---|---|
| Action | Prints status and opens the admin page via `am start` (`127.0.0.1:8080`, works even with the hotspot off) |
| WebUI | Built-in control panel: status / passphrases / allowed devices / logs / restart / disable |

### Option 2: Manual start (root shell)

```sh
# 1. Turn the hotspot on
# 2. In any root terminal
su -c "sh /sdcard/Download/hotspot-portal/start.sh"

# Stop
su -c "sh /sdcard/Download/hotspot-portal/stop.sh"

# Status: process / whether the rules are active / allowed devices / log
su -c "sh /sdcard/Download/hotspot-portal/status.sh"
```

> Do **not** run the manual scripts and the module at the same time — run `stop.sh` before
> installing the module.

## Usage

### Guest side

- After joining the hotspot, any http request lands on the portal page;
- Enter the passphrase (**Chinese is supported**, e.g. `欢迎光临888`) and tap connect;
- On success the page shows "connected" and the device is allowed by MAC until the hotspot goes off;
- Turning the hotspot off clears the allow list.

### Admin page `/admin`

- Address: `http://<hotspot gateway>/admin` (the gateway is shown by `portalctl status`)
- Default passphrases: guest `8888` / admin `admin888` — **change both right after installing**

| Tab | What you can change |
|---|---|
| Appearance | Theme colour, background image, logo, font file, font size, text alignment, card position, background dimming |
| Copy | Title, subtitle, input placeholder, button label, success title / text, footer |
| Passphrases | Guest passphrase, admin passphrase (re-login required) |
| Clients | Allowed devices (MAC / IP / time), kick one, kick all |

### Command line

```sh
sh /data/adb/hotspot-portal/portalctl status    # overview
sh /data/adb/hotspot-portal/portalctl start     # enable
sh /data/adb/hotspot-portal/portalctl stop      # disable (removes the rules too)
sh /data/adb/hotspot-portal/portalctl restart   # restart
sh /data/adb/hotspot-portal/portalctl log       # tail the log
```

## Build

Requires `gcc` or a cross compiler (static arm64):

```sh
# On an aarch64 machine
gcc -static -O2 -Wall -Wextra -pthread portal.c -o portal

# Cross compile on x86_64
aarch64-linux-gnu-gcc -static -O2 -Wall -Wextra -pthread portal.c -o portal

# Package the module zip
make zip        # or: CC=aarch64-linux-gnu-gcc make zip
```

`make module` copies `portal`, `web/*.html` and `default/*` (`config.json`, passphrases,
`assets/`) into `module/`; `make zip` then produces `hotspot-portal-2.0.0.zip`.
CI lives in `.github/workflows/build.yml`.

## Repository layout

```
hotspot-portal-src/
├── portal.c                Daemon source (C, single file)
├── Makefile                Build / stage module / zip
├── web/
│   ├── index.html          Guest portal page (Miuix style)
│   └── admin.html          Admin page (appearance / copy / passphrases / clients)
├── assets/                 Default assets: bg.jpg, logo.jpg
├── config.json             Default page configuration
├── secret / admin.secret   Default guest / admin passphrases
├── start.sh                Manual start (root)
├── stop.sh                 Manual stop (root)
├── status.sh               Manual status (root)
└── module/                 Module skeleton
    ├── module.prop         Magisk / KernelSU metadata
    ├── customize.sh        Installer script
    ├── service.sh          Boot-time watchdog for the portal process
    ├── portalctl.sh        CLI control / self-check
    ├── action.sh           Runs when "Action" is tapped in the root manager
    ├── uninstall.sh        Cleans up process and rules on uninstall
    ├── web/                Pages (copied from web/ at build time)
    ├── webroot/index.html  Module WebUI control panel
    └── default/            default/config.json, passphrases, assets/
```

## Network rules it installs

Only the hotspot interface is touched (shown here as `ap0`); the phone's own connectivity
is never modified.

| Table | Rule | Purpose |
|---|---|---|
| filter/FORWARD | `-i ap0 -j CP_FWD` | Forwarded hotspot traffic enters the portal chain first |
| filter/CP_FWD | `ESTABLISHED,RELATED → ACCEPT`; port 53 → ACCEPT; `-j CP_ALLOW`; `-j REJECT` | Unauthenticated devices get nothing but DNS |
| filter/CP_ALLOW | One `-m mac --mac-source xx -j ACCEPT` per authenticated device | Allow list |
| nat/PREROUTING | `-i ap0 -p tcp --dport 80 -j CP_NAT` | Capture port 80 for the portal |
| nat/CP_NAT | Allowed devices `RETURN`, everything else `REDIRECT --to-ports 8080` | Only unauthenticated HTTP is intercepted |
| filter/INPUT | Allow 8080 and 80 on the hotspot interface | The portal itself stays reachable |
| ip6tables | Same `CP_FWD` / `CP_ALLOW` | Blocks IPv6 bypass |

`stop.sh`, module uninstall and process exit (SIGTERM) remove all of these rules.

## Data directory

`/data/adb/hotspot-portal/` (never overwritten by module upgrades)

| File | Content |
|---|---|
| `config.json` | Copy, colours, layout, asset paths |
| `secret` / `admin.secret` | Guest / admin passphrase |
| `assets/` | Background image, logo, font (ships with default bg.jpg / logo.jpg) |
| `run/portal.log` | Portal log (one `REQ` line per request) |
| `run/module.log` | Module start/stop log |
| `run/pid` | Daemon PID |
| `iface` | Optional: force a specific hotspot interface name |
| `disabled` | Present means the module is disabled |

## Troubleshooting

**Guests get internet directly, no portal page?**
Run `portalctl status` — both "forward blocking" and "port 80 redirect" should read active.
Make sure the hotspot is already up; if the hotspot was restarted the watchdog re-adds the
rules within ~20 seconds.

**Nothing happens after entering the passphrase / "cannot read device address"?**
The ARP entry may not exist yet right after a client joins; retry once or twice. Otherwise
check `run/portal.log`.

**Redirect does not work?**
Check `portalctl status`, then open `http://<gateway>/api/admin/debug` (login required; it
returns the routing table, iptables packet counters for every rule, and the ARP table).
`CP_FWD` counters rising while `CP_NAT` stays at 0 means the redirect is not matching; both
at 0 means traffic never reaches netfilter. Every request also logs a line
`REQ <IP> <method> <path> host=<domain>`.

**Want a different port or interface?**

```sh
su -c "PORTAL_PORT=8080 PORTAL_IFACE=ap0 sh /sdcard/Download/hotspot-portal/start.sh"
```

**Interface not detected (rare)?**

```sh
echo ap0 > /data/adb/hotspot-portal/iface    # pin the interface name, restart the service
```

**Uninstall**: uninstalling the module stops the process and removes `CP_FWD` / `CP_ALLOW` /
`CP_NAT`; `/data/adb/hotspot-portal/` is kept. For manual installs run `stop.sh` first, then
delete the folder.

## Known limitations

- HTTP (port 80) only. HTTPS fails silently for unauthenticated devices instead of
  redirecting — the only safe option without a certificate. The OS "sign in to network"
  probe uses HTTP and still pops up.
- Authentication is tracked by MAC (dual stack); changing IP or MAC requires re-auth.
- The allow list is cleared when the hotspot is turned off (by design).
- Devices with "randomised MAC" (private Wi-Fi address) must re-authenticate on every join.
- If 8080 is taken the daemon falls back to 9080, 10080…; the log records the real port and
  the redirect follows it.
- Font files are capped at 16 MB by `send_file` (the admin page allows 20 MB uploads, so a
  larger font uploads fine but is served as 404 and the browser falls back to the system font).

## Credits and license

- Original project: **B站9008深度刷机**. This repository is a fork (UI, WebUI, control
  logic, versioning).
- Fork rework: **MZSY233~**. See [CHANGELOG.md](CHANGELOG.md) for the change list.
- UI design follows the Miuix design tokens from
  [compose-miuix-ui/miuix](https://github.com/compose-miuix-ui/miuix) (HyperOS style).
- Released under the **MIT License** — see [LICENSE](LICENSE).
