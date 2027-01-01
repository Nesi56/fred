#include "weights.h"
#include "num.h"
#include "team.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

char load_error[200];

/* ---- a file's table of contents: one line of JSON with a name, sizes and places for each tensor ---- */
static const char *skip(const char *p) { /* past one value */
    int depth = 0;
    do {
        while (*p == ' ' || *p == ',' || *p == ':') p++;
        if (*p == '"') { for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++; if (*p) p++; }
        else if (*p == '{' || *p == '[') { depth++; p++; }
        else if (*p == '}' || *p == ']') { depth--; p++; }
        else if (!*p) return p;
        else while (*p && !strchr(",:}] ", *p)) p++;
    } while (depth > 0);
    return p;
}
static const char *open_text(const char *p, Str *s) { /* a string without escapes */
    while (*p == ' ' || *p == ',' || *p == ':') p++;
    if (*p != '"') { *s = (Str){ "", 0 }; return p; }
    const char *e = strchr(++p, '"');
    if (!e) e = p + strlen(p);
    *s = (Str){ p, (int)(e - p) };
    return *e ? e + 1 : e;
}
static int is(Str s, const char *t) { return (size_t)s.n == strlen(t) && !memcmp(s.s, t, (size_t)s.n); }
/* Calls each(ctx, key, value) for every member of the object at p, and returns what follows it. */
static const char *members(const char *p, void (*each)(void *, Str, const char *), void *ctx) {
    while (*p == ' ' || *p == ':' || *p == ',') p++;
    if (*p != '{') return skip(p);
    for (p++; ; ) {
        while (*p == ' ' || *p == ',') p++;
        if (*p != '"') return *p ? p + 1 : p;
        Str key;
        p = open_text(p, &key);
        while (*p == ' ' || *p == ':') p++;
        each(ctx, key, p);
        p = skip(p);
    }
}
static void place(void *ctx, Str key, const char *v) { if (is(key, "offset")) *(uint64_t *)ctx = strtoull(v, NULL, 10); }
static void field(void *ctx, Str key, const char *v) {
    Entry *e = ctx;
    Str s;
    if (is(key, "code")) {
        static const struct { const char *name; int bits; } CODES[] = { { "tvq3", 6 }, { "tvq2p5", 5 }, { "tvq2", 4 }, { "tvq1p5_2d", 3 }, { "tvq4", 8 } };
        open_text(v, &s);
        e->bits = -1;
        for (int i = 0; i < 5; i++) if (is(s, CODES[i].name)) e->bits = CODES[i].bits;
    }
    else if (is(key, "shape")) { e->rows = (int)strtol(v + 1, (char **)&v, 10); e->cols = 1; while (*v == ',' || *v == ' ') { v++; if (*v != ' ') e->cols *= (int)strtol(v, (char **)&v, 10); } }
    else if (is(key, "unit")) e->unit = strtof(v, NULL);
    else if (is(key, "packed") || is(key, "data") || is(key, "u8")) members(v, place, &e->data);
    else if (is(key, "codebook")) members(v, place, &e->book);
    else if (is(key, "s_row") || is(key, "scale")) members(v, place, &e->scale);
    else if (is(key, "sign_in")) open_text(v, &e->sign);
    else if (is(key, "perm_in")) open_text(v, &e->perm);
}
typedef struct { File *f; int cap; const char *tensors; } Reading;
static void tensor(void *ctx, Str key, const char *v) {
    Reading *r = ctx;
    if (r->f->n == r->cap) r->f->e = realloc(r->f->e, sizeof(Entry) * (size_t)(r->cap = r->cap * 2 + 1024));
    Entry *e = &r->f->e[r->f->n++];
    memset(e, 0, sizeof *e);
    e->name = key;
    members(v, field, e);
    e->data += r->f->base; e->book += r->f->base; e->scale += r->f->base;
}
static void section(void *ctx, Str key, const char *v) { if (is(key, "tensors")) members(v, tensor, ctx); }
static int by_name(const void *a, const void *b) {
    const Str *x = &((const Entry *)a)->name, *y = &((const Entry *)b)->name;
    int c = memcmp(x->s, y->s, (size_t)(x->n < y->n ? x->n : y->n));
    return c ? c : x->n - y->n;
}
int file_get(const File *f, uint64_t at, void *to, size_t n) {
    for (char *p = to; n; ) {
        ssize_t r = pread(f->fd, p, n, (off_t)at);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r; at += (uint64_t)r; n -= (size_t)r;
    }
    return 0;
}
int file_open(File *f, const char *path) {
    unsigned char h[16];
    memset(f, 0, sizeof *f);
    if ((f->fd = open(path, O_RDONLY | O_CLOEXEC)) < 0) { snprintf(load_error, sizeof load_error, "cannot open %s", path); return -1; }
    uint64_t n = 0;
    if (!file_get(f, 0, h, 16) && !memcmp(h, "TARKH001", 8)) memcpy(&n, h + 8, 8);
    if (!n || n > 1u << 28 || !(f->head = malloc(n + 1)) || file_get(f, 16, f->head, n)) { snprintf(load_error, sizeof load_error, "%s is not a model file", path); return -1; }
    f->head[n] = 0;
    f->base = (16 + n + 63) & ~63ull;
    Reading r = { f, 0, NULL };
    members(f->head, section, &r);
    qsort(f->e, (size_t)f->n, sizeof(Entry), by_name);
    return f->n ? 0 : -1;
}
static const Entry *find(const File *f, const char *name, va_list a) {
    char s[256];
    Entry k = { .name = { s, vsnprintf(s, sizeof s, name, a) } };
    return bsearch(&k, f->e, (size_t)f->n, sizeof(Entry), by_name);
}
const Entry *file_find(const File *f, const char *name, ...) { va_list a; va_start(a, name); const Entry *e = find(f, name, a); va_end(a); return e; }
static const Entry *find_str(const File *f, Str s) { Entry k = { .name = s }; return s.n ? bsearch(&k, f->e, (size_t)f->n, sizeof(Entry), by_name) : NULL; }

