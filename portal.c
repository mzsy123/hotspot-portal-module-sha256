/*
 * hotspot-portal —— Android 热点门户认证守护进程（静态 arm64，root 运行）
 *
 *   原作者：B站9008深度刷机
 *   Fork 二改：MZSY233~
 *
 *   - ap0 上把访客 80 端口重定向到本机门户（仅未认证设备）
 *   - 门户页面输入口令（支持中文）后，按 MAC 放行，直到热点关闭
 *   - 管理接口：改访客/管理员口令、改文案配色、换背景图、看在线设备、踢下线
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VERSION_STR "1.1.0"
#define MAX_CLIENTS 512
#define MAX_UPLOAD (24 * 1024 * 1024)
#define MAX_HDR (48 * 1024)
#define MAX_CONN 64

static char g_dir[512];
static char g_iface[32] = "ap0";
static char g_gw[32];
static int g_port = 8080;
static int g_nofw = 0;
static int g_iface_auto = 0;
static char g_port_s[12];
static char g_subnet[64];
static volatile sig_atomic_t g_stop = 0;
static int g_dryrun = 0;

struct client {
    char mac[20];
    char ip[20];
    long since;
};
static struct client g_clients[MAX_CLIENTS];
static int g_nclients = 0;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static char g_admin_tok[64];
static long g_admin_exp = 0;

static int g_conns = 0;
static pthread_mutex_t g_connlock = PTHREAD_MUTEX_INITIALIZER;

/* ------------------------------------------------------------------ 小工具 */

static void logmsg(const char *fmt, ...)
{
    char ts[32];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(ts, sizeof ts, "%m-%d %H:%M:%S", &tm);
    fprintf(stderr, "[%s] ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

static void jpath(char *out, size_t n, const char *rel)
{
    snprintf(out, n, "%.200s/%.300s", g_dir, rel);
}

static long now_s(void) { return (long)time(NULL); }

static int read_file(const char *path, char *buf, size_t cap)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t total = 0;
    for (;;) {
        ssize_t r = read(fd, buf + total, cap - 1 - (size_t)total);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        total += r;
        if ((size_t)total >= cap - 1) break;
    }
    close(fd);
    buf[total] = 0;
    return (int)total;
}

static int write_file(const char *path, const char *buf, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, buf + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        off += (size_t)w;
    }
    close(fd);
    return 0;
}

static char *trim(char *s)
{
    if (!s) return s;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
    return s;
}

static void mkdir_p(const char *p)
{
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", p);
    for (char *q = tmp + 1; *q; q++) {
        if (*q == '/') {
            *q = 0;
            mkdir(tmp, 0755);
            *q = '/';
        }
    }
    mkdir(tmp, 0755);
}

static const char *mime_of(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcmp(dot, ".html")) return "text/html; charset=utf-8";
    if (!strcmp(dot, ".css")) return "text/css; charset=utf-8";
    if (!strcmp(dot, ".js")) return "application/javascript; charset=utf-8";
    if (!strcmp(dot, ".json")) return "application/json; charset=utf-8";
    if (!strcmp(dot, ".png")) return "image/png";
    if (!strcmp(dot, ".jpg") || !strcmp(dot, ".jpeg")) return "image/jpeg";
    if (!strcmp(dot, ".webp")) return "image/webp";
    if (!strcmp(dot, ".gif")) return "image/gif";
    if (!strcmp(dot, ".svg")) return "image/svg+xml";
    if (!strcmp(dot, ".ico")) return "image/x-icon";
    if (!strcmp(dot, ".txt")) return "text/plain; charset=utf-8";
    if (!strcmp(dot, ".ttf")) return "font/ttf";
    if (!strcmp(dot, ".otf")) return "font/otf";
    if (!strcmp(dot, ".woff")) return "font/woff";
    if (!strcmp(dot, ".woff2")) return "font/woff2";
    return "application/octet-stream";
}

static void gen_token(char *out, size_t n)
{
    unsigned char b[24];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0 || read(fd, b, sizeof b) != (ssize_t)sizeof b)
        for (size_t i = 0; i < sizeof b; i++) b[i] = (unsigned char)(rand() ^ (now_s() + (long)i));
    if (fd >= 0) close(fd);
    if (n < sizeof b * 2 + 1) { out[0] = 0; return; }
    for (size_t i = 0; i < sizeof b; i++) sprintf(out + i * 2, "%02x", b[i]);
}

/* --------------------------------------------------------------- 命令执行 */

static const char *g_iptbins[] = {
    "/system/bin/iptables", "/system/bin/iptables-legacy", "/system/xbin/iptables",
    "/vendor/bin/iptables", "/sbin/iptables", NULL};
static const char *g_iptbins6[] = {
    "/system/bin/ip6tables", "/system/bin/ip6tables-legacy", "/system/xbin/ip6tables",
    "/vendor/bin/ip6tables", NULL};
static int g_v6 = 0;

static int have_ip6tables(void)
{
    static int cached = -1;
    if (cached < 0) cached = access(g_iptbins6[0], X_OK) == 0 ? 1 : 0;
    return cached;
}

static int run_capture(char *const argv[], char *out, size_t cap);

/* check=1 表示参数里已带 -C，只判断规则是否存在（返回 1/0） */
static int build_ipt_argv(char **argv, const char *bin, int with_w, const char **a)
{
    int n = 0;
    argv[n++] = (char *)bin;
    if (with_w) {
        argv[n++] = (char *)"-w";
        argv[n++] = (char *)"5";
    }
    for (int i = 0; a[i] && n < 46; i++) argv[n++] = (char *)a[i];
    argv[n] = NULL;
    return n;
}

static int iptv(int check, const char **a)
{
    char *argv[48];
    const char **bins = g_v6 ? g_iptbins6 : g_iptbins;
    if (g_nofw) return check ? 1 : 0;
    if (g_v6 && !have_ip6tables()) return check ? 1 : 0;

    if (g_dryrun) {
        build_ipt_argv(argv, bins[0], 1, a);
        fprintf(stderr, "[规则]");
        for (int i = 1; argv[i]; i++) fprintf(stderr, " %s", argv[i]);
        fputc('\n', stderr);
        return 0;
    }

    for (int b = 0; bins[b]; b++) {
        for (int with_w = 1; with_w >= 0; with_w--) {
            char out[512];
            out[0] = 0;
            build_ipt_argv(argv, bins[b], with_w, a);
            int rc = run_capture(argv, out, sizeof out);
            if (rc == 127) break;             /* 这个路径没有该程序，换下一个 */
            if (rc >= 2 && with_w) continue;  /* 可能不支持 -w，去掉再试一次 */
            if (check) {
                if (rc > 1) logmsg("iptables -C 出错(rc=%d): %s", rc, trim(out));
                return rc == 0;
            }
            if (rc != 0) {
                if (a[0] && !strcmp(a[0], "-N")) return rc; /* 链已存在属正常 */
                logmsg("iptables 失败(rc=%d): %s | %s %s", rc, trim(out),
                       a[0] ? a[0] : "", a[1] ? a[1] : "");
            }
            return rc;
        }
    }
    static int warned = 0;
    if (!warned++) logmsg("找不到可用的 iptables，防火墙未生效");
    return check ? 0 : -1;
}

#define A(...) (const char *[]){__VA_ARGS__, NULL}

static void ensure_rule(const char **chk, const char **add)
{
    if (iptv(1, chk)) return;
    iptv(0, add);
}

/* ----------------------------------------------------------------- 防火墙 */

