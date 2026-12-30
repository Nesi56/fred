/* What Fred sees. A picture becomes rows of numbers that stand in the sentence
 * where the picture was, one row for every 32 by 32 pixels.
 *
 * The weights for this part come in a file of their own, the one with mmproj in
 * its name: 27 rounds of attention over the patches of the picture, and then four
 * patches at a time are folded into one row of the width the model reads. */
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "num.h"
#include "team.h"
#include "picture.h"
#include "../src/util.h"
#ifdef __F16C__
#include <immintrin.h>
#endif

#define EYE_DIM 1152      /* how wide this part is */
#define EYE_HEADS 16
#define EYE_HEAD 72       /* and each head is this wide */
#define EYE_WIDE 4304     /* its middle layer */
#define EYE_BLOCKS 27
#define EYE_GRID 48       /* the learned places are a 48 by 48 square */
#define OUT_DIM 2048      /* what the model reads */
#define TILE 8            /* patches whose sums are kept in the processor at once */
#define BLOCK_BYTES (128 << 10) /* weights of one round of rows, small enough to stay close */

void (*eye_progress)(int done, int all);

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    fprintf(stderr, "fred-engine: ");
    vfprintf(stderr, fmt, a);
    fputc('\n', stderr);
    va_end(a);
}

static inline F8 half8(const uint16_t *p) { /* eight half-size floats */
#ifdef __F16C__
    return (F8)_mm256_cvtph_ps(_mm_loadu_si128((const __m128i *)p));
#else
    I8 x = __builtin_convertvector(*(const H8 *)p, I8);
    F8 norm = (F8)(((x & 0x7fff) << 13) + 0x38000000);
    F8 small = __builtin_convertvector(x & 1023, F8) * 5.9604644775390625e-8f; /* under 2^-14 the bits are a plain fraction */
    return (F8)((I8)pick8((x & 0x7c00) == 0, small, norm) | ((x & 0x8000) << 16));
#endif
}

/* ---- the file of weights ---- */

#define T_F32 0
#define T_F16 1
#define T_Q8 8
typedef struct { const uint8_t *at; int kind, rows, cols; } Ten; /* cols: the length of one row */

static struct {
    int ok;
    uint8_t *map;
    size_t map_n;
    Ten patch_b, place, post_w, post_b, mm0_w, mm0_b, mm2_w, mm2_b, patch;
    struct { Ten ln1_w, ln1_b, ln2_w, ln2_b, qkv_w, qkv_b, out_w, out_b, up_w, up_b, down_w, down_b; } blk[EYE_BLOCKS];
    float *patch_sum; /* the two halves of the first step, added together */
} eye;

typedef struct { char name[64]; const uint8_t *at; int kind, dims[4], nd; } Found;

static uint64_t read64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t read32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static size_t row_bytes(int kind, int cols) { return kind == T_F32 ? (size_t)cols * 4 : kind == T_F16 ? (size_t)cols * 2 : (size_t)cols / 32 * 34; }

int eye_ready(void) { return eye.ok; }
void eye_close(void) {
    if (eye.map) munmap(eye.map, eye.map_n);
    free(eye.patch_sum);
    memset(&eye, 0, sizeof eye);
}

/* Finds one lot of weights and checks it is the shape this code expects. */
static int want(Ten *to, const Found *all, int n, const char *name, int rows, int cols) {
    for (int i = 0; i < n; i++) {
        if (strcmp(all[i].name, name)) continue;
        long long len = 1, many = 1;
        for (int d = 0; d < all[i].nd - 1; d++) len *= all[i].dims[d];
        if (all[i].nd == 1) len = all[i].dims[0];
        else many = all[i].dims[all[i].nd - 1];
        if (len != cols || many != rows) {
            say("%s in the picture weights is %lld by %lld, not %d by %d", name, len, many, cols, rows);
            return 0;
        }
        if (all[i].kind == T_Q8 && cols % 32) { say("%s cannot be read in this form", name); return 0; }
        *to = (Ten){ all[i].at, all[i].kind, (int)many, (int)len };
        return 1;
    }
    say("the picture weights have no %s", name);
    return 0;
}

