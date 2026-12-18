/* ---------------------------------------------------------------------------
 * waydrover.so — LD_PRELOAD payload
 *
 * Linux counterpart of the Windows drover UDP trick:
 *
 *   on the first outgoing datagram of a socket (74-byte datagram in the
 *   default "74" trigger mode, any first datagram in "first" mode):
 *     send drover-packet.bin (if present)
 *     send one 0x00 byte
 *     send one 0x01 byte
 *     sleep delay_ms (default 50)
 *     let the real datagram go out
 *
 * The TCP proxy is not handled here. Chromium/Electron/Phoenix clients
 * accept --proxy-server, which the launcher passes through; Rust clients
 * that honour the environment additionally get *_proxy variables set from
 * the config in the constructor.
 *
 * Hooks: send / sendto / sendmsg / sendmmsg, resolved with RTLD_NEXT.
 * Hooks only enqueue a request for the worker thread; no file I/O or
 * logging happens on the caller's (potentially audio) thread.
 *
 * Process gating: the launcher sets $WAYDROVER_EXE (or $DROVER_EXE) to
 * the target client's real binary. The shim activates only when
 * /proc/self/exe matches it (full path, canonical path, or basename —
 * basename tolerance lets wrapper scripts exec'ing the real binary match),
 * and never in helper processes (--type=zygote / --type=crashpad-handler
 * argv, or a crashpad-named exe). Unset WAYDROVER_EXE = active (manual
 * LD_PRELOAD use), helpers still excluded. Init is lazy: the constructor
 * only registers pthread_atfork; config, log file and the worker thread
 * start on the first hooked call, and only in active processes.
 *
 * Config (waydrover.ini next to this library, or $WAYDROVER_CONFIG /
 * $DROVER_CONFIG):
 *   [drover]
 *   trigger = 74|first
 *   packet = drover-packet.bin
 *   delay_ms = 50
 *   log = 1
 *   proxy = http://127.0.0.1:1080
 * Environment overrides: WAYDROVER_TRIGGER, WAYDROVER_PACKET,
 * WAYDROVER_LOG, WAYDROVER_DELAY_MS (DROVER_* spellings also accepted).
 * --------------------------------------------------------------------------- */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define MAX_PACKET_SIZE (1u << 20)
#define MAX_TRACKED_SOCKETS 4096

typedef ssize_t (*fn_send_t)(int, const void *, size_t, int);
typedef ssize_t (*fn_sendto_t)(int, const void *, size_t, int,
                               const struct sockaddr *, socklen_t);
typedef ssize_t (*fn_sendmsg_t)(int, const struct msghdr *, int);
typedef int (*fn_sendmmsg_t)(int, struct mmsghdr *, unsigned int, int);
typedef int (*fn_getsockopt_t)(int, int, int, void *, socklen_t *);

static fn_send_t real_send_fn;
static fn_sendto_t real_sendto_fn;
static fn_sendmsg_t real_sendmsg_fn;
static fn_sendmmsg_t real_sendmmsg_fn;
static fn_getsockopt_t real_getsockopt_fn;

/* ---------------- config ---------------- */

static char g_config_path[PATH_MAX];
static char g_packet_path[PATH_MAX];
static char g_log_path[PATH_MAX];
static char g_proxy[512];
static int g_trigger_first; /* 0 = 74-byte datagrams only, 1 = first datagram */
static int g_delay_ms = 50;
static int g_log_enabled = 1;

static FILE *g_log_fp;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static int g_active;      /* gating verdict for this process */
static int g_shim_ready;  /* init_once has run (for atfork_child) */
static char **g_argv;     /* argv captured by the constructor (see below) */

static void log_line(const char *fmt, ...)
{
    if (!g_log_enabled || !g_log_fp)
        return;
    pthread_mutex_lock(&g_log_lock);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log_fp, fmt, ap);
    va_end(ap);
    fputc('\n', g_log_fp);
    fflush(g_log_fp);
    pthread_mutex_unlock(&g_log_lock);
}

/* ---------------- small helpers ---------------- */

static void trim(char *s)
{
    /* trim trailing whitespace/newlines in place */
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' ||
                    s[n - 1] == '\n'))
        s[--n] = '\0';
}

static char *trim_left(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    return s;
}