static void fw_setup_fam(void)
{
    if (g_nofw) return;
    if (g_v6 && !have_ip6tables()) return;
    iptv(0, A("-N", "CP_FWD"));
    iptv(0, A("-N", "CP_ALLOW"));

    ensure_rule(A("-C", "CP_FWD", "-m", "conntrack", "--ctstate", "RELATED,ESTABLISHED", "-j", "ACCEPT"),
                A("-A", "CP_FWD", "-m", "conntrack", "--ctstate", "RELATED,ESTABLISHED", "-j", "ACCEPT"));
    ensure_rule(A("-C", "CP_FWD", "-p", "udp", "--dport", "53", "-j", "ACCEPT"),
                A("-A", "CP_FWD", "-p", "udp", "--dport", "53", "-j", "ACCEPT"));
    ensure_rule(A("-C", "CP_FWD", "-p", "tcp", "--dport", "53", "-j", "ACCEPT"),
                A("-A", "CP_FWD", "-p", "tcp", "--dport", "53", "-j", "ACCEPT"));
    ensure_rule(A("-C", "CP_FWD", "-j", "CP_ALLOW"),
                A("-A", "CP_FWD", "-j", "CP_ALLOW"));
    ensure_rule(A("-C", "CP_FWD", "-j", "REJECT"),
                A("-A", "CP_FWD", "-j", "REJECT"));

    ensure_rule(A("-C", "FORWARD", "-i", g_iface, "-j", "CP_FWD"),
                A("-I", "FORWARD", "1", "-i", g_iface, "-j", "CP_FWD"));
    if (!g_v6 && g_subnet[0])
        ensure_rule(A("-C", "FORWARD", "-s", g_subnet, "-j", "CP_FWD"),
                    A("-I", "FORWARD", "1", "-s", g_subnet, "-j", "CP_FWD"));

    if (g_v6) return; /* IPv6 不做 80 重定向，直接阻断未认证转发 */

    iptv(0, A("-t", "nat", "-N", "CP_NAT"));
    ensure_rule(A("-t", "nat", "-C", "CP_NAT", "-p", "tcp", "-j", "REDIRECT", "--to-ports", g_port_s),
                A("-t", "nat", "-A", "CP_NAT", "-p", "tcp", "-j", "REDIRECT", "--to-ports", g_port_s));
    ensure_rule(A("-t", "nat", "-C", "PREROUTING", "-i", g_iface, "-p", "tcp", "--dport", "80", "-j", "CP_NAT"),
                A("-t", "nat", "-I", "PREROUTING", "1", "-i", g_iface, "-p", "tcp", "--dport", "80", "-j", "CP_NAT"));
    if (g_subnet[0])
        ensure_rule(A("-t", "nat", "-C", "PREROUTING", "-s", g_subnet, "-p", "tcp", "--dport", "80", "-j", "CP_NAT"),
                    A("-t", "nat", "-I", "PREROUTING", "1", "-s", g_subnet, "-p", "tcp", "--dport", "80", "-j", "CP_NAT"));

    /* 自检：重定向真的进内核了吗？没进就直接报出来，别让门户“看起来在跑” */
    if (!iptv(1, A("-t", "nat", "-C", "CP_NAT", "-p", "tcp", "-j", "REDIRECT", "--to-ports", g_port_s)))
        logmsg("✗ 警告：80 端口重定向规则未能生效，访客不会自动跳转到认证页");
    ensure_rule(A("-C", "INPUT", "-i", g_iface, "-p", "tcp", "--dport", g_port_s, "-j", "ACCEPT"),
                A("-I", "INPUT", "1", "-i", g_iface, "-p", "tcp", "--dport", g_port_s, "-j", "ACCEPT"));
    ensure_rule(A("-C", "INPUT", "-i", g_iface, "-p", "tcp", "--dport", "80", "-j", "ACCEPT"),
                A("-I", "INPUT", "1", "-i", g_iface, "-p", "tcp", "--dport", "80", "-j", "ACCEPT"));
}

static void fw_reset(void)
{
    /* 每次启动先清空自己名下的链，避免上一次异常退出留下脏规则 */
    if (g_nofw) return;
    g_v6 = 0;
    iptv(0, A("-F", "CP_FWD"));
    iptv(0, A("-F", "CP_ALLOW"));
    iptv(0, A("-t", "nat", "-F", "CP_NAT"));
    g_v6 = 1;
    iptv(0, A("-F", "CP_FWD"));
    iptv(0, A("-F", "CP_ALLOW"));
    g_v6 = 0;
}

static void fw_setup(void)
{
    g_v6 = 0;
    fw_setup_fam();
    g_v6 = 1;
    fw_setup_fam();
    g_v6 = 0;
}

static void fw_teardown_fam(void)
{
    if (g_nofw) return;
    if (g_v6 && !have_ip6tables()) return;
    for (int i = 0; i < 8; i++) {
        if (!iptv(1, A("-C", "FORWARD", "-i", g_iface, "-j", "CP_FWD"))) break;
        iptv(0, A("-D", "FORWARD", "-i", g_iface, "-j", "CP_FWD"));
    }
    if (!g_v6) {
        for (int i = 0; i < 8; i++) {
            if (!iptv(1, A("-C", "INPUT", "-i", g_iface, "-p", "tcp", "--dport", g_port_s, "-j", "ACCEPT"))) break;
            iptv(0, A("-D", "INPUT", "-i", g_iface, "-p", "tcp", "--dport", g_port_s, "-j", "ACCEPT"));
        }
        for (int i = 0; i < 8; i++) {
            if (!iptv(1, A("-C", "INPUT", "-i", g_iface, "-p", "tcp", "--dport", "80", "-j", "ACCEPT"))) break;
            iptv(0, A("-D", "INPUT", "-i", g_iface, "-p", "tcp", "--dport", "80", "-j", "ACCEPT"));
        }
        for (int i = 0; i < 8; i++) {
            if (!iptv(1, A("-t", "nat", "-C", "PREROUTING", "-i", g_iface, "-p", "tcp", "--dport", "80", "-j", "CP_NAT"))) break;
            iptv(0, A("-t", "nat", "-D", "PREROUTING", "-i", g_iface, "-p", "tcp", "--dport", "80", "-j", "CP_NAT"));
        }
    }
    iptv(0, A("-F", "CP_FWD"));
    iptv(0, A("-F", "CP_ALLOW"));
    iptv(0, A("-X", "CP_FWD"));
    iptv(0, A("-X", "CP_ALLOW"));
    if (!g_v6) {
        iptv(0, A("-t", "nat", "-F", "CP_NAT"));
        iptv(0, A("-t", "nat", "-X", "CP_NAT"));
    }
}

static void fw_teardown(void)
{
    g_v6 = 0;
    fw_teardown_fam();
    g_v6 = 1;
    fw_teardown_fam();
    g_v6 = 0;
    logmsg("防火墙规则已清除");
}

static void fw_grant_fam(const char *mac)
{
    if (g_nofw) return;
    if (g_v6 && !have_ip6tables()) return;
    if (!iptv(1, A("-C", "CP_ALLOW", "-m", "mac", "--mac-source", mac, "-j", "ACCEPT")))
        iptv(0, A("-A", "CP_ALLOW", "-m", "mac", "--mac-source", mac, "-j", "ACCEPT"));
    if (!g_v6 &&
        !iptv(1, A("-t", "nat", "-C", "CP_NAT", "-m", "mac", "--mac-source", mac, "-j", "RETURN")))
        iptv(0, A("-t", "nat", "-I", "CP_NAT", "1", "-m", "mac", "--mac-source", mac, "-j", "RETURN"));
}

