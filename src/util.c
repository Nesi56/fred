#include "util.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) { fputs("fred: out of memory\n", stderr); abort(); }
    return q;
}
void *xmalloc(size_t n) { return xrealloc(NULL, n); }
char *xstrndup(const char *s, size_t n) { char *p = xmalloc(n + 1); memcpy(p, s, n); p[n] = 0; return p; }
char *xstrdup(const char *s) { return xstrndup(s, strlen(s)); }

void buf_add(Buf *b, const void *p, size_t n) {
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2; b->s = xrealloc(b->s, b->cap); }
    if (n) memcpy(b->s + b->n, p, n);
    b->n += n; b->s[b->n] = 0;
}
void buf_str(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }
void buf_fmt(Buf *b, const char *fmt, ...) {
    va_list a, c;
    va_start(a, fmt); va_copy(c, a);
    int n = vsnprintf(NULL, 0, fmt, a);
    va_end(a);
    if (n > 0) { char *t = xmalloc((size_t)n + 1); vsnprintf(t, (size_t)n + 1, fmt, c); buf_add(b, t, (size_t)n); free(t); }
    va_end(c);
}
void buf_free(Buf *b) { free(b->s); memset(b, 0, sizeof *b); }
char *buf_take(Buf *b) { char *s = b->s ? b->s : xstrdup(""); memset(b, 0, sizeof *b); return s; }

char *file_read(const char *path, size_t max, size_t *n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (unsigned long long)st.st_size > max) { close(fd); return NULL; }
    Buf b = { 0 };
    char t[65536];
    ssize_t r;
    while ((r = read(fd, t, sizeof t)) > 0 && b.n + (size_t)r <= max) buf_add(&b, t, (size_t)r);
    close(fd);
    if (r) { buf_free(&b); return NULL; }
    if (n) *n = b.n;
    return buf_take(&b);
}

int file_write(const char *path, const void *data, size_t n) {
    Buf t = { 0 };
    struct stat st;
    mode_t mode = stat(path, &st) ? 0644 : st.st_mode & 0777; /* keep scripts executable */
    buf_fmt(&t, "%s.fred-XXXXXX", path);
    int fd = mkstemp(t.s), ok = fd >= 0;
    const char *p = data;
    size_t left = n;
    while (ok && left) {
        ssize_t w = write(fd, p, left);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) ok = 0; else { p += w; left -= (size_t)w; }
    }
    if (fd >= 0) { if (fchmod(fd, mode)) ok = 0; if (ok && fsync(fd)) ok = 0; if (close(fd)) ok = 0; }
    if (ok && rename(t.s, path)) ok = 0;
    if (!ok && fd >= 0) unlink(t.s);
    buf_free(&t);
    return ok;
}

int make_dirs(const char *path) {
    char *p = xstrdup(path);
    for (char *c = p + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
    mkdir(p, 0755);
    struct stat st;
    int ok = !stat(p, &st) && S_ISDIR(st.st_mode);
    free(p);
    return ok;
}

long long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
long long now_s(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return t.tv_sec; }

int run_capture(char *const argv[], const char *dir, int both, int ms, size_t max, Flag *stop, Buf *out) {
    int fd[2];
    if (pipe2(fd, O_CLOEXEC)) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return -1; }
    if (!pid) {
        setsid();
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0); dup2(fd[1], 1); dup2(both ? fd[1] : nul, 2);
        signal(SIGPIPE, SIG_DFL);
        if (dir && chdir(dir)) _exit(126);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fd[1]);
    long long end = now_ms() + ms;
    int why = 0, st = 0, reaped = 0;
    for (;;) {
        struct pollfd p = { fd[0], POLLIN, 0 };
        int r = poll(&p, 1, 100);
        if (r > 0) {
            char t[8192];
            ssize_t k = read(fd[0], t, sizeof t);
            if (k <= 0) break;
            if (out->n < max) buf_add(out, t, out->n + (size_t)k > max ? max - out->n : (size_t)k);
        } else if (waitpid(pid, &st, WNOHANG) == pid) { reaped = 1; break; } /* a background child still holds the pipe */
        if (stop && *stop) { why = -3; break; }
        if (now_ms() > end) { why = -2; break; }
    }
    close(fd[0]);
    while (!reaped && !why) { /* closed its output but may still be running */
        if (waitpid(pid, &st, WNOHANG) == pid) { reaped = 1; break; }
        if (stop && *stop) why = -3;
        else if (now_ms() > end) why = -2;
        else usleep(10000);
    }
    kill(-pid, SIGKILL); /* nothing it started outlives it */
    if (!reaped) waitpid(pid, &st, 0);
    if (why) return why;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

/* Inside the head, or as early as can be. Never before the doctype: a browser that finds
 * anything ahead of that lays the page out as in the nineties. */