static int key_eq(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb)
            return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static void path_dirname(const char *path, char *out, size_t outsz)
{
    const char *slash = strrchr(path, '/');
    if (!slash) {
        snprintf(out, outsz, ".");
        return;
    }
    size_t n = (size_t)(slash - path);
    if (n >= outsz)
        n = outsz - 1;
    memcpy(out, path, n);
    out[n] = '\0';
    if (out[0] == '\0')
        snprintf(out, outsz, "/");
}

static void path_join(char *out, size_t outsz, const char *dir, const char *name)
{
    if (name[0] == '/') {
        snprintf(out, outsz, "%s", name);
        return;
    }
    snprintf(out, outsz, "%s/%s", dir, name);
}

static int file_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static void mask_credentials(const char *url, char *out, size_t outsz)
{
    snprintf(out, outsz, "%s", url);
    char *scheme = strstr(out, "://");
    if (!scheme)
        return;
    char *at = NULL;
    for (char *p = scheme + 3; *p; p++)
        if (*p == '@')
            at = p;
    if (at) {
        memmove(at - 2, at, strlen(at) + 1); /* "***" replaces credentials */
        memcpy(at - 2, "***", 3);
    }
}

/* ---------------- config loading ---------------- */

static void find_default_config(char *out, size_t outsz)
{
    Dl_info info;
    char dir[PATH_MAX];
    dir[0] = '\0';
    if (dladdr((void *)&find_default_config, &info) && info.dli_fname) {
        char tmp[PATH_MAX];
        snprintf(tmp, sizeof tmp, "%s", info.dli_fname);
        path_dirname(tmp, dir, sizeof dir);
    } else {
        snprintf(dir, sizeof dir, ".");
    }
    /* prefer waydrover.ini, fall back to drover.ini for compatibility */
    path_join(out, outsz, dir, "waydrover.ini");
    if (!file_exists(out)) {
        char alt[PATH_MAX];
        path_join(alt, sizeof alt, dir, "drover.ini");
        if (file_exists(alt))
            snprintf(out, outsz, "%s", alt);
    }
}

static void load_config(void)
{
    char dir[PATH_MAX];
    const char *from_env = getenv("WAYDROVER_CONFIG");
    if (!from_env)
        from_env = getenv("DROVER_CONFIG");

    if (from_env && from_env[0] != '\0') {
        snprintf(g_config_path, sizeof g_config_path, "%s", from_env);
    } else {
        find_default_config(g_config_path, sizeof g_config_path);
    }
    path_dirname(g_config_path, dir, sizeof dir);
    path_join(g_packet_path, sizeof g_packet_path, dir, "drover-packet.bin");
    path_join(g_log_path, sizeof g_log_path, dir, "waydrover.log");

    FILE *fp = fopen(g_config_path, "r");
    if (fp) {
        char line[2048];
        int in_section = 0;
        while (fgets(line, sizeof line, fp)) {
            trim(line);
            char *s = trim_left(line);
            if (*s == '\0' || *s == ';' || *s == '#')
                continue;
            if (*s == '[') {
                in_section = key_eq(s, "[drover]");
                continue;
            }
            if (!in_section)
                continue;
            char *eq = strchr(s, '=');
            if (!eq)
                continue;
            *eq = '\0';
            char *key = trim_left(s);
            trim(key);
            char *val = trim_left(eq + 1);
            trim(val);
            if (key_eq(key, "trigger")) {
                g_trigger_first = key_eq(val, "first");
            } else if (key_eq(key, "delay_ms") || key_eq(key, "delay")) {
                g_delay_ms = atoi(val);
            } else if (key_eq(key, "packet")) {
                path_join(g_packet_path, sizeof g_packet_path, dir, val);
            } else if (key_eq(key, "log")) {
                g_log_enabled = !(key_eq(val, "0") || key_eq(val, "off") ||
                                  key_eq(val, "false"));
            } else if (key_eq(key, "proxy")) {
                snprintf(g_proxy, sizeof g_proxy, "%s", val);
            }
        }
        fclose(fp);
    }

    /* environment overrides */
    const char *e;
    if ((e = getenv("WAYDROVER_TRIGGER")) || (e = getenv("DROVER_TRIGGER")))
        g_trigger_first = key_eq(e, "first");
    if ((e = getenv("WAYDROVER_PACKET")) || (e = getenv("DROVER_PACKET")))
        path_join(g_packet_path, sizeof g_packet_path, dir, e);
    if ((e = getenv("WAYDROVER_LOG")) || (e = getenv("DROVER_LOG")))
        g_log_enabled = !(key_eq(e, "0") || key_eq(e, "off"));
    if ((e = getenv("WAYDROVER_DELAY_MS")) || (e = getenv("DROVER_DELAY_MS")))
        g_delay_ms = atoi(e);

    if (g_delay_ms < 0)
        g_delay_ms = 0;
    if (g_delay_ms > 10000)
        g_delay_ms = 10000;
}