static void fw_grant(const char *mac)
{
    g_v6 = 0;
    fw_grant_fam(mac);
    g_v6 = 1;
    fw_grant_fam(mac);
    g_v6 = 0;
    logmsg("放行 MAC %s", mac);
}

static void fw_revoke_fam(const char *mac)
{
    if (g_nofw) return;
    if (g_v6 && !have_ip6tables()) return;
    for (int i = 0; i < 8; i++) {
        if (!iptv(1, A("-C", "CP_ALLOW", "-m", "mac", "--mac-source", mac, "-j", "ACCEPT"))) break;
        iptv(0, A("-D", "CP_ALLOW", "-m", "mac", "--mac-source", mac, "-j", "ACCEPT"));
    }
    if (!g_v6) {
        for (int i = 0; i < 8; i++) {
            if (!iptv(1, A("-t", "nat", "-C", "CP_NAT", "-m", "mac", "--mac-source", mac, "-j", "RETURN"))) break;
            iptv(0, A("-t", "nat", "-D", "CP_NAT", "-m", "mac", "--mac-source", mac, "-j", "RETURN"));
        }
    }
}

static void fw_revoke(const char *mac)
{
    g_v6 = 0;
    fw_revoke_fam(mac);
    g_v6 = 1;
    fw_revoke_fam(mac);
    g_v6 = 0;
    logmsg("收回 MAC %s", mac);
}

/* ------------------------------------------------------------- 客户机状态 */

static int client_index(const char *mac)
{
    for (int i = 0; i < g_nclients; i++)
        if (!strcasecmp(g_clients[i].mac, mac)) return i;
    return -1;
}

static void state_save(void)
{
    char buf[32 * 1024];
    int n = 0;
    for (int i = 0; i < g_nclients && n < (int)sizeof buf - 64; i++)
        n += snprintf(buf + n, sizeof buf - (size_t)n, "%s\t%s\t%ld\n",
                      g_clients[i].mac, g_clients[i].ip, g_clients[i].since);
    char p[600];
    jpath(p, sizeof p, "run/clients.tsv");
    write_file(p, buf, (size_t)n);
}

static void state_load(void)
{
    char p[600], buf[32 * 1024];
    jpath(p, sizeof p, "run/clients.tsv");
    if (read_file(p, buf, sizeof buf) <= 0) return;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line && g_nclients < MAX_CLIENTS;
         line = strtok_r(NULL, "\n", &save)) {
        char mac[20] = "", ip[20] = "";
        long since = 0;
        if (sscanf(line, "%19s\t%19s\t%ld", mac, ip, &since) >= 2) {
            snprintf(g_clients[g_nclients].mac, sizeof g_clients[0].mac, "%s", mac);
            snprintf(g_clients[g_nclients].ip, sizeof g_clients[0].ip, "%s", ip);
            g_clients[g_nclients].since = since;
            g_nclients++;
            fw_grant(mac);
        }
    }
}

static void clients_clear(const char *why)
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nclients; i++) fw_revoke(g_clients[i].mac);
    g_nclients = 0;
    state_save();
    pthread_mutex_unlock(&g_lock);
    logmsg("清空所有已放行设备（%s）", why);
}

/* ------------------------------------------------------------ 失败限速 */

struct failrec { char ip[20]; int count; long until; };
static struct failrec g_fails[32];
static pthread_mutex_t g_faillock = PTHREAD_MUTEX_INITIALIZER;

static int fail_blocked(const char *ip)
{
    int blocked = 0;
    pthread_mutex_lock(&g_faillock);
    for (int i = 0; i < 32; i++)
        if (g_fails[i].ip[0] && !strcmp(g_fails[i].ip, ip) && g_fails[i].until > now_s())
            blocked = 1;
    pthread_mutex_unlock(&g_faillock);
    return blocked;
}

static void fail_add(const char *ip)
{
    pthread_mutex_lock(&g_faillock);
    int slot = -1;
    for (int i = 0; i < 32; i++) {
        if (g_fails[i].ip[0] && !strcmp(g_fails[i].ip, ip)) { slot = i; break; }
        if (!g_fails[i].ip[0] && slot < 0) slot = i;
    }
    if (slot < 0) slot = 0;
    if (strcmp(g_fails[slot].ip, ip)) {
        snprintf(g_fails[slot].ip, sizeof g_fails[slot].ip, "%.19s", ip);
        g_fails[slot].count = 0;
        g_fails[slot].until = 0;
    }
    if (++g_fails[slot].count >= 8) {
        g_fails[slot].until = now_s() + 60;
        g_fails[slot].count = 0;
        logmsg("口令错误过多，暂停 %s 60 秒", ip);
    }
    pthread_mutex_unlock(&g_faillock);
}

static void fail_reset(const char *ip)
{
    pthread_mutex_lock(&g_faillock);
    for (int i = 0; i < 32; i++)
        if (g_fails[i].ip[0] && !strcmp(g_fails[i].ip, ip)) {
            g_fails[i].count = 0;
            g_fails[i].until = 0;
        }
    pthread_mutex_unlock(&g_faillock);
}

/* ---------------------------------------------------------------- ARP */

static int arp_lookup(const char *ip, char *mac, size_t n)
{
    char buf[16 * 1024];
    if (read_file("/proc/net/arp", buf, sizeof buf) <= 0) return 0;
    char *save = NULL;
    strtok_r(buf, "\n", &save);
    for (char *line = strtok_r(NULL, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char a_ip[64], a_hw[64], a_mask[64], a_dev[64];
        unsigned type = 0, flags = 0;
        if (sscanf(line, "%63s 0x%x 0x%x %63s %63s %63s", a_ip, &type, &flags, a_hw, a_mask, a_dev) == 6) {
            if (!strcmp(a_ip, ip) && flags && strcasecmp(a_hw, "00:00:00:00:00:00")) {
                snprintf(mac, n, "%.19s", a_hw);
                return 1;
            }
        }
    }
    return 0;
}

static int arp_lookup_wait(const char *ip, char *mac, size_t n)
{
    for (int i = 0; i < 6; i++) {
        if (arp_lookup(ip, mac, n)) return 1;
        usleep(150 * 1000);
    }
    return 0;
}

/* ------------------------------------------------------------ 接口地址 */

static int iface_ip(const char *ifname, char *out, size_t n)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%.15s", ifname);
    int ok = 0;
    if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
        snprintf(out, n, "%s", inet_ntoa(sin->sin_addr));
        ok = 1;
    }
    close(fd);
    return ok;
}

static int ipv4_private(uint32_t ip)
{
    /* ip 为主机字节序 */
    uint32_t a = (ip >> 24) & 0xff, b = (ip >> 16) & 0xff;
    if (a == 10) return 1;
    if (a == 192 && b == 168) return 1;
    if (a == 172 && b >= 16 && b <= 31) return 1;
    return 0;
}