int eye_open(const char *path) {
    if (eye.ok) return 1;
    int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) { say("cannot read %s", path); if (fd >= 0) close(fd); return 0; }
    eye.map_n = (size_t)st.st_size;
    eye.map = mmap(NULL, eye.map_n, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (eye.map == MAP_FAILED) { eye.map = NULL; say("cannot read %s", path); return 0; }
    const uint8_t *p = eye.map, *end = eye.map + eye.map_n;
    if (eye.map_n < 32 || memcmp(p, "GGUF", 4) || read32(p + 4) != 3) { say("%s is not a file of picture weights", path); eye_close(); return 0; }
    uint64_t tensors = read64(p + 8), keys = read64(p + 16), align = 32;
    p += 24;
    static const int width[] = { 1, 1, 2, 2, 4, 4, 4, 1, 0, 0, 8, 8, 8 };
    for (uint64_t i = 0; i < keys && p + 12 < end; i++) { /* the notes at the front; only the padding matters here */
        uint64_t n = read64(p);
        if (n > (uint64_t)(end - p)) break;
        int is_align = n == 17 && !memcmp(p + 8, "general.alignment", 17);
        p += 8 + n;
        if (p + 4 > end) break;
        uint32_t kind = read32(p);
        p += 4;
        if (kind == 8) { if (p + 8 > end) break; p += 8 + read64(p); }
        else if (kind == 9) {
            if (p + 12 > end) break;
            uint32_t each = read32(p);
            uint64_t many = read64(p + 4);
            p += 12;
            if (each == 8) { for (uint64_t k = 0; k < many && p + 8 <= end; k++) p += 8 + read64(p); }
            else if (each < 13 && width[each]) p += many * (uint64_t)width[each];
            else break;
        } else if (kind < 13 && width[kind]) {
            if (is_align && kind == 4 && p + 4 <= end) align = read32(p);
            p += width[kind];
        } else break;
    }
    if (align < 1 || align > 4096) align = 32;
    Found *all = calloc(tensors ? (size_t)tensors : 1, sizeof *all);
    if (!all) { eye_close(); return 0; }
    uint64_t found = 0;
    for (uint64_t i = 0; i < tensors && p + 12 < end; i++) {
        uint64_t n = read64(p);
        if (n > 63 || (uint64_t)(end - p) < 8 + n + 16) break;
        memcpy(all[found].name, p + 8, n);
        p += 8 + n;
        uint32_t nd = read32(p);
        p += 4;
        if (nd < 1 || nd > 4 || (uint64_t)(end - p) < (uint64_t)nd * 8 + 12) break;
        for (uint32_t d = 0; d < nd; d++) all[found].dims[d] = (int)read64(p + (size_t)d * 8);
        all[found].nd = (int)nd;
        p += (size_t)nd * 8;
        all[found].kind = (int)read32(p);
        all[found].at = (const uint8_t *)(uintptr_t)read64(p + 4); /* an offset into the weights, for now */
        p += 12;
        if (all[found].kind == T_F32 || all[found].kind == T_F16 || all[found].kind == T_Q8) found++;
    }
    size_t data = ((size_t)(p - eye.map) + align - 1) / align * align;
    for (uint64_t i = 0; i < found; i++) {
        size_t off = (size_t)(uintptr_t)all[i].at;
        if (data > eye.map_n || off > eye.map_n - data) { say("the picture weights stop too soon"); free(all); eye_close(); return 0; }
        all[i].at = eye.map + data + off;
    }
    int n = (int)found, ok = 1;
    Ten half[2];
    ok &= want(&half[0], all, n, "v.patch_embd.weight", EYE_DIM, 3 * PATCH * PATCH);
    ok &= want(&half[1], all, n, "v.patch_embd.weight.1", EYE_DIM, 3 * PATCH * PATCH);
    ok &= want(&eye.patch_b, all, n, "v.patch_embd.bias", 1, EYE_DIM);
    ok &= want(&eye.place, all, n, "v.position_embd.weight", EYE_GRID * EYE_GRID, EYE_DIM);
    ok &= want(&eye.post_w, all, n, "v.post_ln.weight", 1, EYE_DIM);
    ok &= want(&eye.post_b, all, n, "v.post_ln.bias", 1, EYE_DIM);
    ok &= want(&eye.mm0_w, all, n, "mm.0.weight", EYE_DIM * MERGE * MERGE, EYE_DIM * MERGE * MERGE);
    ok &= want(&eye.mm0_b, all, n, "mm.0.bias", 1, EYE_DIM * MERGE * MERGE);
    ok &= want(&eye.mm2_w, all, n, "mm.2.weight", OUT_DIM, EYE_DIM * MERGE * MERGE);
    ok &= want(&eye.mm2_b, all, n, "mm.2.bias", 1, OUT_DIM);
    for (int i = 0; i < EYE_BLOCKS && ok; i++) {
        char name[64];
#define WANT(field, tail, rows, cols) (snprintf(name, sizeof name, "v.blk.%d." tail, i), ok = ok && want(&eye.blk[i].field, all, n, name, rows, cols))
        WANT(ln1_w, "ln1.weight", 1, EYE_DIM); WANT(ln1_b, "ln1.bias", 1, EYE_DIM);
        WANT(ln2_w, "ln2.weight", 1, EYE_DIM); WANT(ln2_b, "ln2.bias", 1, EYE_DIM);
        WANT(qkv_w, "attn_qkv.weight", EYE_DIM * 3, EYE_DIM); WANT(qkv_b, "attn_qkv.bias", 1, EYE_DIM * 3);
        WANT(out_w, "attn_out.weight", EYE_DIM, EYE_DIM); WANT(out_b, "attn_out.bias", 1, EYE_DIM);
        WANT(up_w, "ffn_up.weight", EYE_WIDE, EYE_DIM); WANT(up_b, "ffn_up.bias", 1, EYE_WIDE);
        WANT(down_w, "ffn_down.weight", EYE_DIM, EYE_WIDE); WANT(down_b, "ffn_down.bias", 1, EYE_DIM);
#undef WANT
    }
    free(all);
    if (!ok || half[0].kind != T_F32 || half[1].kind != T_F32) { if (ok) say("the first step of the picture weights is in a form Fred cannot read"); eye_close(); return 0; }
    /* A still picture counts as two frames of the same thing, so both halves of the first
     * step always meet the same patch: they can be added together once, here. */
    size_t patch_n = (size_t)EYE_DIM * 3 * PATCH * PATCH;
    eye.patch_sum = malloc(patch_n * sizeof *eye.patch_sum);
    if (!eye.patch_sum) { eye_close(); return 0; }
    for (size_t i = 0; i < patch_n; i++)
        eye.patch_sum[i] = ((const float *)half[0].at)[i] + ((const float *)half[1].at)[i];
    eye.patch = (Ten){ (const uint8_t *)eye.patch_sum, T_F32, EYE_DIM, 3 * PATCH * PATCH };
    eye.ok = 1;
    return 1;
}