static void apply_proxy_env(void)
{
    if (g_proxy[0] == '\0' ||
        key_eq(g_proxy, "direct") || key_eq(g_proxy, "none"))
        return;
    char url[600];
    if (!strstr(g_proxy, "://"))
        snprintf(url, sizeof url, "http://%s", g_proxy);
    else if (strncasecmp(g_proxy, "https://", 8) == 0)
        snprintf(url, sizeof url, "http://%s", g_proxy + 8);
    else
        snprintf(url, sizeof url, "%s", g_proxy);
    setenv("HTTP_PROXY", url, 1);
    setenv("HTTPS_PROXY", url, 1);
    setenv("ALL_PROXY", url, 1);
    setenv("http_proxy", url, 1);
    setenv("https_proxy", url, 1);
    setenv("all_proxy", url, 1);
    char masked[600];
    mask_credentials(url, masked, sizeof masked);
    log_line("proxy: %s", masked);
}

/* ---------------- socket tracking ---------------- */

typedef struct {
    int fd;
    uint64_t cookie; /* SO_COOKIE, distinguishes reused fds (0 = unknown) */
    int type;        /* 0 unknown, SOCK_DGRAM, SOCK_STREAM */
    int first_done;
    int observed;    /* first datagram of any length already logged */
} sock_item_t;

static sock_item_t g_socks[MAX_TRACKED_SOCKETS];
static int g_sock_count;
static pthread_mutex_t g_sock_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t socket_cookie(int fd)
{
    if (!real_getsockopt_fn)
        return 0;
    uint64_t cookie = 0;
    socklen_t len = sizeof cookie;
    if (real_getsockopt_fn(fd, SOL_SOCKET, SO_COOKIE, &cookie, &len) != 0)
        return 0;
    return cookie;
}

static int sock_type_of(int fd)
{
    if (!real_getsockopt_fn)
        return 0;
    int type = 0;
    socklen_t len = sizeof type;
    if (real_getsockopt_fn(fd, SOL_SOCKET, SO_TYPE, &type, &len) != 0)
        return 0;
    return type;
}

/* Returns 1 exactly once: first candidate datagram on this UDP socket. */
static int mark_first_datagram(int fd)
{
    uint64_t cookie = socket_cookie(fd);
    int first = 0;
    pthread_mutex_lock(&g_sock_lock);
    int idx = -1;
    for (int i = 0; i < g_sock_count; i++) {
        if (g_socks[i].fd == fd &&
            (cookie == 0 || g_socks[i].cookie == 0 ||
             g_socks[i].cookie == cookie)) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        if (g_sock_count >= MAX_TRACKED_SOCKETS) {
            pthread_mutex_unlock(&g_sock_lock);
            return 0;
        }
        idx = g_sock_count++;
        g_socks[idx].fd = fd;
        g_socks[idx].cookie = cookie;
        g_socks[idx].type = sock_type_of(fd);
        g_socks[idx].first_done = 0;
        g_socks[idx].observed = 0;
    } else if (g_socks[idx].cookie != cookie) {
        /* fd reused by a new socket */
        g_socks[idx].cookie = cookie;
        g_socks[idx].type = sock_type_of(fd);
        g_socks[idx].first_done = 0;
        g_socks[idx].observed = 0;
    }
    if (g_socks[idx].type == SOCK_DGRAM && !g_socks[idx].first_done) {
        g_socks[idx].first_done = 1;
        first = 1;
    }
    pthread_mutex_unlock(&g_sock_lock);
    return first;
}

/* ---------------- trigger filter ---------------- */

static int len_is_candidate(size_t len)
{
    if (len == 0)
        return 0;
    return g_trigger_first ? 1 : (len == 74);
}