/* 默认路由所在接口（上游），热点接口要排除它 */
static void default_iface(char *out, size_t n)
{
    char buf[8192];
    out[0] = 0;
    if (read_file("/proc/net/route", buf, sizeof buf) <= 0) return;
    char *save = NULL;
    strtok_r(buf, "\n", &save);
    for (char *line = strtok_r(NULL, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char dev[64];
        unsigned dest = 0, gw = 0, flags = 0;
        if (sscanf(line, "%63s %x %x %x", dev, &dest, &gw, &flags) == 4 && dest == 0 && flags) {
            snprintf(out, n, "%.15s", dev);
            return;
        }
    }
}

static int name_skip(const char *name)
{
    static const char *bad[] = {"lo", "dummy0", "ifb0", "ifb1", "ifb2", "tunl0", "gre0",
                                "gretap0", "erspan0", "sit0", "ip6tnl0", "ip6gre0", "ip6_vti0",
                                "ip_vti0", "p2p0", NULL};
    for (int i = 0; bad[i]; i++)
        if (!strcmp(name, bad[i])) return 1;
    static const char *prefix[] = {"ccmni", "rmnet", "eth", "usb", "rndis", "tun", "tap",
                                   "v4-", "bt-", "hwsim", NULL};
    for (int i = 0; prefix[i]; i++)
        if (!strncmp(name, prefix[i], strlen(prefix[i]))) return 1;
    return 0;
}

/* 打分挑热点接口：软 AP 的名字通常带 ap/softap/swlan，或 wlan 的非 0 号 */
static int detect_ap_iface(char *out, size_t n)
{
    struct ifaddrs *ifa = NULL, *p;
    char up[32];
    default_iface(up, sizeof up);
    if (getifaddrs(&ifa) != 0) return 0;

    int best = 0, cand = 0;
    char bestname[32] = "";
    for (p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        if (!(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK)) continue;
        const char *name = p->ifa_name;
        if (name_skip(name)) continue;
        if (up[0] && !strcmp(name, up)) continue;
        uint32_t ip = ntohl(((struct sockaddr_in *)p->ifa_addr)->sin_addr.s_addr);
        if (!ipv4_private(ip)) continue;

        int score = 0;
        if (strstr(name, "softap")) score = 9;
        else if (strstr(name, "swlan")) score = 9;
        else if (!strncmp(name, "ap", 2)) score = 8;
        else if (!strncmp(name, "wlan", 4)) score = (name[4] == '0') ? 2 : 7;
        else score = 3;

        cand++;
        if (score > best) {
            best = score;
            snprintf(bestname, sizeof bestname, "%.15s", name);
        }
    }
    freeifaddrs(ifa);
    /* 常规按名字打分；若只剩唯一候选（上游已被排除），也认它 */
    /* 只有确认过默认路由时，才允许“唯一候选”这种弱证据 */
    if (bestname[0] && (best >= 3 || (up[0] && cand == 1 && best >= 2))) {
        snprintf(out, n, "%s", bestname);
        return 1;
    }
    return 0;
}

static int iface_net(const char *ifname, char *cidr, size_t n)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%.15s", ifname);
    if (ioctl(fd, SIOCGIFADDR, &ifr) < 0) { close(fd); return 0; }
    uint32_t addr = ((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr.s_addr;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%.15s", ifname);
    if (ioctl(fd, SIOCGIFNETMASK, &ifr) < 0) { close(fd); return 0; }
    uint32_t mask = ((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr.s_addr;
    close(fd);
    int prefix = 0;
    for (uint32_t m = ntohl(mask); m; m <<= 1) prefix++;
    struct in_addr ia;
    ia.s_addr = addr & mask;
    snprintf(cidr, n, "%s/%d", inet_ntoa(ia), prefix);
    return 1;
}

/* ------------------------------------------------------------- HTTP 基元 */

static void send_all(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            return;
        }
        p += w;
        n -= (size_t)w;
    }
}

static void resp_raw(int fd, int code, const char *ctype, const char *body, size_t len,
                     const char *extra)
{
    char hdr[2048];
    const char *reason = code == 200 ? "OK" : code == 204 ? "No Content" : code == 302 ? "Found"
                       : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized"
                       : code == 403 ? "Forbidden" : code == 404 ? "Not Found"
                       : code == 405 ? "Method Not Allowed" : code == 413 ? "Payload Too Large"
                       : code == 503 ? "Service Unavailable" : "Error";
    int n = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d %s\r\n"
                     "Server: hotspot-portal\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Cache-Control: no-store\r\n"
                     "Connection: close\r\n"
                     "%s"
                     "\r\n",
                     code, reason, ctype ? ctype : "text/plain; charset=utf-8",
                     body ? len : (size_t)0, extra ? extra : "");
    send_all(fd, hdr, (size_t)n);
    if (body && len) send_all(fd, body, len);
}

static void resp_json(int fd, int code, const char *json)
{
    resp_raw(fd, code, "application/json; charset=utf-8", json, strlen(json), NULL);
}

static void resp_text(int fd, int code, const char *text)
{
    resp_raw(fd, code, "text/plain; charset=utf-8", text, strlen(text), NULL);
}

static void resp_redirect(int fd, const char *url)
{
    char extra[512];
    snprintf(extra, sizeof extra, "Location: %s\r\n", url);
    resp_raw(fd, 302, "text/html; charset=utf-8", "", 0, extra);
}

static int send_file(int fd, const char *path, const char *ctype_override)
{
    struct stat st;
    if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) return 0;
    if (st.st_size > 16 * 1024 * 1024) return 0;
    size_t size = (size_t)st.st_size;
    char *buf = malloc(size ? size : 1);
    if (!buf) return 0;
    int fd2 = open(path, O_RDONLY);
    if (fd2 < 0) {
        free(buf);
        return 0;
    }
    size_t off = 0;
    while (off < size) {
        ssize_t r = read(fd2, buf + off, size - off);
        if (r <= 0) break;
        off += (size_t)r;
    }
    close(fd2);
    resp_raw(fd, 200, ctype_override ? ctype_override : mime_of(path), buf, off, NULL);
    free(buf);
    return 1;
}

/* ------------------------------------------------------------- 请求解析 */

struct req {
    int fd;
    char peer[64];
    char method[8];
    char path[512];
    char query[256];
    char host[192];
    char cookie[256];
    char *body;
    size_t clen;
};

static int req_parse(int fd, struct req *r)
{
    static __thread char hb[MAX_HDR + 1];
    memset(r, 0, sizeof *r);
    r->fd = fd;

    size_t len = 0;
    for (;;) {
        if (len >= MAX_HDR) return -2;
        ssize_t n = recv(fd, hb + len, MAX_HDR - len, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        len += (size_t)n;
        hb[len] = 0;
        if (strstr(hb, "\r\n\r\n")) break;
    }

    char *hdr_end = strstr(hb, "\r\n\r\n");
    size_t hdr_len = (size_t)(hdr_end - hb) + 4;

    char *line_end = strstr(hb, "\r\n");
    if (!line_end || line_end > hdr_end) return -1;
    char line[1024];
    size_t ll = (size_t)(line_end - hb);
    if (ll >= sizeof line) ll = sizeof line - 1;
    memcpy(line, hb, ll);
    line[ll] = 0;
    char target[768] = "";
    if (sscanf(line, "%7s %767s", r->method, target) != 2) return -1;

    char *q = strchr(target, '?');
    if (q) {
        *q = 0;
        snprintf(r->query, sizeof r->query, "%s", q + 1);
    }
    snprintf(r->path, sizeof r->path, "%s", target);

    for (char *p = line_end + 2; p < hdr_end;) {
        char *e = strstr(p, "\r\n");
        if (!e || e > hdr_end) break;
        size_t l = (size_t)(e - p);
        char h[1024];
        if (l >= sizeof h) l = sizeof h - 1;
        memcpy(h, p, l);
        h[l] = 0;
        if (!strncasecmp(h, "Host:", 5)) snprintf(r->host, sizeof r->host, "%s", trim(h + 5));
        else if (!strncasecmp(h, "Cookie:", 7)) snprintf(r->cookie, sizeof r->cookie, "%s", trim(h + 7));
        else if (!strncasecmp(h, "Content-Length:", 15)) r->clen = (size_t)strtoul(trim(h + 15), NULL, 10);
        p = e + 2;
    }

    if (r->clen > MAX_UPLOAD) return -2;
    if (r->clen) {
        r->body = malloc(r->clen + 1);
        if (!r->body) return -1;
        size_t have = len > hdr_len ? len - hdr_len : 0;
        if (have > r->clen) have = r->clen;
        if (have) memcpy(r->body, hb + hdr_len, have);
        while (have < r->clen) {
            ssize_t n = recv(fd, r->body + have, r->clen - have, 0);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                break;
            }
            have += (size_t)n;
        }
        r->body[have] = 0;
        r->clen = have;
    }
    return 0;
}