/* ---- the sums ---- */

/* The weights of one row, eight columns at a time. */
static inline float half_one(uint16_t h) { /* one half-size float, without the slow corners */
    uint32_t bits = ((uint32_t)(h & 0x7fff) << 13) + 0x38000000;
    float f;
    memcpy(&f, &bits, 4);
    if (!(h & 0x7c00)) f = (float)(h & 1023) * 5.9604644775390625e-8f;
    return h & 0x8000 ? -f : f;
}
/* Eight patches against one row of weights. The kind is passed in so that the compiler
 * writes this out once for each kind, with the choice made and the sums in the processor. */
__attribute__((always_inline)) static inline void eight(const uint8_t *row, int kind, const float *const *x, int in, F8 *acc) {
    F8 scale = same8(1.f);
    for (int k = 0; k < in; k += 8) {
        if (kind == T_Q8) {
            if (!(k % 32)) { uint16_t s; memcpy(&s, row + (size_t)(k / 32) * 34, 2); scale = same8(half_one(s)); }
            F8 g = byte8((const int8_t *)row + (size_t)(k / 32) * 34 + 2 + k % 32) * scale;
            for (int q = 0; q < TILE; q++) acc[q] += g * load8(x[q] + k);
        } else if (kind == T_F16) {
            F8 g = half8((const uint16_t *)row + k);
            for (int q = 0; q < TILE; q++) acc[q] += g * load8(x[q] + k);
        } else {
            F8 g = load8((const float *)row + k);
            for (int q = 0; q < TILE; q++) acc[q] += g * load8(x[q] + k);
        }
    }
}