/* For "first" mode only: skip LAN/loopback/multicast destinations. */
static int dest_skippable(const struct sockaddr *sa, socklen_t salen)
{
    if (!sa || salen == 0)
        return 0;
    if (sa->sa_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
        uint32_t a = ntohl(in->sin_addr.s_addr);
        unsigned char o1 = (unsigned char)(a >> 24);
        unsigned char o2 = (unsigned char)((a >> 16) & 0xff);
        if (a == 0 || o1 == 0 || o1 >= 224)
            return 1;
        if ((a >> 24) == 127) /* loopback */
            return 1;
        if (o1 == 10 || (o1 == 172 && o2 >= 16 && o2 <= 31) ||
            (o1 == 192 && o2 == 168) || (o1 == 169 && o2 == 254))
            return 1;
        return 0;
    }
    if (sa->sa_family == AF_INET6) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;
        const unsigned char *b = in6->sin6_addr.s6_addr;
        int all_zero = 1, loopback = 1;
        for (int i = 0; i < 16; i++) {
            if (b[i] != 0) all_zero = 0;
            if (b[i] != (i == 15 ? 1 : 0)) loopback = 0;
        }
        if (all_zero || loopback)
            return 1;
        if (b[0] == 0xff)                  /* multicast */
            return 1;
        if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) /* fe80::/10 link-local */
            return 1;
        return 0;
    }
    return 0; /* other families: don't filter */
}

static void format_dest(const struct sockaddr *sa, socklen_t salen,
                        char *out, size_t outsz)
{
    out[0] = '\0';
    if (!sa || salen == 0) {
        snprintf(out, outsz, "(connected)");
        return;
    }
    char ip[INET6_ADDRSTRLEN];
    if (sa->sa_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
        if (inet_ntop(AF_INET, &in->sin_addr, ip, sizeof ip))
            snprintf(out, outsz, "%s:%u", ip, ntohs(in->sin_port));
    } else if (sa->sa_family == AF_INET6) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;
        if (inet_ntop(AF_INET6, &in6->sin6_addr, ip, sizeof ip))
            snprintf(out, outsz, "[%s]:%u", ip, ntohs(in6->sin6_port));
    }
    if (out[0] == '\0')
        snprintf(out, outsz, "family=%u", sa->sa_family);
}

/* ---------------- worker queue ---------------- */

typedef struct request {
    struct request *next;
    int fd;
    int has_to;
    size_t first_len;
    struct sockaddr_storage to;
    socklen_t tolen;
    pthread_cond_t done_cond;
    int done;
} request_t;

static request_t *g_queue_head, *g_queue_tail;
static pthread_mutex_t g_queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_work_cond = PTHREAD_COND_INITIALIZER;

static size_t read_packet_file(char **out)
{
    *out = NULL;
    FILE *fp = fopen(g_packet_path, "rb");
    if (!fp)
        return 0;
    char *buf = malloc(MAX_PACKET_SIZE);
    if (!buf) {
        fclose(fp);
        return 0;
    }
    size_t n = fread(buf, 1, MAX_PACKET_SIZE, fp);
    fclose(fp);
    *out = buf;
    return n;
}

static void do_trick(const request_t *req)
{
    int has_to = req->has_to;
    const struct sockaddr *to = (const struct sockaddr *)&req->to;

    if (has_to && !real_sendto_fn)
        has_to = 0;
    if (!has_to && !real_send_fn)
        return;

    char *packet = NULL;
    size_t packet_len = read_packet_file(&packet);
    if (packet_len > 0) {
        if (has_to)
            real_sendto_fn(req->fd, packet, packet_len, 0, to, req->tolen);
        else
            real_send_fn(req->fd, packet, packet_len, 0);
    }
    free(packet);

    unsigned char zero = 0, one = 1;
    if (has_to) {
        real_sendto_fn(req->fd, &zero, 1, 0, to, req->tolen);
        real_sendto_fn(req->fd, &one, 1, 0, to, req->tolen);
    } else {
        real_send_fn(req->fd, &zero, 1, 0);
        real_send_fn(req->fd, &one, 1, 0);
    }

    char dest[80];
    format_dest(has_to ? to : NULL, has_to ? req->tolen : 0,
                dest, sizeof dest);
    log_line("udp: first datagram fd=%d len=%zu dest=%s sent %zu-byte packet + 2 bytes",
             req->fd, req->first_len, dest, packet_len);

    if (g_delay_ms > 0)
        usleep((useconds_t)g_delay_ms * 1000);
}