static const char *cookie_get(const char *cookie, const char *key, char *out, size_t n)
{
    size_t kl = strlen(key);
    const char *p = cookie;
    while (p && *p) {
        while (*p == ' ' || *p == ';') p++;
        if (!strncasecmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1;
            const char *e = v;
            while (*e && *e != ';') e++;
            size_t l = (size_t)(e - v);
            if (l >= n) l = n - 1;
            memcpy(out, v, l);
            out[l] = 0;
            return out;
        }
        p = strchr(p, ';');
        if (p) p++;
    }
    return NULL;
}

/* ------------------------------------------------------------- 业务逻辑 */

static int is_probe(const char *path)
{
    static const char *table[] = {
        "/generate_204", "/gen_204", "/hotspot-detect.html", "/library/test/success.html",
        "/connecttest.txt", "/ncsi.txt", "/canonical.html", "/success.txt", "/redirect",
        "/check_network_status.txt", NULL};
    for (int i = 0; table[i]; i++)
        if (!strcmp(path, table[i])) return 1;
    return 0;
}

static int is_local_host(const char *host)
{
    if (!host[0]) return 1;
    char h[192];
    snprintf(h, sizeof h, "%s", host);
    char *colon = strrchr(h, ':');
    if (colon) *colon = 0;
    if (g_gw[0] && !strcmp(h, g_gw)) return 1;
    if (!strcasecmp(h, "localhost") || !strcmp(h, "127.0.0.1")) return 1;
    return 0;
}

static int need_admin(struct req *r)
{
    char tok[64];
    if (!cookie_get(r->cookie, "cp_admin", tok, sizeof tok)) return 0;
    if (!g_admin_tok[0] || now_s() > g_admin_exp) return 0;
    return !strcmp(tok, g_admin_tok);
}