size_t page_head(const char *html) {
    static const char *const AFTER[] = { "<head", "<html", "<!doctype" };
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(AFTER[i]);
        const char *p = html;
        while ((p = strcasestr(p, AFTER[i])) && isalnum((unsigned char)p[n])) p += n; /* <header> is not it */
        if (p && (p = strchr(p, '>'))) return (size_t)(p + 1 - html);
    }
    return 0;
}

size_t utf8_cut(const char *s, size_t n) {
    size_t l = strlen(s);
    if (l <= n) return l;
    while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return n;
}

/* ---- JSON ---- */
static Json *jnew(JType t) { Json *j = xmalloc(sizeof *j); memset(j, 0, sizeof *j); j->type = t; return j; }
void json_free(Json *j) {
    while (j) { Json *n = j->next; json_free(j->child); free(j->str); free(j->key); free(j); j = n; }
}
static const char *ws(const char *s) { while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++; return s; }

static int hex4(const char *s, unsigned *u) {
    *u = 0;
    for (int i = 0; i < 4; i++) {
        if (!isxdigit((unsigned char)s[i])) return 0;
        *u = *u * 16 + (unsigned)(isdigit((unsigned char)s[i]) ? s[i] - '0' : tolower((unsigned char)s[i]) - 'a' + 10);
    }
    return 1;
}
static void put_utf8(Buf *b, unsigned c) {
    char t[4]; size_t n;
    if (c < 0x80) { t[0] = (char)c; n = 1; }
    else if (c < 0x800) { t[0] = (char)(0xC0 | c >> 6); t[1] = (char)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { t[0] = (char)(0xE0 | c >> 12); t[1] = (char)(0x80 | (c >> 6 & 63)); t[2] = (char)(0x80 | (c & 63)); n = 3; }
    else { t[0] = (char)(0xF0 | c >> 18); t[1] = (char)(0x80 | (c >> 12 & 63)); t[2] = (char)(0x80 | (c >> 6 & 63)); t[3] = (char)(0x80 | (c & 63)); n = 4; }
    buf_add(b, t, n);
}
static const char *parse_str(const char *s, char **out) {
    Buf b = { 0 };
    buf_add(&b, "", 0);
    for (s++; *s && *s != '"';) {
        if (*s != '\\') { const char *e = s; while (*e && *e != '"' && *e != '\\') e++; buf_add(&b, s, (size_t)(e - s)); s = e; continue; }
        s++;
        switch (*s) {
        case 'n': buf_str(&b, "\n"); break;
        case 't': buf_str(&b, "\t"); break;
        case 'r': buf_str(&b, "\r"); break;
        case 'b': buf_str(&b, "\b"); break;
        case 'f': buf_str(&b, "\f"); break;
        case '"': case '\\': case '/': buf_add(&b, s, 1); break;
        case 'u': {
            unsigned u, v;
            if (!hex4(s + 1, &u)) goto bad;
            s += 4;
            if (u >= 0xD800 && u < 0xDC00 && s[1] == '\\' && s[2] == 'u' && hex4(s + 3, &v) && v >= 0xDC00 && v < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00); s += 6; }
            else if (u >= 0xD800 && u < 0xE000) u = 0xFFFD;
            if (u) put_utf8(&b, u);
            break;
        }
        default: goto bad;
        }
        s++;
    }
    if (*s != '"') goto bad;
    *out = buf_take(&b);
    return s + 1;
bad:
    buf_free(&b);
    return NULL;
}
static const char *parse_val(const char *s, Json **out, int depth) {
    s = ws(s);
    *out = NULL;
    if (depth > 64) return NULL;
    if (*s == '{' || *s == '[') {
        int obj = *s == '{';
        char close = obj ? '}' : ']';
        Json *j = jnew(obj ? J_OBJ : J_ARR), **tail = &j->child;
        s = ws(s + 1);
        if (*s == close) { *out = j; return s + 1; }
        for (;;) {
            char *key = NULL;
            Json *v = NULL;
            s = ws(s);
            if (obj) {
                if (*s != '"' || !(s = parse_str(s, &key))) { json_free(j); return NULL; }
                s = ws(s);
                if (*s++ != ':') { free(key); json_free(j); return NULL; }
            }
            s = parse_val(s, &v, depth + 1);
            if (!s) { free(key); json_free(j); return NULL; }
            v->key = key; *tail = v; tail = &v->next;
            s = ws(s);
            if (*s == ',') { s++; continue; }
            if (*s == close) { *out = j; return s + 1; }
            json_free(j);
            return NULL;
        }
    }
    if (*s == '"') { Json *j = jnew(J_STR); s = parse_str(s, &j->str); if (!s) { json_free(j); return NULL; } *out = j; return s; }
    if (!strncmp(s, "true", 4)) { *out = jnew(J_BOOL); (*out)->num = 1; return s + 4; }
    if (!strncmp(s, "false", 5)) { *out = jnew(J_BOOL); return s + 5; }
    if (!strncmp(s, "null", 4)) { *out = jnew(J_NULL); return s + 4; }
    if (*s == '-' || isdigit((unsigned char)*s)) {
        char *e;
        double d = strtod(s, &e);
        if (e == s) return NULL;
        *out = jnew(J_NUM); (*out)->num = d;
        return e;
    }
    return NULL;
}
Json *json_parse(const char *s) {
    Json *j = NULL;
    const char *e = s ? parse_val(s, &j, 0) : NULL;
    if (!e) return NULL;
    if (*ws(e)) { json_free(j); return NULL; }
    return j;
}
Json *json_get(const Json *o, const char *key) {
    if (!o || o->type != J_OBJ) return NULL;
    for (Json *c = o->child; c; c = c->next) if (!strcmp(c->key, key)) return c;
    return NULL;
}
const char *json_str(const Json *o, const char *key, const char *fb) { Json *j = json_get(o, key); return j && j->type == J_STR ? j->str : fb; }
double json_num(const Json *o, const char *key, double fb) {
    Json *j = json_get(o, key);
    if (j && j->type == J_STR && *j->str) { char *e; double d = strtod(j->str, &e); if (!*e) return d; } /* models quote numbers */
    return j && j->type == J_NUM ? j->num : fb;
}
int json_true(const Json *o, const char *key) { Json *j = json_get(o, key); return j && j->type == J_BOOL && j->num != 0; }