static void *worker_main(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_queue_lock);
        while (!g_queue_head)
            pthread_cond_wait(&g_work_cond, &g_queue_lock);
        request_t *req = g_queue_head;
        g_queue_head = req->next;
        if (!g_queue_head)
            g_queue_tail = NULL;
        pthread_mutex_unlock(&g_queue_lock);

        do_trick(req);
        pthread_mutex_lock(&g_queue_lock);
        req->done = 1;
        pthread_cond_broadcast(&req->done_cond);
        pthread_mutex_unlock(&g_queue_lock);
    }
    return NULL;
}

/* enqueue + wait. Runs on the caller's thread but only for the first
 * candidate datagram of each socket; all file I/O happens on the worker. */
static void maybe_rewrite(int fd, const struct sockaddr *to, socklen_t tolen,
                          size_t first_len)
{
    request_t req;
    memset(&req, 0, sizeof req);
    req.fd = fd;
    req.first_len = first_len;
    pthread_cond_init(&req.done_cond, NULL);
    if (to && tolen > 0 && tolen <= sizeof req.to) {
        memcpy(&req.to, to, tolen);
        req.tolen = tolen;
        req.has_to = 1;
    }

    pthread_mutex_lock(&g_queue_lock);
    if (g_queue_tail) {
        g_queue_tail->next = &req;
        g_queue_tail = &req;
    } else {
        g_queue_head = g_queue_tail = &req;
    }
    pthread_cond_signal(&g_work_cond);
    while (!req.done)
        pthread_cond_wait(&req.done_cond, &g_queue_lock);
    pthread_mutex_unlock(&g_queue_lock);
    pthread_cond_destroy(&req.done_cond);
}

/* ---------------- process gating ---------------- */

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static int token_is_helper_type(const char *tok)
{
    if (strncmp(tok, "--type=", 7) != 0)
        return 0;
    const char *type = tok + 7;
    return strcmp(type, "zygote") == 0
           || strcmp(type, "crashpad-handler") == 0;
}

static int argv_has_helper_token(void)
{
    /* In-memory argv first: captured by the constructor, it stays correct
     * inside Chromium's PID namespace where /proc/self/cmdline may resolve
     * to the namespace parent (the browser main process, no --type token)
     * instead of the zygote itself — that misread used to activate the
     * shim inside the zygote (pid=1) and crash Electron startup. For
     * zygote-forked renderers the same argv area is rewritten in place to
     * --type=renderer, which this scan then sees correctly. */
    if (g_argv && g_argv[0]) {
        if (strcasestr(base_name(g_argv[0]), "crashpad"))
            return 1;
        for (int i = 1; g_argv[i]; i++)
            if (token_is_helper_type(g_argv[i]))
                return 1;
    }
    FILE *fp = fopen("/proc/self/cmdline", "rb");
    if (!fp)
        return 0;
    char buf[16384];
    size_t n = fread(buf, 1, sizeof buf - 1, fp);
    fclose(fp);
    buf[n] = '\0';
    /* token 0: crashpad handler executables never activate */
    if (n > 0 && strcasestr(base_name(buf), "crashpad"))
        return 1;
    for (size_t i = 0; i < n;) {
        const char *tok = buf + i;
        size_t toklen = strlen(tok);
        if (toklen == 0)
            break;
        if (token_is_helper_type(tok))
            return 1;
        i += toklen + 1;
    }
    return 0;
}

static int process_is_target(void)
{
    if (argv_has_helper_token())
        return 0;
    const char *want = getenv("WAYDROVER_EXE");
    if (!want || want[0] == '\0')
        want = getenv("DROVER_EXE");
    if (!want || want[0] == '\0')
        return 1; /* manual LD_PRELOAD use: active outside helpers */
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n < 0)
        return 0;
    exe[n] = '\0';
    if (strcmp(exe, want) == 0)
        return 1;
    char *resolved = realpath(want, NULL);
    if (resolved) {
        int match = strcmp(exe, resolved) == 0;
        free(resolved);
        if (match)
            return 1;
    }
    return strcmp(base_name(exe), base_name(want)) == 0;
}