/* y[p][o] = bias[o] + the row o of w against x[p], for n patches of in numbers each. */
static void lin_tile(const Ten *w, const float *b, const float *x, int n, float *y, int out, int in) {
    int band = (int)(BLOCK_BYTES / row_bytes(w->kind, in));
    if (band < 1) band = 1;
    for (int o0 = 0; o0 < out; o0 += band) {
        int o1 = o0 + band < out ? o0 + band : out;
        for (int p = 0; p < n; p += TILE) {
            int wide = n - p < TILE ? n - p : TILE;
            const float *at[TILE];
            for (int q = 0; q < TILE; q++) at[q] = x + (size_t)(p + (q < wide ? q : wide - 1)) * in; /* the last one again, to fill the tile */
            for (int o = o0; o < o1; o++) {
                const uint8_t *row = w->at + (size_t)o * row_bytes(w->kind, in);
                F8 acc[TILE] = { { 0 } };
                switch (w->kind) {
                    case T_Q8: eight(row, T_Q8, at, in, acc); break;
                    case T_F16: eight(row, T_F16, at, in, acc); break;
                    default: eight(row, T_F32, at, in, acc); break;
                }
                for (int q = 0; q < wide; q++) y[(size_t)(p + q) * out + o] = (b ? b[o] : 0.f) + sum8(acc[q]);
            }
        }
    }
}
typedef struct { const Ten *w; const float *b, *x; float *y; int in, out, n; } Job;
static void lin_part(void *arg, int part, int thread) {
    Job *j = arg;
    (void)thread;
    int each = (j->n + team_size - 1) / team_size, from = part * each, to = from + each;
    if (from >= j->n) return;
    if (to > j->n) to = j->n;
    lin_tile(j->w, j->b, j->x + (size_t)from * j->in, to - from, j->y + (size_t)from * j->out, j->out, j->in);
}
static void linear(const Ten *w, const Ten *b, const float *x, int n, float *y) {
    Job j = { w, b ? (const float *)b->at : NULL, x, y, w->cols, w->rows, n };
    team_run(lin_part, &j, team_size);
}

/* The usual levelling: take the average out, divide by the spread, then weigh and shift. */
static void norm_row(const float *x, int n, const float *w, const float *b, float *y) {
    float mean = 0, var = 0;
    for (int i = 0; i < n; i++) mean += x[i];
    mean /= (float)n;
    for (int i = 0; i < n; i++) var += (x[i] - mean) * (x[i] - mean);
    float k = 1.f / sqrtf(var / (float)n + 1e-6f);
    for (int i = 0; i < n; i += 8) save8(y + i, (load8(x + i) - same8(mean)) * same8(k) * load8(w + i) + load8(b + i));
}
typedef struct { const float *x; float *y; const Ten *w, *b; int n, dim; } Norm;
static void norm_part(void *arg, int part, int thread) {
    Norm *j = arg;
    (void)thread;
    int each = (j->n + team_size - 1) / team_size, from = part * each, to = from + each;
    if (to > j->n) to = j->n;
    for (int i = from; i < to; i++)
        norm_row(j->x + (size_t)i * j->dim, j->dim, (const float *)j->w->at, (const float *)j->b->at, j->y + (size_t)i * j->dim);
}
static void norm_all(const float *x, float *y, const Ten *w, const Ten *b, int n, int dim) {
    Norm j = { x, y, w, b, n, dim };
    team_run(norm_part, &j, team_size);
}

