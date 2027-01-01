#ifndef FRED_UTIL_H
#define FRED_UTIL_H
#include <stddef.h>

typedef _Atomic int Flag; /* set by one thread, watched by another */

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

/* Runs argv without a shell and captures output (stdout, and stderr if both).
 * Stops it after ms or when *stop becomes non-zero. Returns the exit status,
 * -1 if it could not start, -2 on timeout, -3 when stopped. */
int run_capture(char *const argv[], const char *dir, int both, int ms, size_t max, Flag *stop, Buf *out);

long long now_ms(void); /* a clock that is never set back */
long long now_s(void);  /* to compare with the times of files: time() can be a few ms behind those */

size_t page_head(const char *html); /* where something can go in before all of a page's own */
size_t utf8_cut(const char *s, size_t n); /* largest cut <= n that splits no character */

/* ---- JSON ---- */
typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;
typedef struct Json {
    JType type;
    double num;           /* also 0/1 for booleans */
    char *str;
    char *key;            /* name inside an object */
    struct Json *child, *next;
} Json;
Json *json_parse(const char *s); /* NULL if malformed */
void json_free(Json *j);
Json *json_get(const Json *o, const char *key);
const char *json_str(const Json *o, const char *key, const char *fallback);
double json_num(const Json *o, const char *key, double fallback);
int json_true(const Json *o, const char *key);
void json_write(Buf *b, const Json *j);
void json_quote(Buf *b, const char *s); /* fixes invalid UTF-8 on the way */

Json *json_obj(void);
Json *json_arr(void);
void json_set(Json *o, const char *key, Json *v); /* takes v, replaces */
void json_set_str(Json *o, const char *key, const char *s);
void json_set_num(Json *o, const char *key, double n);
void json_drop(Json *o, const char *key);         /* takes it out, if it is there */
void json_push(Json *a, Json *v);
Json *json_new_str(const char *s);
Json *json_copy(const Json *j);
#endif