void json_quote(Buf *b, const char *s) {
    buf_str(b, "\"");
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p == '"' || *p == '\\') { char t[2] = { '\\', (char)*p++ }; buf_add(b, t, 2); }
        else if (*p == '\n') { buf_str(b, "\\n"); p++; }
        else if (*p == '\t') { buf_str(b, "\\t"); p++; }
        else if (*p < 0x20 || *p == 0x7F) buf_fmt(b, "\\u%04x", *p++);
        else if (*p < 0x80) buf_add(b, p++, 1);
        else {
            int n = *p >= 0xC2 && *p < 0xE0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : *p >= 0xF0 && *p < 0xF5 ? 4 : 0, ok = n > 0;
            for (int i = 1; i < n && ok; i++) ok = (p[i] & 0xC0) == 0x80;
            if (ok && n == 3) ok = !(p[0] == 0xE0 && p[1] < 0xA0) && !(p[0] == 0xED && p[1] >= 0xA0);
            if (ok && n == 4) ok = !(p[0] == 0xF0 && p[1] < 0x90) && !(p[0] == 0xF4 && p[1] >= 0x90);
            if (ok) { buf_add(b, p, (size_t)n); p += n; } else { buf_str(b, "\xEF\xBF\xBD"); p++; }
        }
    }
    buf_str(b, "\"");
}
void json_write(Buf *b, const Json *j) {
    if (!j) { buf_str(b, "null"); return; }
    switch (j->type) {
    case J_NULL: buf_str(b, "null"); break;
    case J_BOOL: buf_str(b, j->num != 0 ? "true" : "false"); break;
    case J_NUM: if (j->num == floor(j->num) && fabs(j->num) < 1e15) buf_fmt(b, "%.0f", j->num); else buf_fmt(b, "%.10g", j->num); break;
    case J_STR: json_quote(b, j->str); break;
    default:
        buf_str(b, j->type == J_OBJ ? "{" : "[");
        for (Json *c = j->child; c; c = c->next) {
            if (c != j->child) buf_str(b, ",");
            if (j->type == J_OBJ) { json_quote(b, c->key); buf_str(b, ":"); }
            json_write(b, c);
        }
        buf_str(b, j->type == J_OBJ ? "}" : "]");
    }
}
Json *json_obj(void) { return jnew(J_OBJ); }
Json *json_arr(void) { return jnew(J_ARR); }
Json *json_new_str(const char *s) { Json *j = jnew(J_STR); j->str = xstrdup(s); return j; }
void json_push(Json *a, Json *v) { Json **t = &a->child; while (*t) t = &(*t)->next; *t = v; }
void json_drop(Json *o, const char *key) {
    for (Json **t = &o->child; *t; t = &(*t)->next) if (!strcmp((*t)->key, key)) { Json *old = *t; *t = old->next; old->next = NULL; json_free(old); return; }
}
void json_set(Json *o, const char *key, Json *v) {
    json_drop(o, key);
    free(v->key);
    v->key = xstrdup(key);
    json_push(o, v);
}
void json_set_str(Json *o, const char *key, const char *s) { json_set(o, key, json_new_str(s)); }
void json_set_num(Json *o, const char *key, double n) { Json *j = jnew(J_NUM); j->num = n; json_set(o, key, j); }
Json *json_copy(const Json *j) {
    if (!j) return NULL;
    Json *c = jnew(j->type);
    c->num = j->num;
    if (j->str) c->str = xstrdup(j->str);
    if (j->key) c->key = xstrdup(j->key);
    Json **t = &c->child;
    for (Json *k = j->child; k; k = k->next) { *t = json_copy(k); t = &(*t)->next; }
    return c;
}