static F8 gelu8(F8 x) { /* the smooth one this part was trained with */
    F8 e = exp8(2.f * x * 0.7978845608f * (1.f + 0.044715f * x * x));
    return x * (e / (e + 1.f));
}
typedef struct { float *x; int n, dim; } Bend;
static void gelu_part(void *arg, int part, int thread) {
    Bend *j = arg;
    (void)thread;
    int each = (j->n + team_size - 1) / team_size, from = part * each, to = from + each;
    if (to > j->n) to = j->n;
    for (size_t i = (size_t)from * j->dim, last = (size_t)to * j->dim; i < last; i += 8) save8(j->x + i, gelu8(load8(j->x + i)));
}

/* Attention over every patch at once: each patch may look at all the others.
 * Eight patches are asked together, so each key and value is read once for all eight. */
#define ASK 8
typedef struct { const float *qkv; const float *turn; float *out; int n; } Look;
static void look_part(void *arg, int part, int thread) {
    Look *j = arg;
    (void)thread;
    int head = part, n = j->n;
    float *score = malloc((size_t)n * ASK * sizeof *score);
    float *keys = malloc((size_t)n * EYE_HEAD * 2 * sizeof *keys);
    if (!score || !keys) { free(score); free(keys); return; }
    float *vals = keys + (size_t)n * EYE_HEAD;
    for (int i = 0; i < n; i++) { /* the keys and values of this head, side by side, and turned by where they are */
        const float *row = j->qkv + (size_t)i * EYE_DIM * 3 + (size_t)head * EYE_HEAD;
        const float *turn = j->turn + (size_t)i * EYE_HEAD;
        for (int d = 0; d < EYE_HEAD / 2; d++) {
            float c = turn[d * 2], s = turn[d * 2 + 1], a = row[EYE_DIM + d], b = row[EYE_DIM + d + EYE_HEAD / 2];
            keys[(size_t)i * EYE_HEAD + d] = a * c - b * s;
            keys[(size_t)i * EYE_HEAD + d + EYE_HEAD / 2] = b * c + a * s;
        }
        memcpy(vals + (size_t)i * EYE_HEAD, row + EYE_DIM * 2, EYE_HEAD * sizeof *vals);
    }
    for (int from = 0; from < n; from += ASK) {
        int wide = n - from < ASK ? n - from : ASK;
        float q[ASK][EYE_HEAD], got[ASK][EYE_HEAD] = { { 0 } }, most[ASK], all[ASK];
        for (int t = 0; t < wide; t++) {
            const float *row = j->qkv + (size_t)(from + t) * EYE_DIM * 3 + (size_t)head * EYE_HEAD;
            const float *turn = j->turn + (size_t)(from + t) * EYE_HEAD;
            for (int d = 0; d < EYE_HEAD / 2; d++) {
                float c = turn[d * 2], s = turn[d * 2 + 1], a = row[d], b = row[d + EYE_HEAD / 2];
                q[t][d] = a * c - b * s;
                q[t][d + EYE_HEAD / 2] = b * c + a * s;
            }
            most[t] = -1e30f;
            all[t] = 0;
        }
        for (int k = 0; k < n; k++) { /* how much each of the eight cares about this patch */
            const float *key = keys + (size_t)k * EYE_HEAD;
            for (int t = 0; t < wide; t++) {
                F8 v = { 0 };
                for (int d = 0; d < EYE_HEAD; d += 8) v += load8(q[t] + d) * load8(key + d);
                float s = sum8(v) * 0.11785113f; /* one over the square root of 72 */
                score[(size_t)t * n + k] = s;
                if (s > most[t]) most[t] = s;
            }
        }
        for (int t = 0; t < wide; t++) {
            F8 sum = { 0 }, high = same8(most[t]);
            float *row = score + (size_t)t * n;
            int k8 = n & ~7;
            for (int k = 0; k < k8; k += 8) { F8 e = exp8(load8(row + k) - high); save8(row + k, e); sum += e; }
            all[t] = sum8(sum);
            for (int k = k8; k < n; k++) { row[k] = expf(row[k] - most[t]); all[t] += row[k]; }
            all[t] = 1.f / all[t];
        }
        for (int k = 0; k < n; k++) { /* and what it holds, weighed by that */
            const float *val = vals + (size_t)k * EYE_HEAD;
            for (int t = 0; t < wide; t++) {
                F8 w = same8(score[(size_t)t * n + k]);
                for (int d = 0; d < EYE_HEAD; d += 8) save8(got[t] + d, load8(got[t] + d) + w * load8(val + d));
            }
        }
        for (int t = 0; t < wide; t++) for (int d = 0; d < EYE_HEAD; d += 8)
            save8(j->out + (size_t)(from + t) * EYE_DIM + head * EYE_HEAD + d, load8(got[t] + d) * same8(all[t]));
    }
    free(score);
    free(keys);
}

