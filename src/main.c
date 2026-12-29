/* fred: the local web interface, chats and projects. Everything stays on this
 * machine; the only connection it makes is to the engine beside it. */
#include "agent.h"
#include "files.h"
#include "util.h"
#include "voice.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_BODY (64u << 20)
#define MAX_CLIENTS 48

extern const char ui_html_start[], ui_html_end[], ui_css_start[], ui_css_end[], ui_js_start[], ui_js_end[];

static struct {
    char *data, *host, *port, *token; /* token is NULL when only this machine can connect */
    EngineConfig engine;
} cfg;
static int clients;

/* One reply at a time: the engine has one set of weights in one small memory. */
static pthread_mutex_t turn_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int stop_flag;
static pthread_mutex_t ask_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ask_cond = PTHREAD_COND_INITIALIZER;
static char ask_id[33];
static int ask_answer; /* 0 waiting, 1 allow, 2 refuse */
static pthread_mutex_t file_lock = PTHREAD_MUTEX_INITIALIZER;

static void random_hex(char *out, size_t bytes) {
    unsigned char r[32];
    if (bytes > sizeof r) bytes = sizeof r;
    if (getrandom(r, bytes, 0) != (ssize_t)bytes) { perror("getrandom"); exit(1); }
    for (size_t i = 0; i < bytes; i++) sprintf(out + i * 2, "%02x", r[i]);
}

/* ---- HTTP ---- */
typedef struct { int fd; char method[8], path[256]; char *query, *body; size_t body_n; char host[256]; char cookie[512]; int ours; } Req;

static int put(int fd, const void *d, size_t n) {
    const char *p = d;
    while (n) { ssize_t w = send(fd, p, n, MSG_NOSIGNAL); if (w < 0 && errno == EINTR) continue; if (w <= 0) return 0; p += w; n -= (size_t)w; }
    return 1;
}
static const char SAFE[] =
    "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nCache-Control: no-store\r\n"
    "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; media-src blob:; img-src 'self' data:; form-action 'none'; frame-ancestors 'none'; base-uri 'none'\r\n";
static void reply(int fd, int code, const char *type, const void *body, size_t n, const char *extra) {
    Buf h = { 0 };
    const char *w = code == 200 ? "OK" : code == 302 ? "Found" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : code == 409 ? "Conflict" : code == 413 ? "Too Large" : "Error";
    buf_fmt(&h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n%s%s\r\n", code, w, type, n, SAFE, extra ? extra : "");
    if (put(fd, h.s, h.n)) put(fd, body, n);
    buf_free(&h);
}
static void reply_json(int fd, int code, const Json *j) { Buf b = { 0 }; json_write(&b, j); reply(fd, code, "application/json", b.s, b.n, NULL); buf_free(&b); }
static void fail(int fd, int code, const char *msg) { Json *j = json_obj(); json_set_str(j, "error", msg); reply_json(fd, code, j); json_free(j); }
static void done(int fd) { reply(fd, 200, "application/json", "{\"ok\":true}", 11, NULL); }

static char *url_decode(const char *s, size_t n) {
    char *o = xmalloc(n + 1); size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) { char h[3] = { s[i + 1], s[i + 2], 0 }; o[k++] = (char)strtol(h, NULL, 16); i += 2; }
        else o[k++] = s[i] == '+' ? ' ' : s[i];
    }
    o[k] = 0;
    return o;
}
static char *param(const Req *r, const char *name) { /* never NULL */
    size_t nl = strlen(name);
    for (const char *p = r->query ? r->query : ""; *p;) {
        size_t n = strcspn(p, "&");
        if (n > nl && !strncmp(p, name, nl) && p[nl] == '=') return url_decode(p + nl + 1, n - nl - 1);
        p += n; if (*p) p++;
    }
    return xstrdup("");
}

