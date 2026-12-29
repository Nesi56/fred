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