/* ---- the size and the pixels ---- */

void picture_fit(int w, int h, long most, int *to_w, int *to_h) {
    if (most < PART * PART) most = PART * PART;
    double fw = (double)w / PART, fh = (double)h / PART;
    long a = (long)(fw + 0.5), b = (long)(fh + 0.5);
    if (a < 1) a = 1;
    if (b < 1) b = 1;
    if (a * b * PART * PART > most) { /* too many pixels: shrink, keeping the shape */
        double beta = sqrt((double)w * h / (double)most);
        a = (long)((double)w / beta / PART);
        b = (long)((double)h / beta / PART);
        if (a < 1) a = 1;
        if (b < 1) b = 1;
        while (a * b * PART * PART > most && (a > 1 || b > 1)) { if (a >= b) a--; else b--; } /* rounding can leave it a patch over */
    }
    *to_w = (int)a * PART;
    *to_h = (int)b * PART;
}

static double cubic(double x) { /* the kernel the people who prepared the pictures used */
    const double a = -0.5;
    x = x < 0 ? -x : x;
    if (x < 1) return ((a + 2) * x - (a + 3)) * x * x + 1;
    if (x < 2) return (((x - 5) * x + 8) * x - 4) * a;
    return 0;
}
/* One pass of the shrinking or stretching, along one direction. */
static void one_way(const float *from, int from_w, float *to, int to_w, int rows) {
    double scale = (double)from_w / to_w, filter = scale > 1 ? scale : 1, support = 2 * filter;
    int taps = (int)(support * 2) + 2;
    float *weight = malloc((size_t)to_w * taps * sizeof *weight);
    int *first = malloc((size_t)to_w * sizeof *first), *count = malloc((size_t)to_w * sizeof *count);
    if (!weight || !first || !count) { free(weight); free(first); free(count); return; }
    for (int i = 0; i < to_w; i++) {
        double centre = (i + 0.5) * scale;
        int lo = (int)(centre - support + 0.5), hi = (int)(centre + support + 0.5);
        if (lo < 0) lo = 0;
        if (hi > from_w) hi = from_w;
        double all = 0;
        first[i] = lo;
        count[i] = hi - lo;
        for (int k = 0; k < count[i]; k++) { double v = cubic((k + lo - centre + 0.5) / filter); weight[(size_t)i * taps + k] = (float)v; all += v; }
        if (all != 0) for (int k = 0; k < count[i]; k++) weight[(size_t)i * taps + k] /= (float)all;
    }
    for (int y = 0; y < rows; y++) for (int i = 0; i < to_w; i++) {
        const float *row = from + (size_t)y * from_w + first[i];
        const float *wk = weight + (size_t)i * taps;
        float v = 0;
        for (int k = 0; k < count[i]; k++) v += wk[k] * row[k];
        to[(size_t)y * to_w + i] = v;
    }
    free(weight);
    free(first);
    free(count);
}
static void flip(const float *from, int w, int h, float *to) { /* rows become columns, so one routine does both directions */
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) to[(size_t)x * h + y] = from[(size_t)y * w + x];
}