static int peer_authorized(struct req *r, char *mac, size_t n)
{
    if (g_nofw) {
        snprintf(mac, n, "02:00:00:00:00:01");
        pthread_mutex_lock(&g_lock);
        int ok = client_index(mac) >= 0;
        pthread_mutex_unlock(&g_lock);
        return ok;
    }
    if (!arp_lookup(r->peer, mac, n)) return 0;
    pthread_mutex_lock(&g_lock);
    int ok = client_index(mac) >= 0;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

static void handle_status(struct req *r)
{
    char mac[20] = "";
    int auth = peer_authorized(r, mac, sizeof mac);
    char json[512];
    if (auth) {
        pthread_mutex_lock(&g_lock);
        int idx = client_index(mac);
        long since = idx >= 0 ? g_clients[idx].since : 0;
        pthread_mutex_unlock(&g_lock);
        snprintf(json, sizeof json,
                 "{\"authorized\":true,\"mac\":\"%s\",\"ip\":\"%s\",\"since\":%ld}",
                 mac, r->peer, since);
    } else {
        snprintf(json, sizeof json, "{\"authorized\":false,\"ip\":\"%s\"}", r->peer);
    }
    resp_json(r->fd, 200, json);
}

static void handle_login(struct req *r)
{
    char secret[512] = "";
    char p[600];
    jpath(p, sizeof p, "secret");
    read_file(p, secret, sizeof secret);
    char *want = trim(secret);

    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", r->body ? r->body : "");
    char *give = trim(tmp);

    if (fail_blocked(r->peer)) {
        resp_json(r->fd, 429, "{\"ok\":false,\"err\":\"尝试次数过多，请稍后再试\"}");
        return;
    }
    if (!want[0]) {
        resp_json(r->fd, 503, "{\"ok\":false,\"err\":\"管理员还没有设置访问口令\"}");
        return;
    }
    if (strcmp(want, give)) {
        fail_add(r->peer);
        logmsg("口令错误：%s", r->peer);
        usleep(300 * 1000);
        resp_json(r->fd, 403, "{\"ok\":false,\"err\":\"口令不正确，请重新输入\"}");
        return;
    }

    char mac[20];
    if (g_nofw) {
        snprintf(mac, sizeof mac, "02:00:00:00:00:01");
    } else if (!arp_lookup_wait(r->peer, mac, sizeof mac)) {
        resp_json(r->fd, 503, "{\"ok\":false,\"err\":\"读取不到设备地址，请稍后重试\"}");
        return;
    }

    pthread_mutex_lock(&g_lock);
    int idx = client_index(mac);
    if (idx < 0 && g_nclients < MAX_CLIENTS) {
        idx = g_nclients++;
        snprintf(g_clients[idx].mac, sizeof g_clients[idx].mac, "%s", mac);
        snprintf(g_clients[idx].ip, sizeof g_clients[idx].ip, "%.19s", r->peer);
        g_clients[idx].since = now_s();
        fw_grant(mac);
        state_save();
    } else if (idx < 0) {
        pthread_mutex_unlock(&g_lock);
        resp_json(r->fd, 503, "{\"ok\":false,\"err\":\"在线设备数已满\"}");
        return;
    } else {
        snprintf(g_clients[idx].ip, sizeof g_clients[idx].ip, "%.19s", r->peer);
    }
    pthread_mutex_unlock(&g_lock);

    fail_reset(r->peer);
    char json[256];
    snprintf(json, sizeof json, "{\"ok\":true,\"mac\":\"%s\"}", mac);
    logmsg("认证通过：%s -> %s", r->peer, mac);
    resp_json(r->fd, 200, json);
}

/* ------------------------------------------------------------- 诊断输出 */

static int run_capture(char *const argv[], char *out, size_t cap)
{
    int pfd[2];
    if (pipe(pfd) < 0) return -1;
    pid_t p = fork();
    if (p < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (p == 0) {
        close(pfd[0]);
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        close(pfd[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t n = 0;
    for (;;) {
        ssize_t r = read(pfd[0], out + n, cap - 1 - n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        n += (size_t)r;
        if (n >= cap - 1) break;
    }
    close(pfd[0]);
    int st = 0;
    while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
    out[n] = 0;
    return (int)n;
}

static void dbg_add(char *dst, size_t cap, const char *title, const char *bin,
                    const char *a1, const char *a2, const char *a3, const char *a4)
{
    char *argv[8];
    int k = 0;
    char out[4096];
    argv[k++] = (char *)bin;
    if (a1) argv[k++] = (char *)a1;
    if (a2) argv[k++] = (char *)a2;
    if (a3) argv[k++] = (char *)a3;
    if (a4) argv[k++] = (char *)a4;
    argv[k] = NULL;
    out[0] = 0;
    run_capture(argv, out, sizeof out);
    size_t used = strlen(dst);
    if (used + strlen(out) + 64 < cap)
        snprintf(dst + used, cap - used, "\n--- %s ---\n%s", title, out);
}

static void json_esc(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (; *in && o + 8 < cap; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c == '\n') { out[o++] = '\\'; out[o++] = 'n'; }
        else if (c == '\t') { out[o++] = '\\'; out[o++] = 't'; }
        else if (c == '\r' || c < 0x20) { /* 丢掉 */ }
        else out[o++] = (char)c;
    }
    out[o] = 0;
}

static void handle_debug(struct req *r)
{
    static __thread char rep[20000];
    static __thread char esc[24000];
    rep[0] = 0;
    snprintf(rep, sizeof rep,
                 "iface=%s  gw=%s  subnet=%s  port=%d  no_firewall=%d  clients=%d\n",
                 g_iface, g_gw, g_subnet, g_port, g_nofw, g_nclients);

    dbg_add(rep, sizeof rep, "ip -4 -o addr", "/system/bin/ip", "-4", "-o", "addr", NULL);
    dbg_add(rep, sizeof rep, "ip route", "/system/bin/ip", "route", NULL, NULL, NULL);
    dbg_add(rep, sizeof rep, "iptables -S FORWARD", g_iptbins[0], "-S", "FORWARD", NULL, NULL);
    dbg_add(rep, sizeof rep, "iptables -L FORWARD -n -v", g_iptbins[0], "-L", "FORWARD", "-n", "-v");
    dbg_add(rep, sizeof rep, "iptables -S PREROUTING(nat)", g_iptbins[0], "-t", "nat", "-S", "PREROUTING");
    dbg_add(rep, sizeof rep, "iptables -L PREROUTING -n -v(nat)", g_iptbins[0], "-t", "nat", "-L", "PREROUTING");
    dbg_add(rep, sizeof rep, "iptables -L CP_FWD -n -v", g_iptbins[0], "-L", "CP_FWD", "-n", "-v");
    dbg_add(rep, sizeof rep, "iptables -S INPUT", g_iptbins[0], "-S", "INPUT", NULL, NULL);

    {
        char arp[8192];
        size_t used = strlen(rep);
        if (read_file("/proc/net/arp", arp, sizeof arp) < 0) snprintf(arp, sizeof arp, "(读不到)");
        if (used + strlen(arp) + 64 < sizeof rep)
            snprintf(rep + used, sizeof rep - used, "\n--- /proc/net/arp ---\n%s", arp);
    }

    json_esc(rep, esc, sizeof esc);
    char *body = malloc(strlen(esc) + 64);
    if (!body) {
        resp_text(r->fd, 503, "oom");
        return;
    }
    sprintf(body, "{\"ok\":true,\"report\":\"%s\"}", esc);
    resp_json(r->fd, 200, body);
    free(body);
}

static void handle_admin(struct req *r)
{
    const char *path = r->path;

    if (!strcmp(path, "/api/admin/login") && !strcmp(r->method, "POST")) {
        char secret[512] = "";
        char p[600];
        jpath(p, sizeof p, "admin.secret");
        read_file(p, secret, sizeof secret);
        char *want = trim(secret);
        char tmp[512];
        snprintf(tmp, sizeof tmp, "%s", r->body ? r->body : "");
        char *give = trim(tmp);
        if (fail_blocked(r->peer)) {
            resp_json(r->fd, 429, "{\"ok\":false,\"err\":\"尝试次数过多，请稍后再试\"}");
            return;
        }
        if (!want[0]) {
            resp_json(r->fd, 503, "{\"ok\":false,\"err\":\"管理员口令未初始化\"}");
            return;
        }
        if (strcmp(want, give)) {
            fail_add(r->peer);
            usleep(300 * 1000);
            resp_json(r->fd, 403, "{\"ok\":false,\"err\":\"管理员口令不正确\"}");
            return;
        }
        fail_reset(r->peer);
        gen_token(g_admin_tok, sizeof g_admin_tok);
        g_admin_exp = now_s() + 12 * 3600;
        char extra[256];
        snprintf(extra, sizeof extra,
                 "Set-Cookie: cp_admin=%s; Path=/; HttpOnly; Max-Age=43200\r\n", g_admin_tok);
        resp_raw(r->fd, 200, "application/json; charset=utf-8", "{\"ok\":true}", 11, extra);
        return;
    }

    if (!strcmp(path, "/api/admin/logout")) {
        g_admin_tok[0] = 0;
        resp_raw(r->fd, 200, "application/json; charset=utf-8", "{\"ok\":true}", 11,
                 "Set-Cookie: cp_admin=; Path=/; Max-Age=0\r\n");
        return;
    }

    if (!need_admin(r)) {
        resp_json(r->fd, 401, "{\"ok\":false,\"err\":\"未登录或登录已过期\"}");
        return;
    }

    if (!strcmp(path, "/api/admin/debug")) {
        handle_debug(r);
        return;
    }

    if (!strcmp(path, "/api/admin/config") && !strcmp(r->method, "POST")) {
        if (!r->body || !r->clen) {
            resp_json(r->fd, 400, "{\"ok\":false,\"err\":\"内容为空\"}");
            return;
        }
        char p[600];
        jpath(p, sizeof p, "config.json");
        if (write_file(p, r->body, r->clen) < 0) {
            resp_json(r->fd, 503, "{\"ok\":false,\"err\":\"写入失败\"}");
            return;
        }
        resp_json(r->fd, 200, "{\"ok\":true}");
        return;
    }

    if (!strcmp(path, "/api/admin/secret") && !strcmp(r->method, "POST")) {
        char tmp[512];
        snprintf(tmp, sizeof tmp, "%s", r->body ? r->body : "");
        char *v = trim(tmp);
        if (!v[0]) {
            resp_json(r->fd, 400, "{\"ok\":false,\"err\":\"口令不能为空\"}");
            return;
        }
        char p[600];
        jpath(p, sizeof p, "secret");
        write_file(p, v, strlen(v));
        resp_json(r->fd, 200, "{\"ok\":true}");
        return;
    }

    if (!strcmp(path, "/api/admin/adminsecret") && !strcmp(r->method, "POST")) {
        char tmp[512];
        snprintf(tmp, sizeof tmp, "%s", r->body ? r->body : "");
        char *v = trim(tmp);
        if (!v[0]) {
            resp_json(r->fd, 400, "{\"ok\":false,\"err\":\"口令不能为空\"}");
            return;
        }
        char p[600];
        jpath(p, sizeof p, "admin.secret");
        write_file(p, v, strlen(v));
        g_admin_tok[0] = 0;
        resp_json(r->fd, 200, "{\"ok\":true}");
        return;
    }

    if ((!strcmp(path, "/api/admin/bg") || !strcmp(path, "/api/admin/logo") ||
         !strcmp(path, "/api/admin/font")) && !strcmp(r->method, "POST")) {
        const char *name = !strcmp(path, "/api/admin/bg") ? "bg"
                         : !strcmp(path, "/api/admin/logo") ? "logo" : "font";
        char ext[8] = "jpg";
        char *e = strstr(r->query, "ext=");
        if (e) {
            e += 4;
            int i = 0;
            while (*e && *e != '&' && i < 7 &&
                   ((*e >= 'a' && *e <= 'z') || (*e >= '0' && *e <= '9')))
                ext[i++] = *e++;
            ext[i] = 0;
            if (!ext[0]) snprintf(ext, sizeof ext, "jpg");
        }
        char rel[64], p[700];
        snprintf(rel, sizeof rel, "assets/%s.%s", name, ext);
        jpath(p, sizeof p, rel);
        if (!r->body || r->clen < 32) {
            resp_json(r->fd, 400, "{\"ok\":false,\"err\":\"图片内容为空\"}");
            return;
        }
        if (write_file(p, r->body, r->clen) < 0) {
            resp_json(r->fd, 503, "{\"ok\":false,\"err\":\"保存失败\"}");
            return;
        }
        char url[160], json[256];
        snprintf(url, sizeof url, "/assets/%s.%s", name, ext);
        snprintf(json, sizeof json, "{\"ok\":true,\"url\":\"%s\"}", url);
        resp_json(r->fd, 200, json);
        return;
    }

    if (!strcmp(path, "/api/admin/kick") && !strcmp(r->method, "POST")) {
        char tmp[64];
        snprintf(tmp, sizeof tmp, "%s", r->body ? r->body : "");
        char *mac = trim(tmp);
        pthread_mutex_lock(&g_lock);
        int idx = client_index(mac);
        if (idx >= 0) {
            fw_revoke(g_clients[idx].mac);
            for (int i = idx; i < g_nclients - 1; i++) g_clients[i] = g_clients[i + 1];
            g_nclients--;
            state_save();
        }
        pthread_mutex_unlock(&g_lock);
        resp_json(r->fd, 200, "{\"ok\":true}");
        return;
    }

    if (!strcmp(path, "/api/admin/kickall")) {
        clients_clear("管理员操作");
        resp_json(r->fd, 200, "{\"ok\":true}");
        return;
    }

    if (!strcmp(path, "/api/admin/clients")) {
        char json[64 * 1024];
        int n = 0;
        n += snprintf(json + n, sizeof json - (size_t)n, "{\"ok\":true,\"clients\":[");
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < g_nclients; i++)
            n += snprintf(json + n, sizeof json - (size_t)n,
                          "%s{\"mac\":\"%s\",\"ip\":\"%s\",\"since\":%ld}",
                          i ? "," : "", g_clients[i].mac, g_clients[i].ip, g_clients[i].since);
        pthread_mutex_unlock(&g_lock);
        n += snprintf(json + n, sizeof json - (size_t)n, "],\"iface\":\"%s\",\"gw\":\"%s\"}",
                      g_iface, g_gw);
        resp_json(r->fd, 200, json);
        return;
    }

    resp_json(r->fd, 404, "{\"ok\":false,\"err\":\"未知接口\"}");
}

static void handle_client(int fd, const char *peer)
{
    struct req r;
    int rc = req_parse(fd, &r);
    if (rc == -2) {
        resp_text(fd, 413, "payload too large");
        return;
    }
    if (rc < 0) {
        resp_text(fd, 400, "bad request");
        return;
    }
    snprintf(r.peer, sizeof r.peer, "%s", peer);
    logmsg("REQ %s %s %s host=%s", r.peer, r.method, r.path, r.host);

    char base[128];
    snprintf(base, sizeof base, "http://%s/", g_gw[0] ? g_gw : peer);

    char mac[20];
    int auth = peer_authorized(&r, mac, sizeof mac);

    if (is_probe(r.path)) {
        if (auth && (!strcmp(r.path, "/generate_204") || !strcmp(r.path, "/gen_204")))
            resp_raw(fd, 204, "text/plain", "", 0, NULL);
        else if (auth) {
            char p[600];
            jpath(p, sizeof p, "web/index.html");
            if (!send_file(fd, p, NULL)) resp_text(fd, 404, "portal not found");
        } else {
            resp_redirect(fd, base);
        }
        free(r.body);
        return;
    }

    if (!is_local_host(r.host) && strcmp(r.path, "/api/status")) {
        resp_redirect(fd, base);
        free(r.body);
        return;
    }

    if (!strcmp(r.path, "/") || !strcmp(r.path, "/index.html") || !strcmp(r.path, "/portal")) {
        char p[600];
        jpath(p, sizeof p, "web/index.html");
        if (!send_file(fd, p, NULL)) resp_text(fd, 404, "portal not found");
    } else if (!strcmp(r.path, "/admin") || !strcmp(r.path, "/admin.html")) {
        char p[600];
        jpath(p, sizeof p, "web/admin.html");
        if (!send_file(fd, p, NULL)) resp_text(fd, 404, "admin page not found");
    } else if (!strncmp(r.path, "/s/", 3)) {
        char rel[600], p[700];
        snprintf(rel, sizeof rel, "web/%.400s", r.path + 3);
        if (strstr(rel, "..")) { resp_text(fd, 403, "forbidden"); }
        else {
            jpath(p, sizeof p, rel);
            if (!send_file(fd, p, NULL)) resp_text(fd, 404, "not found");
        }
    } else if (!strncmp(r.path, "/assets/", 8)) {
        char rel[600], p[700];
        snprintf(rel, sizeof rel, "assets/%.400s", r.path + 8);
        if (strstr(rel, "..")) { resp_text(fd, 403, "forbidden"); }
        else {
            jpath(p, sizeof p, rel);
            if (!send_file(fd, p, NULL)) resp_text(fd, 404, "not found");
        }
    } else if (!strcmp(r.path, "/config.json")) {
        char p[600];
        jpath(p, sizeof p, "config.json");
        if (!send_file(fd, p, "application/json; charset=utf-8"))
            resp_json(fd, 200, "{\"title\":\"\",\"subtitle\":\"\",\"placeholder\":\"\",\"button\":\"\","
                               "\"success_title\":\"\",\"success_text\":\"\",\"footer\":\"\","
                               "\"theme\":\"#4f8cff\",\"bg_image\":\"\",\"bg_opacity\":0.55}");
    } else if (!strcmp(r.path, "/api/status")) {
        handle_status(&r);
    } else if (!strcmp(r.path, "/api/login")) {
        if (!strcmp(r.method, "POST")) handle_login(&r);
        else resp_json(fd, 405, "{\"ok\":false,\"err\":\"需要 POST\"}");
    } else if (!strncmp(r.path, "/api/admin", 10)) {
        handle_admin(&r);
    } else {
        resp_text(fd, 404, "not found");
    }
    free(r.body);
}

/* --------------------------------------------------------------- 监听 */

struct conn_arg {
    int fd;
    char peer[64];
};

static void *conn_thread(void *p)
{
    struct conn_arg *a = p;
    struct timeval tv = {20, 0};
    setsockopt(a->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(a->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    handle_client(a->fd, a->peer);
    close(a->fd);
    free(a);
    pthread_mutex_lock(&g_connlock);
    g_conns--;
    pthread_mutex_unlock(&g_connlock);
    return NULL;
}

static int listen_on(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        close(fd);
        return -1;
    }
    if (listen(fd, 64) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void *accept_thread(void *p)
{
    int fd = *(int *)p;
    for (;;) {
        struct sockaddr_in ca;
        socklen_t cl = sizeof ca;
        int c = accept(fd, (struct sockaddr *)&ca, &cl);
        if (c < 0) {
            if (g_stop) break;
            if (errno == EINTR) continue;
            usleep(50 * 1000);
            continue;
        }
        pthread_mutex_lock(&g_connlock);
        int too_many = g_conns >= MAX_CONN;
        if (!too_many) g_conns++;
        pthread_mutex_unlock(&g_connlock);
        if (too_many) {
            close(c);
            continue;
        }
        struct conn_arg *a = calloc(1, sizeof *a);
        a->fd = c;
        snprintf(a->peer, sizeof a->peer, "%s", inet_ntoa(ca.sin_addr));
        pthread_t th;
        if (pthread_create(&th, NULL, conn_thread, a) != 0) {
            close(c);
            free(a);
            pthread_mutex_lock(&g_connlock);
            g_conns--;
            pthread_mutex_unlock(&g_connlock);
        } else {
            pthread_detach(th);
        }
    }
    return NULL;
}

/* ---------------------------------------------------------- 热点监视线程 */

static void *watch_thread(void *p)
{
    (void)p;
    char last_ip[32] = "";
    int had = 0, tick = 0;
    for (;;) {
        if (g_stop) break;

        /* 自动模式：每轮重新认接口，热点换名/换网段都能跟上 */
        if (g_iface_auto) {
            char det[32];
            if (detect_ap_iface(det, sizeof det)) {
                if (strcmp(det, g_iface) != 0) {
                    if (had && !g_nofw) fw_teardown();
                    if (had) clients_clear("热点接口切换");
                    snprintf(g_iface, sizeof g_iface, "%s", det);
                    logmsg("识别到热点接口 %s", g_iface);
                    had = 0;
                    last_ip[0] = 0;
                }
            } else if (g_iface[0]) {
                if (had && !g_nofw) fw_teardown();
                if (had) clients_clear("热点已关闭");
                g_iface[0] = 0;
                g_gw[0] = 0;
                g_subnet[0] = 0;
                had = 0;
                last_ip[0] = 0;
                logmsg("热点已关闭，规则已撤");
            }
        }

        char ip[32] = "";
        int up = g_iface[0] && iface_ip(g_iface, ip, sizeof ip);
        if (!g_iface[0]) up = 0;

        if (up) {
            if (!had || strcmp(last_ip, ip)) {
                snprintf(g_gw, sizeof g_gw, "%s", ip);
                if (iface_net(g_iface, g_subnet, sizeof g_subnet)) {
                    logmsg("热点在线：%s = %s（%s）", g_iface, ip, g_subnet);
                } else {
                    g_subnet[0] = 0;
                    logmsg("热点在线：%s = %s", g_iface, ip);
                }
                pthread_mutex_lock(&g_lock);
                if (!g_nofw) {
                    fw_reset();
                    fw_setup();
                }
                for (int i = 0; i < g_nclients; i++) fw_grant(g_clients[i].mac);
                pthread_mutex_unlock(&g_lock);
                tick = 0;
            }
            snprintf(last_ip, sizeof last_ip, "%s", ip);
            had = 1;
            if (++tick >= 5) {
                tick = 0;
                int ok = 1;
                if (!g_nofw) {
                    int save = g_v6;
                    g_v6 = 0;
                    ok = iptv(1, A("-C", "FORWARD", "-i", g_iface, "-j", "CP_FWD"));
                    g_v6 = save;
                }
                if (!ok) {
                    logmsg("检测到规则缺失，重新下发");
                    pthread_mutex_lock(&g_lock);
                    fw_reset();
                    fw_setup();
                    for (int i = 0; i < g_nclients; i++) fw_grant(g_clients[i].mac);
                    pthread_mutex_unlock(&g_lock);
                }
            }
        } else if (had) {
            had = 0;
            last_ip[0] = 0;
            if (!g_nofw) fw_teardown();
            clients_clear("热点已关闭");
        }

        for (int i = 0; i < 20 && !g_stop; i++) usleep(100 * 1000);
    }
    return NULL;
}

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "hotspot-portal %s\n"
            "用法: %s [--dir 目录] [--iface ap0] [--port 8080] [--no-firewall]\n"
            "  --dir          程序目录（含 web/ assets/ config.json）\n"
            "  --iface        热点接口，默认 ap0\n"
            "  --port         门户端口，默认 8080（同时尝试 80）\n"
            "  --no-firewall  只跑网页，不改 iptables（本地调试用）\n"
            "  --dry-run      只打印要下发的 iptables 规则，不执行\n",
            VERSION_STR, argv0);
}

int main(int argc, char **argv)
{
    snprintf(g_dir, sizeof g_dir, ".");
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dir") && i + 1 < argc) snprintf(g_dir, sizeof g_dir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--iface") && i + 1 < argc) {
            i++;
            if (!strcmp(argv[i], "auto")) {
                g_iface_auto = 1;
                g_iface[0] = 0;
            } else {
                snprintf(g_iface, sizeof g_iface, "%s", argv[i]);
            }
        }
        else if (!strcmp(argv[i], "--port") && i + 1 < argc) g_port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--no-firewall")) g_nofw = 1;
        else if (!strcmp(argv[i], "--dry-run")) g_dryrun = 1;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(argv[0]); return 0; }
        else { usage(argv[0]); return 2; }
    }
    snprintf(g_port_s, sizeof g_port_s, "%d", g_port);

    mkdir_p(g_dir);
    {
        char p[600];
        jpath(p, sizeof p, "web");
        mkdir_p(p);
        jpath(p, sizeof p, "assets");
        mkdir_p(p);
        jpath(p, sizeof p, "run");
        mkdir_p(p);
    }

    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    logmsg("hotspot-portal %s 启动 dir=%s iface=%s port=%d%s", VERSION_STR, g_dir, g_iface,
           g_port, g_nofw ? " (no-firewall)" : "");

    if (g_iface_auto) {
        char det[32];
        if (detect_ap_iface(det, sizeof det)) {
            snprintf(g_iface, sizeof g_iface, "%s", det);
            logmsg("自动识别热点接口 %s", g_iface);
        } else {
            logmsg("暂未发现热点接口，等待热点开启…");
        }
    }
    if (g_iface[0] && iface_ip(g_iface, g_gw, sizeof g_gw)) logmsg("网关地址 %s", g_gw);
    if (g_iface[0] && iface_net(g_iface, g_subnet, sizeof g_subnet)) logmsg("热点网段 %s", g_subnet);

    /* 先占端口：被别的服务占用时自动退让，避免一启动就退出 */
    int want = g_port;
    int fd_port = listen_on(g_port);
    if (fd_port < 0) {
        for (int i = 1; i <= 5 && fd_port < 0; i++) {
            int alt = want + i * 1000;
            if (alt > 65000) break;
            fd_port = listen_on(alt);
            if (fd_port >= 0) {
                g_port = alt;
                snprintf(g_port_s, sizeof g_port_s, "%d", g_port);
                logmsg("端口 %d 被占用，改用 %d", want, alt);
            }
        }
    }
    if (fd_port < 0) {
        logmsg("监听 %d 失败：%s", want, strerror(errno));
        return 1;
    }
    logmsg("门户已监听 0.0.0.0:%d", g_port);

    /* 端口确定之后再下发规则，保证重定向指向真正在听的端口 */
    if (!g_nofw && g_iface[0]) {
        fw_reset();
        fw_setup();
        state_load();
    }

    static int p_port, p80;
    p_port = fd_port;
    pthread_t ta;
    pthread_create(&ta, NULL, accept_thread, &p_port);
    pthread_detach(ta);

    int fd80 = listen_on(80);
    if (fd80 >= 0) {
        logmsg("门户已监听 0.0.0.0:80");
        p80 = fd80;
        pthread_t tb;
        pthread_create(&tb, NULL, accept_thread, &p80);
        pthread_detach(tb);
    }

    pthread_t tw;
    pthread_create(&tw, NULL, watch_thread, NULL);
    pthread_detach(tw);

    while (!g_stop) sleep(1);

    logmsg("收到退出信号，清理中…");
    fw_teardown();
    return 0;
}