static int spawn_worker(void)
{
    pthread_t th;
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0)
        return -1;
    pthread_attr_setstacksize(&attr, (size_t)8 << 20);
    int rc = pthread_create(&th, &attr, worker_main, NULL);
    pthread_attr_destroy(&attr);
    if (rc == 0)
        pthread_detach(th);
    return rc;
}

/* ---------------- init ---------------- */

static void init_once(void)
{
    real_send_fn = (fn_send_t)dlsym(RTLD_NEXT, "send");
    real_sendto_fn = (fn_sendto_t)dlsym(RTLD_NEXT, "sendto");
    real_sendmsg_fn = (fn_sendmsg_t)dlsym(RTLD_NEXT, "sendmsg");
    real_sendmmsg_fn = (fn_sendmmsg_t)dlsym(RTLD_NEXT, "sendmmsg");
    real_getsockopt_fn = (fn_getsockopt_t)dlsym(RTLD_NEXT, "getsockopt");

    g_active = process_is_target();
    if (g_active) {
        char exe[PATH_MAX];
        ssize_t m = readlink("/proc/self/exe", exe, sizeof exe - 1);
        if (m < 0)
            snprintf(exe, sizeof exe, "?");
        else
            exe[m] = '\0';

        load_config();

        if (g_log_enabled) {
            g_log_fp = fopen(g_log_path, "a");
            if (!g_log_fp)
                g_log_enabled = 0;
        }
        log_line("--- waydrover.so loaded pid=%d trigger=%s config=%s packet=%s exe=%s ---",
                 (int)getpid(), g_trigger_first ? "first" : "74",
                 g_config_path, g_packet_path, exe);
        apply_proxy_env();

        if (spawn_worker() != 0) {
            /* Without the worker, maybe_rewrite() would wait forever.
             * Degrade to pass-through instead of hanging the client
             * (e.g. thread creation denied in a sandboxed renderer). */
            log_line("worker thread failed; shim deactivating");
            g_active = 0;
        }
    }
    g_shim_ready = 1;
}

static void ensure_init(void)
{
    pthread_once(&g_once, init_once);
}

static void atfork_child(void)
{
    /* Keep this handler to bare state resets: NO file I/O and NO thread
     * creation here. Chromium's zygote fork->exec window runs this handler
     * in the child between fork() and execve(), where fopen/pthread_create
     * crash the zygote ("Zygote process exited prematurely", verified
     * empirically with Vesktop/Electron). The child instead re-runs the
     * full lazy init — including the /proc/self/exe + argv gate check — on
     * its first hooked call. That covers fork-without-exec children
     * (Chromium renderers forked from the zygote): they re-check their own
     * --type=renderer argv and only then activate. */
    pthread_mutex_init(&g_sock_lock, NULL);
    pthread_mutex_init(&g_queue_lock, NULL);
    pthread_cond_init(&g_work_cond, NULL);
    pthread_mutex_init(&g_log_lock, NULL);
    g_once = PTHREAD_ONCE_INIT;
    g_sock_count = 0;
    g_queue_head = g_queue_tail = NULL;
    g_log_fp = NULL; /* inherited FILE* abandoned, never touched again */
    g_active = 0;
    g_shim_ready = 0;
}

__attribute__((constructor)) static void waydrover_init(int argc, char **argv)
{
    /* Minimal constructor: remember argv (glibc passes argc/argv/envp to
     * init functions) and register the fork handler only. No file I/O,
     * no threads, no config parsing — all of that (gated by
     * process_is_target()) happens lazily on the first hooked call via
     * ensure_init(), so preloading can never hang or slow app startup,
     * and helper processes that never send voice traffic stay inert.
     * argv is kept because /proc/self/cmdline is unreliable inside
     * Chromium's PID namespace (see argv_has_helper_token). */
    (void)argc;
    g_argv = argv;
    pthread_atfork(NULL, NULL, atfork_child);
}

/* ---------------- hooks ---------------- */

/* Diagnostic: in 74 mode, log the first datagram of a non-74 length seen
 * on each UDP socket, once per fd. This distinguishes "the client never
 * reached voice UDP" from "it sends a different packet size, so the 74
 * trigger never fires". Bounded (one line per fd); no effect on firing. */
static int g_observed_fds[256];
static int g_observed_count;