typedef struct { const char *want; uint64_t at; size_t n; } Part;
static void part_size(void *ctx, Str key, const char *v) { Part *p = ctx; if (is(key, "offset")) p->at = strtoull(v, NULL, 10); if (is(key, "nbytes")) p->n = strtoull(v, NULL, 10); }
static void part_name(void *ctx, Str key, const char *v) { if (is(key, ((Part *)ctx)->want)) members(v, part_size, ctx); }
static void part_list(void *ctx, Str key, const char *v) { if (is(key, "files")) members(v, part_name, ctx); }
uint64_t file_part(const File *f, const char *name, size_t *n) { Part p = { name, 0, 0 }; members(f->head, part_list, &p); *n = p.n; return p.at + f->base; }

/* ---- memory ---- */
static uint8_t *reserve(size_t n) { /* takes real memory only where it is used */
    uint8_t *p = mmap(NULL, n + (2u << 20), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) { fprintf(stderr, "fred-engine: out of memory\n"); exit(1); }
    p = (uint8_t *)(((uintptr_t)p + (2u << 20) - 1) & ~(uintptr_t)((2u << 20) - 1));
    madvise(p, n, MADV_HUGEPAGE);
    return p;
}
void *keep(size_t n) {
    static uint8_t *at;
    static size_t left;
    n = (n + 63) & ~(size_t)63;
    if (n > 8u << 20) return reserve(n);
    if (n > left) at = reserve(left = 64u << 20);
    left -= n; at += n;
    return at - n;
}
double memory_free(void) {
    char s[512];
    double kb = 0;
    int fd = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, s, sizeof s - 1);
    if (fd >= 0) close(fd);
    if (n > 0) { s[n] = 0; const char *p = strstr(s, "MemAvailable:"); if (p) kb = strtod(p + 13, NULL); }
    return kb * 1024;
}

/* ---- the parts that every token needs ---- */
#define PIECE 4096 /* rows read at a time */
typedef struct { uint8_t *to; uint64_t at; int rows, cols, bits; } Piece;
static Piece *pieces;
static int n_pieces, cap_pieces;
static const File *piece_file;
static _Atomic int failed;

