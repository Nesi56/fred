#ifndef FRED_UTIL_H
#define FRED_UTIL_H
#include <stddef.h>

/* Growable byte buffer, always NUL terminated once anything is added. */
typedef struct { char *s; size_t n, cap; } Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void buf_free(Buf *b);
char *buf_take(Buf *b); /* never NULL; caller frees */

void *xmalloc(size_t n); /* aborts when memory runs out */
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);

/* Whole file into memory, or NULL. Refuses files above max bytes. */
char *file_read(const char *path, size_t max, size_t *n);
/* Writes beside the target and renames, so a crash never leaves half a file. */
int file_write(const char *path, const void *data, size_t n);
int make_dirs(const char *path); /* mkdir -p */