static void note_observed(int fd, size_t len,
                          const struct sockaddr *to, socklen_t tolen)
{
    if (g_trigger_first || !g_log_enabled)
        return;
    if (len == 0 || len == 74)
        return; /* 74 is a candidate and logs itself when it fires */
    pthread_mutex_lock(&g_sock_lock);
    for (int i = 0; i < g_observed_count; i++) {
        if (g_observed_fds[i] == fd) {
            pthread_mutex_unlock(&g_sock_lock);
            return;
        }
    }
    pthread_mutex_unlock(&g_sock_lock);

    const int is_udp = (sock_type_of(fd) == SOCK_DGRAM);
    pthread_mutex_lock(&g_sock_lock);
    int fresh = 1;
    for (int i = 0; i < g_observed_count; i++)
        if (g_observed_fds[i] == fd)
            fresh = 0;
    if (fresh && g_observed_count < (int)(sizeof g_observed_fds /
                                          sizeof g_observed_fds[0]))
        g_observed_fds[g_observed_count++] = fd;
    pthread_mutex_unlock(&g_sock_lock);
    if (!fresh || !is_udp)
        return;

    char dest[80];
    format_dest(to, tolen, dest, sizeof dest);
    log_line("udp: observed fd=%d len=%zu dest=%s trigger=74 "
             "(not 74: trick will not fire on this socket)",
             fd, len, dest);
}

static int candidate_and_first(int fd, size_t len,
                               const struct sockaddr *to, socklen_t tolen)
{
    if (!g_active)
        return 0;
    note_observed(fd, len, to, tolen);
    if (!len_is_candidate(len))
        return 0;
    if (g_trigger_first && dest_skippable(to, tolen))
        return 0;
    return mark_first_datagram(fd);
}

ssize_t send(int fd, const void *buf, size_t len, int flags)
{
    ensure_init();
    if (!real_send_fn) {
        errno = ENOSYS;
        return -1;
    }
    int saved = errno;
    if (candidate_and_first(fd, len, NULL, 0))
        maybe_rewrite(fd, NULL, 0, len);
    errno = saved;
    (void)buf;
    return real_send_fn(fd, buf, len, flags);
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags,
               const struct sockaddr *dest_addr, socklen_t addrlen)
{
    ensure_init();
    if (!real_sendto_fn) {
        errno = ENOSYS;
        return -1;
    }
    int saved = errno;
    if (candidate_and_first(fd, len, dest_addr, addrlen))
        maybe_rewrite(fd, dest_addr, addrlen, len);
    errno = saved;
    return real_sendto_fn(fd, buf, len, flags, dest_addr, addrlen);
}

static size_t msg_total_len(const struct msghdr *msg)
{
    size_t total = 0;
    for (int i = 0; i < (int)msg->msg_iovlen; i++)
        total += msg->msg_iov[i].iov_len;
    return total;
}

ssize_t sendmsg(int fd, const struct msghdr *msg, int flags)
{
    ensure_init();
    if (!real_sendmsg_fn) {
        errno = ENOSYS;
        return -1;
    }
    int saved = errno;
    if (msg) {
        size_t len = msg_total_len(msg);
        if (candidate_and_first(fd, len,
                                (const struct sockaddr *)msg->msg_name,
                                msg->msg_namelen))
            maybe_rewrite(fd, (const struct sockaddr *)msg->msg_name,
                           msg->msg_namelen, len);
    }
    errno = saved;
    return real_sendmsg_fn(fd, msg, flags);
}

int sendmmsg(int fd, struct mmsghdr *msgvec, unsigned int vlen, int flags)
{
    ensure_init();
    if (!real_sendmmsg_fn) {
        errno = ENOSYS;
        return -1;
    }
    int saved = errno;
    if (msgvec) {
        for (unsigned int i = 0; i < vlen; i++) {
            struct msghdr *msg = &msgvec[i].msg_hdr;
            size_t len = msg_total_len(msg);
            if (candidate_and_first(fd, len,
                                    (const struct sockaddr *)msg->msg_name,
                                    msg->msg_namelen)) {
                maybe_rewrite(fd, (const struct sockaddr *)msg->msg_name,
                               msg->msg_namelen, len);
                break;
            }
        }
    }
    errno = saved;
    return real_sendmmsg_fn(fd, msgvec, vlen, flags);
}