static void missing(const char *name, va_list a) {
    char s[160];
    if (!load_error[0]) { vsnprintf(s, sizeof s, name, a); snprintf(load_error, sizeof load_error, "the model file lacks %s", s); }
    failed = 1;
}
static float *scales(const File *f, uint64_t at, int n, float unit, float *out) {
    uint16_t *h = malloc((size_t)n * 2);
    if (file_get(f, at, h, (size_t)n * 2)) failed = 1;
    else for (int i = 0; i < n; i++) out[i] = half_to_float(h[i]) * unit;
    free(h);
    return out;
}
static const void *shared(const File *f, Str name, size_t n) { /* the signs and orders that several matrices share are kept once */
    static struct { Str name; void *p; } *seen;
    static int count;
    const Entry *e = find_str(f, name);
    if (!e) return NULL;
    for (int i = 0; i < count; i++) if (seen[i].name.s == e->name.s) return seen[i].p;
    if (!(count & 255)) seen = realloc(seen, sizeof *seen * (size_t)(count + 256));
    void *p = keep(n);
    if (file_get(f, e->data, p, n)) failed = 1;
    seen[count].name = e->name; seen[count++].p = p;
    return p;
}
void load_mat(const File *f, Mat *m, const char *name, ...) {
    va_list a, b;
    va_start(a, name); va_copy(b, a);
    const Entry *e = find(f, name, a);
    if (!e || e->bits < 3 || e->rows % BAND || e->cols % 256) { missing(name, b); va_end(b); va_end(a); return; }
    va_end(b); va_end(a);
    int8_t book[BOOK];
    int16_t *bk = keep(sizeof(int16_t) * BOOK);
    if (file_get(f, e->book, book, (size_t)book_bytes(e->bits))) failed = 1;
    mat_book(book, e->bits, bk);
    uint8_t *code = keep(mat_bytes(e->rows, e->cols, e->bits));
    *m = (Mat){ e->rows, e->cols, e->bits, code, bk, scales(f, e->scale, e->rows, e->unit, keep((size_t)e->rows * 4)), shared(f, e->sign, (size_t)e->cols / 8), shared(f, e->perm, (size_t)e->cols * 2) };
    if (!m->sign || !m->perm) { failed = 1; snprintf(load_error, sizeof load_error, "the model file has no order for %.*s", e->name.n, e->name.s); }
    piece_file = f;
    for (int r = 0; r < e->rows; r += PIECE) {
        if (n_pieces == cap_pieces) pieces = realloc(pieces, sizeof(Piece) * (size_t)(cap_pieces = cap_pieces * 2 + 256));
        size_t skip_ = mat_bytes(r, e->cols, e->bits);
        pieces[n_pieces++] = (Piece){ code + skip_, e->data + skip_, e->rows - r < PIECE ? e->rows - r : PIECE, e->cols, e->bits };
    }
}
uint16_t *load_exact(const File *f, int n, const char *name, ...) {
    va_list a, b;
    va_start(a, name); va_copy(b, a);
    const Entry *e = find(f, name, a);
    uint16_t *p = keep((size_t)n * 2);
    if (!e || e->bits || e->rows * e->cols != n || file_get(f, e->data, p, (size_t)n * 2)) missing(name, b);
    va_end(b); va_end(a);
    return p;
}
float *load_floats(const File *f, int n, float add, const char *name, ...) {
    va_list a, b;
    va_start(a, name); va_copy(b, a);
    const Entry *e = find(f, name, a);
    uint16_t *h = malloc((size_t)n * 2);
    float *p = keep((size_t)n * 4);
    if (!e || e->bits || e->rows * e->cols != n || file_get(f, e->data, h, (size_t)n * 2)) missing(name, b);
    else for (int i = 0; i < n; i++) { union { uint32_t u; float f; } v = { (uint32_t)h[i] << 16 }; p[i] = v.f + add; }
    free(h);
    va_end(b); va_end(a);
    return p;
}
static void load_piece(void *arg, int i, int me) {
    (void)arg; (void)me;
    Piece *p = &pieces[i];
    size_t n = mat_bytes(p->rows, p->cols, p->bits);
    uint8_t *raw = malloc(n);
    if (!raw || file_get(piece_file, p->at, raw, n)) failed = 1;
    else mat_repack(raw, p->rows, p->cols, p->bits, 0, 0, p->rows, p->to);
    free(raw);
}
int load_all(void) {
    if (!failed) team_run(load_piece, NULL, n_pieces);
    free(pieces);
    pieces = NULL; n_pieces = cap_pieces = 0;
    if (failed && !load_error[0]) snprintf(load_error, sizeof load_error, "the model file could not be read");
    return failed ? -1 : 0;
}

