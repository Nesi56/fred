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

static long long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