void picture_resize(const uint8_t *from, int w, int h, float *to, int to_w, int to_h) {
    size_t most = (size_t)(w > to_w ? w : to_w) * (size_t)(h > to_h ? h : to_h);
    float *a = malloc(most * sizeof *a), *b = malloc(most * sizeof *b);
    if (!a || !b) { free(a); free(b); return; }
    for (int c = 0; c < 3; c++) {
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) a[(size_t)y * w + x] = from[((size_t)y * w + x) * 3 + c];
        one_way(a, w, b, to_w, h);        /* across */
        flip(b, to_w, h, a);
        one_way(a, h, b, to_h, to_w);  /* and down */
        flip(b, to_h, to_w, a);
        float *plane = to + (size_t)c * to_w * to_h;
        for (size_t i = 0; i < (size_t)to_w * to_h; i++) {
            float v = a[i] * (1.f / 127.5f) - 1.f; /* the model wants them between -1 and 1 */
            plane[i] = v < -1.f ? -1.f : v > 1.f ? 1.f : v;
        }
    }
    free(a);
    free(b);
}

/* ---- looking ---- */

static void tell(int done, int all) { if (eye_progress) eye_progress(done, all); }

float *eye_look(const uint8_t *rgb, int w, int h, long most, int *rows, int *grid_w, int *grid_h, const char **why) {
    int to_w, to_h;
    const char *mine;
    if (!why) why = &mine;
    if (!eye.ok) { *why = "Fred has no picture weights, so he cannot look at pictures"; return NULL; }
    picture_fit(w, h, most, &to_w, &to_h);
    int gw = to_w / PATCH, gh = to_h / PATCH, n = gw * gh, out_n = gw / MERGE * (gh / MERGE);
    float *pix = malloc((size_t)to_w * to_h * 3 * sizeof *pix);
    float *x = malloc((size_t)n * 3 * PATCH * PATCH * sizeof *x);
    float *hid = malloc((size_t)n * EYE_DIM * sizeof *hid);
    float *tmp = malloc((size_t)n * EYE_DIM * sizeof *tmp);
    float *qkv = malloc((size_t)n * EYE_DIM * 3 * sizeof *qkv);
    float *wide = malloc((size_t)n * EYE_WIDE * sizeof *wide);
    float *turn = malloc((size_t)n * EYE_HEAD * sizeof *turn);
    float *out = malloc((size_t)out_n * OUT_DIM * sizeof *out);
    if (!pix || !x || !hid || !tmp || !qkv || !wide || !turn || !out) {
        free(pix); free(x); free(hid); free(tmp); free(qkv); free(wide); free(turn); free(out);
        *why = "there is not enough memory to look at a picture this size";
        return NULL;
    }
    picture_resize(rgb, w, h, pix, to_w, to_h);
    /* The patches are taken in the order the model wants them: the four of one
     * 32-pixel square together, those squares across and then down. */
    int *place = malloc((size_t)n * 2 * sizeof *place);
    if (!place) { free(pix); free(x); free(hid); free(tmp); free(qkv); free(wide); free(turn); free(out); *why = "there is not enough memory to look at a picture this size"; return NULL; }
    for (int i = 0; i < n; i++) {
        int in_col = i % MERGE, in_row = i / MERGE % MERGE, bw = gw / MERGE;
        int col = i / (MERGE * MERGE) % bw * MERGE + in_col, row = i / (MERGE * MERGE * bw) * MERGE + in_row;
        place[i * 2] = row;
        place[i * 2 + 1] = col;
        float *to = x + (size_t)i * 3 * PATCH * PATCH;
        for (int c = 0; c < 3; c++) for (int y = 0; y < PATCH; y++)
            memcpy(to + ((size_t)c * PATCH + y) * PATCH, pix + (size_t)c * to_w * to_h + (size_t)(row * PATCH + y) * to_w + col * PATCH, PATCH * sizeof *to);
    }
    free(pix);
    tell(0, EYE_BLOCKS + 2);
    linear(&eye.patch, &eye.patch_b, x, n, hid);
    free(x);
    /* Where in the picture each patch is: the learned square of places, stretched to this picture. */
    const float *grid = (const float *)eye.place.at;
    for (int i = 0; i < n; i++) {
        double sy = gh > 1 ? (double)place[i * 2] * (EYE_GRID - 1) / (gh - 1) : 0;
        double sx = gw > 1 ? (double)place[i * 2 + 1] * (EYE_GRID - 1) / (gw - 1) : 0;
        int y0 = (int)sy, x0 = (int)sx, y1 = y0 + 1 < EYE_GRID ? y0 + 1 : EYE_GRID - 1, x1 = x0 + 1 < EYE_GRID ? x0 + 1 : EYE_GRID - 1;
        float fy = (float)(sy - y0), fx = (float)(sx - x0);
        float wa = (1 - fy) * (1 - fx), wb = (1 - fy) * fx, wc = fy * (1 - fx), wd = fy * fx;
        const float *a = grid + (size_t)(y0 * EYE_GRID + x0) * EYE_DIM, *b = grid + (size_t)(y0 * EYE_GRID + x1) * EYE_DIM;
        const float *c = grid + (size_t)(y1 * EYE_GRID + x0) * EYE_DIM, *d = grid + (size_t)(y1 * EYE_GRID + x1) * EYE_DIM;
        float *to = hid + (size_t)i * EYE_DIM;
        for (int k = 0; k < EYE_DIM; k += 8)
            save8(to + k, load8(to + k) + same8(wa) * load8(a + k) + same8(wb) * load8(b + k) + same8(wc) * load8(c + k) + same8(wd) * load8(d + k));
    }
    /* How far each patch is turned: the first half of a head follows the row, the second the column. */
    for (int i = 0; i < n; i++) for (int d = 0; d < EYE_HEAD / 2; d++) {
        int which = d < EYE_HEAD / 4 ? 0 : 1, step = d % (EYE_HEAD / 4);
        float angle = (float)place[i * 2 + which] * powf(10000.f, -(float)step * 2.f / (float)(EYE_HEAD / 2));
        turn[(size_t)i * EYE_HEAD + d * 2] = cosf(angle);
        turn[(size_t)i * EYE_HEAD + d * 2 + 1] = sinf(angle);
    }
    free(place);
    for (int i = 0; i < EYE_BLOCKS; i++) {
        norm_all(hid, tmp, &eye.blk[i].ln1_w, &eye.blk[i].ln1_b, n, EYE_DIM);
        linear(&eye.blk[i].qkv_w, &eye.blk[i].qkv_b, tmp, n, qkv);
        Look look = { qkv, turn, tmp, n };
        team_run(look_part, &look, EYE_HEADS);
        linear(&eye.blk[i].out_w, &eye.blk[i].out_b, tmp, n, wide); /* wide stands in: it is the largest */
        for (size_t k = 0; k < (size_t)n * EYE_DIM; k += 8) save8(hid + k, load8(hid + k) + load8(wide + k));
        norm_all(hid, tmp, &eye.blk[i].ln2_w, &eye.blk[i].ln2_b, n, EYE_DIM);
        linear(&eye.blk[i].up_w, &eye.blk[i].up_b, tmp, n, wide);
        Bend bend = { wide, n, EYE_WIDE };
        team_run(gelu_part, &bend, team_size);
        linear(&eye.blk[i].down_w, &eye.blk[i].down_b, wide, n, tmp);
        for (size_t k = 0; k < (size_t)n * EYE_DIM; k += 8) save8(hid + k, load8(hid + k) + load8(tmp + k));
        tell(i + 1, EYE_BLOCKS + 2);
    }
    free(qkv);
    /* Last, four patches at a time become one row of the width the model reads. */
    norm_all(hid, tmp, &eye.post_w, &eye.post_b, n, EYE_DIM);
    free(hid);
    linear(&eye.mm0_w, &eye.mm0_b, tmp, out_n, wide);
    Bend bend = { wide, out_n, EYE_DIM * MERGE * MERGE };
    team_run(gelu_part, &bend, team_size);
    tell(EYE_BLOCKS + 1, EYE_BLOCKS + 2);
    linear(&eye.mm2_w, &eye.mm2_b, wide, out_n, out);
    free(tmp);
    free(wide);
    free(turn);
    tell(EYE_BLOCKS + 2, EYE_BLOCKS + 2);
    *rows = out_n;
    *grid_w = gw / MERGE;
    *grid_h = gh / MERGE;
    return out;
}