/* ---- the experts ----
 * All of them take 7 to 10 GB, and half of the work is done by an eighth of them. As many as the memory allows stay
 * here, the ones that are used most. The others are read when a token needs them, while the ones that are here work.
 * A file holds them in two kinds, a finer one for those that its makers saw at work most. */
#define UP_ROWS 1024 /* gates in the first half, values in the second */
#define UP_COLS DIM
#define DOWN_ROWS DIM
#define DOWN_COLS 512
#define COUNT (LAYERS * EXPERTS)
#define READERS 4
#define AHEAD 16     /* experts that may wait in memory for their turn before more are read */

typedef struct { uint64_t at; uint32_t bytes, down, book[2], scale[2]; float unit[2]; uint8_t kind; } Home;
typedef struct { int bits; size_t up, codes, size; uint8_t *base; int *who; int n, *idle, n_idle, *gone, n_gone; } Kind; /* idle: slots with memory, gone: without */
enum { AWAY, ASKED, COMING, HERE };

static Home home[COUNT];
static Kind kind[2];
static struct { const uint8_t *sign[2]; const uint16_t *perm[2]; } turned_by[LAYERS];
static _Atomic(uint8_t *) spot[COUNT]; /* where it is, once it is here */
static uint8_t state[COUNT];
static uint16_t pins[COUNT];
static int slot_of[COUNT];
static float use[COUNT], step = 1;
static int asked[COUNT], n_asked, hinted[COUNT], n_hinted;
static int waiting_turn;               /* fetched for this layer and not used yet */
static uint8_t fetched[COUNT];
static double held, limit, fixed_limit, all_bytes;
static long long hits, misses;
static int direct_fd = -1;
static const File *store_file;
static char *usage_path;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t news = PTHREAD_COND_INITIALIZER;

static void give_back(Kind *k, int s) { madvise(k->base + k->size * (size_t)s, k->size, MADV_DONTNEED); k->gone[k->n_gone++] = s; held -= (double)k->size; }
static int least(const Kind *k) { /* the slot whose expert is used least, or -1 */
    int best = -1;
    float low = INFINITY;
    for (int s = 0; s < k->n; s++) { int id = k->who[s]; if (id >= 0 && state[id] == HERE && !pins[id] && use[id] < low) { low = use[id]; best = s; } }
    return best;
}
static void send_away(Kind *k, int s) { int id = k->who[s]; atomic_store(&spot[id], NULL); state[id] = AWAY; k->who[s] = -1; }
static int find_slot(int id) { /* with the lock held; -1 if every expert here is at work */
    Kind *k = &kind[home[id].kind], *o = &kind[!home[id].kind];
    if (k->n_idle) return k->idle[--k->n_idle];
    while (held + (double)k->size > limit) {
        int s = least(k), t = least(o);
        if (s < 0 && t < 0) return -1;
        if (s >= 0 && (t < 0 || use[o->who[t]] * 1.3f >= use[k->who[s]])) { send_away(k, s); return s; }
        send_away(o, t); give_back(o, t);
    }
    held += (double)k->size;
    return k->n_gone ? k->gone[--k->n_gone] : k->n++;
}
static int fetch(int id, int s, uint8_t *raw) {
    const Home *h = &home[id];
    Kind *k = &kind[h->kind];
    uint8_t *to = k->base + k->size * (size_t)s;
    uint64_t from = h->at & ~4095ull;
    size_t n = (size_t)(((h->at + h->bytes + 4095) & ~4095ull) - from), got = 0;
    while (got < n) {
        ssize_t r = pread(direct_fd, raw + got, n - got, (off_t)(from + got));
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && errno == EINVAL && !got && direct_fd != store_file->fd) { direct_fd = store_file->fd; continue; } /* not every disk can be read past the cache */
        if (r <= 0) break;
        got += (size_t)r;
    }
    if (got < h->at - from + h->bytes) return -1;
    const uint8_t *d = raw + (h->at - from);
    mat_repack(d, UP_ROWS, UP_COLS, k->bits, 1, 0, UP_ROWS, to); /* gates and values side by side */
    mat_repack(d + h->down, DOWN_ROWS, DOWN_COLS, k->bits, 0, 0, DOWN_ROWS, to + k->up);
    float *sc = (float *)(to + k->codes);
    int16_t *bk = (int16_t *)(sc + UP_ROWS + DOWN_ROWS);
    for (int i = 0; i < 2; i++) {
        const uint16_t *q = (const uint16_t *)(d + h->scale[i]);
        int rows = i ? DOWN_ROWS : UP_ROWS;
        for (int r = 0; r < rows; r++) sc[r] = half_to_float(q[mat_row(rows, !i, r)]) * h->unit[i];
        sc += rows;
        mat_book((const int8_t *)d + h->book[i], k->bits, bk + BOOK * i);
    }
    return 0;
}
static int favourite(void) { /* the expert that should come next while nothing is asked for */
    int best = -1;
    float top = -1;
    for (int i = 0; i < COUNT; i++) if (state[i] == AWAY && use[i] > top && held + (double)kind[home[i].kind].size <= limit) { top = use[i]; best = i; }
    return best;
}
static void *reader(void *arg) {
    size_t room = kind[0].size > kind[1].size ? kind[0].size : kind[1].size;
    uint8_t *raw = aligned_alloc(4096, room + 8192 + 4096 - room % 4096);
    (void)arg;
    pthread_mutex_lock(&lock);
    for (;;) {
        int id = -1, s = -1;
        if (n_asked && waiting_turn < AHEAD) { id = asked[0]; if ((s = find_slot(id)) >= 0) memmove(asked, asked + 1, sizeof *asked * (size_t)--n_asked); }
        else if (!n_asked && n_hinted) { id = hinted[--n_hinted]; if (state[id] != AWAY || (s = find_slot(id)) < 0) continue; }
        else if (!n_asked && (id = favourite()) >= 0) s = find_slot(id);
        if (s < 0) { pthread_cond_wait(&news, &lock); continue; }
        Kind *k = &kind[home[id].kind];
        int wanted = state[id] == ASKED;
        state[id] = COMING;
        k->who[s] = id;
        waiting_turn += wanted;
        fetched[id] = (uint8_t)wanted;
        pthread_mutex_unlock(&lock);
        int bad = fetch(id, s, raw);
        pthread_mutex_lock(&lock);
        if (bad) { fprintf(stderr, "fred-engine: the model file can no longer be read\n"); exit(1); }
        state[id] = HERE; slot_of[id] = s;
        atomic_store_explicit(&spot[id], k->base + k->size * (size_t)s, memory_order_release);
    }
    return NULL;
}
void store_want(int layer, const uint16_t *uses) {
    int ask = 0;
    pthread_mutex_lock(&lock);
    if (!layer && (step *= 1.0002f) > 1e6f) { for (int i = 0; i < COUNT; i++) use[i] /= step; step = 1; } /* what is long ago counts less */
    for (int e = 0; e < EXPERTS; e++) {
        int id = layer * EXPERTS + e;
        if (!uses[e]) continue;
        use[id] += step * uses[e];
        pins[id]++;
        if (state[id] == HERE) { hits++; continue; }
        misses++;
        if (state[id] == AWAY) { state[id] = ASKED; asked[n_asked++] = id; ask = 1; }
    }
    if (ask) pthread_cond_broadcast(&news);
    pthread_mutex_unlock(&lock);
}
int store_get(int layer, int expert, Mat *up, Mat *down) {
    int id = layer * EXPERTS + expert;
    const uint8_t *p = atomic_load_explicit(&spot[id], memory_order_acquire);
    if (!p) return 0;
    const Kind *k = &kind[home[id].kind];
    const float *sc = (const float *)(p + k->codes);
    const int16_t *bk = (const int16_t *)(sc + UP_ROWS + DOWN_ROWS);
    *up = (Mat){ UP_ROWS, UP_COLS, k->bits, p, bk, sc, turned_by[layer].sign[0], turned_by[layer].perm[0] };
    *down = (Mat){ DOWN_ROWS, DOWN_COLS, k->bits, p + k->up, bk + BOOK, sc + UP_ROWS, turned_by[layer].sign[1], turned_by[layer].perm[1] };
    return 1;
}
int store_bits(int layer, int expert) { return kind[home[layer * EXPERTS + expert].kind].bits; }
void store_done(int layer, int expert) {
    int id = layer * EXPERTS + expert;
    pthread_mutex_lock(&lock);
    pins[id]--;
    if (fetched[id]) { fetched[id] = 0; waiting_turn--; }
    if (n_asked) pthread_cond_signal(&news);
    pthread_mutex_unlock(&lock);
}
void store_hint(int layer, const uint16_t *experts, int n) {
    pthread_mutex_lock(&lock);
    n_hinted = 0;
    for (int i = 0; i < n; i++) { int id = layer * EXPERTS + experts[i]; if (state[id] == AWAY) hinted[n_hinted++] = id; }
    if (n_hinted) pthread_cond_signal(&news);
    pthread_mutex_unlock(&lock);
}
#define SPARE 1.2e9 /* what other programs and the chats may need */
static void *watch(void *arg) { /* gives memory back when other programs need it, and takes more when they are closed */
    (void)arg;
    for (;; sleep(2)) {
        double room = memory_free();
        pthread_mutex_lock(&lock);
        if (!fixed_limit) {
            if (room < SPARE * 0.7) limit = held - (SPARE - room);
            else if (room > SPARE * 1.3) limit = held + (room - SPARE);
            if (limit < 1e9) limit = 1e9;
            if (limit > all_bytes) limit = all_bytes;
            for (int i = 0; i < 2; i++) while (held > limit && kind[i].n_idle) give_back(&kind[i], kind[i].idle[--kind[i].n_idle]);
            while (held > limit) {
                int a = least(&kind[0]), b = least(&kind[1]), i = a < 0 || (b >= 0 && use[kind[1].who[b]] < use[kind[0].who[a]]);
                if ((i ? b : a) < 0) break;
                send_away(&kind[i], i ? b : a); give_back(&kind[i], i ? b : a);
            }
            if (held + 2e6 < limit) pthread_cond_broadcast(&news);
        }
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}
void store_save(void) {
    if (!usage_path) return;
    float *u = malloc(sizeof use);
    pthread_mutex_lock(&lock);
    for (int i = 0; i < COUNT; i++) u[i] = use[i] / step;
    pthread_mutex_unlock(&lock);
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s.new", usage_path);
    FILE *o = fopen(tmp, "wb");
    if (o) { size_t n = fwrite(u, sizeof *u, COUNT, o); if (!fclose(o) && n == COUNT) rename(tmp, usage_path); }
    free(u);
}
void store_info(StoreInfo *i, float *uses) {
    pthread_mutex_lock(&lock);
    *i = (StoreInfo){ held, limit, all_bytes, hits, misses, 0 };
    for (int id = 0; id < COUNT; id++) { i->here += state[id] == HERE; if (uses) uses[id] = use[id] / step; }
    pthread_mutex_unlock(&lock);
}
int store_open(const File *f, const char *usage, double most) {
    int count[2] = { 0 }, bits[2] = { 0 }; /* the finer kind first */
    for (int id = 0; id < COUNT; id++) {
        const Entry *e = file_find(f, "model.language_model.layers.%d.mlp.experts.%d.gate_up", id / EXPERTS, id % EXPERTS);
        int b = e ? e->bits : 0;
        if (b > bits[0]) { if (bits[0]) bits[1] = bits[0]; bits[0] = b; } else if (b < bits[0]) bits[1] = b;
    }
    for (int id = 0; id < COUNT; id++) {
        const Entry *e[2];
        for (int i = 0; i < 2; i++) {
            e[i] = file_find(f, "model.language_model.layers.%d.mlp.experts.%d.%s", id / EXPERTS, id % EXPERTS, i ? "down" : "gate_up");
            if (!e[i] || e[i]->bits < 3 || (e[i]->bits != bits[0] && e[i]->bits != bits[1]) || e[i]->bits != e[0]->bits || e[i]->rows != (i ? DOWN_ROWS : UP_ROWS) || e[i]->cols != (i ? DOWN_COLS : UP_COLS) || e[i]->data < e[0]->data) {
                snprintf(load_error, sizeof load_error, "the model file lacks expert %d of layer %d in a form that Fred can read", id % EXPERTS, id / EXPERTS);
                return -1;
            }
        }
        Home *h = &home[id];
        h->kind = e[0]->bits != bits[0];
        h->at = e[0]->data;
        for (int i = 0; i < 2; i++) { h->book[i] = (uint32_t)(e[i]->book - h->at); h->scale[i] = (uint32_t)(e[i]->scale - h->at); h->unit[i] = e[i]->unit; }
        h->down = (uint32_t)(e[1]->data - h->at);
        h->bytes = h->scale[1] + DOWN_ROWS * 2;
        if (h->bytes > 1700000) { snprintf(load_error, sizeof load_error, "the experts are not kept in one piece in this file"); return -1; }
        count[h->kind]++;
        if (id % EXPERTS == 0) {
            int l = id / EXPERTS;
            turned_by[l].sign[0] = shared(f, e[0]->sign, UP_COLS / 8); turned_by[l].perm[0] = shared(f, e[0]->perm, UP_COLS * 2);
            turned_by[l].sign[1] = shared(f, e[1]->sign, DOWN_COLS / 8); turned_by[l].perm[1] = shared(f, e[1]->perm, DOWN_COLS * 2);
            if (!turned_by[l].sign[0] || !turned_by[l].perm[0] || !turned_by[l].sign[1] || !turned_by[l].perm[1]) return -1;
        }
        use[id] = h->kind ? 0 : 1;
    }
    for (int i = 0; i < 2; i++) {
        Kind *k = &kind[i];
        k->bits = bits[i] ? bits[i] : bits[0];
        k->up = mat_bytes(UP_ROWS, UP_COLS, k->bits);
        k->codes = k->up + mat_bytes(DOWN_ROWS, DOWN_COLS, k->bits);
        k->size = (k->codes + (UP_ROWS + DOWN_ROWS) * 4 + 512 + 4095) & ~(size_t)4095;
        all_bytes += (double)k->size * count[i];
        k->base = reserve(k->size * (size_t)(count[i] + 1));
        k->who = malloc(sizeof(int) * (size_t)(count[i] + 1)); k->idle = malloc(sizeof(int) * (size_t)(count[i] + 1)); k->gone = malloc(sizeof(int) * (size_t)(count[i] + 1));
    }
    if (usage) {
        usage_path = strdup(usage);
        FILE *in = fopen(usage, "rb");
        if (in) { float *u = malloc(sizeof use); if (fread(u, sizeof *u, COUNT, in) == COUNT) memcpy(use, u, sizeof use); free(u); fclose(in); }
    }
    store_file = f;
    char self[64];
    snprintf(self, sizeof self, "/proc/self/fd/%d", f->fd);
    if ((direct_fd = open(self, O_RDONLY | O_DIRECT | O_CLOEXEC)) < 0) direct_fd = f->fd;
    fixed_limit = most;
    limit = most ? most : memory_free() - SPARE;
    if (limit < 1e9) limit = 1e9;
    if (limit > all_bytes) limit = all_bytes;
    pthread_t t;
    for (int i = 0; i < READERS; i++) if (!pthread_create(&t, NULL, reader, NULL)) pthread_detach(t);
    if (!pthread_create(&t, NULL, watch, NULL)) pthread_detach(t);
    return 0;
}
void store_order(int layer, Mat *m) { *m = (Mat){ .cols = UP_COLS, .sign = turned_by[layer].sign[0], .perm = turned_by[layer].perm[0] }; }
