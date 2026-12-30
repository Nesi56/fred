#include "matrix.h"
#include "num.h"
#ifdef __AVX2__
#include <immintrin.h>
#endif

/* ---- the order in memory ----
 * Byte r of a cell holds the low halves of rows r and 32 + r. Bit n of the 4 bytes that follow belongs to row
 * 4 * (7 - n % 8) + n / 8 of its 32 rows: when each of eight copies is shifted by one more than the last, every row's
 * bit arrives at the top of its own byte. */
static inline int bit_row(int n) { return 4 * (7 - (n & 7)) + (n >> 3); }
static inline const uint8_t *file_row(const uint8_t *file, int cols, int bits, int r, int block) {
    size_t row = bits == 6 ? 24 : 20;
    return file + ((size_t)(r / 4) * (size_t)(cols / 64) + (size_t)block) * 4 * row + (size_t)(r & 3) * row;
}
__attribute__((unused)) static void repack_plain(const uint8_t *const row[BAND], int bits, uint8_t *out) {
    uint8_t c[BAND][32];
    for (int r = 0; r < BAND; r++) {
        const uint8_t *p = row[r];
        for (int j = 0; j < 16; j++) { c[r][j] = p[j] & 15; c[r][16 + j] = p[j] >> 4; }
        if (bits == 6) for (int j = 0; j < 32; j++) c[r][j] |= (uint8_t)((p[16 + (j & 7)] >> (2 * (j >> 3)) & 3) << 4);
        else for (int j = 0; j < 32; j++) c[r][j] |= (uint8_t)((p[16 + (j >> 3)] >> (j & 7) & 1) << 4);
    }
    for (int j = 0; j < 32; j++) {
        for (int r = 0; r < 32; r++) *out++ = (uint8_t)((c[r][j] & 15) | c[r + 32][j] << 4);
        for (int h = 0; h < 2; h++) for (int b = 4; b < bits; b++) for (int k = 0; k < 4; k++, out++) {
            *out = 0;
            for (int n = 0; n < 8; n++) *out |= (uint8_t)((c[32 * h + bit_row(8 * k + n)][j] >> b & 1) << n);
        }
    }
}
#ifdef __AVX2__
static void turn16(__m256i v[16]) { /* 16 x 16 bytes, in both halves at once */
    __m256i t[16];
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 8; i++) { t[2 * i] = _mm256_unpacklo_epi8(v[i], v[i + 8]); t[2 * i + 1] = _mm256_unpackhi_epi8(v[i], v[i + 8]); }
        for (int i = 0; i < 8; i++) { v[2 * i] = _mm256_unpacklo_epi8(t[i], t[i + 8]); v[2 * i + 1] = _mm256_unpackhi_epi8(t[i], t[i + 8]); }
    }
}
static void repack_fast(const uint8_t *const row[BAND], int bits, uint8_t *out) {
    const __m128i low = _mm_set1_epi8(15), high = _mm_set1_epi8((char)0xf0);
    const size_t cell = cell_bytes(bits);
    for (int half = 0; half < 2; half++) { /* bytes 0-15 of the cells, then 16-31 */
        __m256i v[16];
        for (int r = 0; r < 16; r++) {
            __m128i a = _mm_loadu_si128((const __m128i *)row[16 * half + r]), b = _mm_loadu_si128((const __m128i *)row[32 + 16 * half + r]);
            v[r] = _mm256_set_m128i(_mm_or_si128(_mm_and_si128(_mm_srli_epi16(a, 4), low), _mm_and_si128(b, high)), _mm_or_si128(_mm_and_si128(a, low), _mm_and_si128(_mm_slli_epi16(b, 4), high)));
        }
        turn16(v);
        for (int j = 0; j < 16; j++) {
            _mm_storeu_si128((__m128i *)(out + cell * (size_t)j + 16 * half), _mm256_castsi256_si128(v[j]));
            _mm_storeu_si128((__m128i *)(out + cell * (size_t)(16 + j) + 16 * half), _mm256_extracti128_si256(v[j], 1));
        }
    }
    for (int half = 0; half < 2; half++) {
        uint8_t c[8][32] __attribute__((aligned(32))); /* byte k of the further bits, for rows in the order of the output's bits */
        const uint8_t *const *rows = row + 32 * half;
        int bytes = bits == 6 ? 8 : 4;
        for (int q = 0; q < 4; q++) { /* 8 rows of 8 bytes, turned */
            __m128i t[4], u[4];
            for (int i = 0; i < 4; i++) {
                int64_t a = 0, b = 0;
                memcpy(&a, rows[bit_row(8 * q + i)] + 16, (size_t)bytes); memcpy(&b, rows[bit_row(8 * q + i + 4)] + 16, (size_t)bytes);
                t[i] = _mm_unpacklo_epi8(_mm_cvtsi64_si128(a), _mm_cvtsi64_si128(b));
            }
            u[0] = _mm_unpacklo_epi8(t[0], t[2]); u[1] = _mm_unpackhi_epi8(t[0], t[2]); u[2] = _mm_unpacklo_epi8(t[1], t[3]); u[3] = _mm_unpackhi_epi8(t[1], t[3]);
            t[0] = _mm_unpacklo_epi8(u[0], u[2]); t[1] = _mm_unpackhi_epi8(u[0], u[2]); t[2] = _mm_unpacklo_epi8(u[1], u[3]); t[3] = _mm_unpackhi_epi8(u[1], u[3]);
            for (int i = 0; i < 4; i++) { _mm_storel_epi64((__m128i *)(c[2 * i] + 8 * q), t[i]); _mm_storeh_pd((double *)(c[2 * i + 1] + 8 * q), _mm_castsi128_pd(t[i])); }
        }
        for (int k = 0; k < bytes; k++) {
            __m256i x = _mm256_load_si256((const __m256i *)c[k]);
            for (int b = 7; b >= 0; b--, x = _mm256_add_epi8(x, x)) { /* the top bit first */
                uint32_t m = (uint32_t)_mm256_movemask_epi8(x);
                int pair = bits == 6 ? k + 8 * (b >> 1) : 8 * k + b, word = bits == 6 ? 2 * half + (b & 1) : half;
                memcpy(out + cell * (size_t)pair + 32 + 4 * word, &m, 4);
            }
        }
    }
}
#endif
void mat_repack(const uint8_t *file, int rows, int cols, int bits, int halves, int from, int to, uint8_t *out) {
    const uint8_t *row[BAND];
    out += mat_bytes(from, cols, bits);
    for (int g = from; g < to; g += BAND)
        for (int k = 0; k < cols / 64; k++, out += 32 * cell_bytes(bits)) {
            for (int r = 0; r < BAND; r++) row[r] = file_row(file, cols, bits, mat_row(rows, halves, g + r), k);
#ifdef __AVX2__
            repack_fast(row, bits, out);
#else
            repack_plain(row, bits, out);
#endif
        }
}
/* The tables are filled 32 entries at a time out of four groups of 8, and packing works within each half. */
static inline int book_at(int i) { return (i & ~31) + ((i & 4) ? 16 : 0) + (i & 3) + (i >> 1 & 12); }
void mat_book(const int8_t *file, int bits, int16_t *out) { /* in the file: all first weights, then all second ones */
    int n = 1 << bits;
    for (int i = 0; i < n; i++) { int c = book_at(i); out[2 * i] = file[c]; out[2 * i + 1] = file[n + c]; }
}

/* ---- the input ---- */
void mat_turn(const float *x, int from, int to, const uint8_t *sign, const uint16_t *perm, float *out) {
    for (int b = from * 256; b < to * 256; b += 256) {
        float *o = out + b;
        const uint16_t *p = perm + b;
        const uint8_t *s = sign + b / 8;
        for (int i = 0; i < 256; i++) { union { float f; uint32_t u; } v = { x[p[i]] }; v.u ^= (uint32_t)(s[i >> 3] >> (i & 7) & 1) << 31; o[i] = v.f; }
        for (int i = 0; i < 256; i += 8) { /* steps 1, 2 and 4 */
            F8 v = load8(o + i);
            v = MIX(v, 0, 0, 2, 2, 4, 4, 6, 6) + MIX(v, 1, 1, 3, 3, 5, 5, 7, 7) * (F8){ 1, -1, 1, -1, 1, -1, 1, -1 };
            v = MIX(v, 0, 1, 0, 1, 4, 5, 4, 5) + MIX(v, 2, 3, 2, 3, 6, 7, 6, 7) * (F8){ 1, 1, -1, -1, 1, 1, -1, -1 };
            save8(o + i, MIX(v, 0, 1, 2, 3, 0, 1, 2, 3) + MIX(v, 4, 5, 6, 7, 4, 5, 6, 7) * (F8){ 1, 1, 1, 1, -1, -1, -1, -1 });
        }
        for (int h = 8; h < 128; h *= 4) /* 8 and 16, then 32 and 64 */
            for (int i = 0; i < 256; i += 4 * h)
                for (int j = i; j < i + h; j += 8) {
                    F8 a = load8(o + j), c = load8(o + j + h), d = load8(o + j + 2 * h), e = load8(o + j + 3 * h), ac = a + c, am = a - c, de = d + e, dm = d - e;
                    save8(o + j, ac + de); save8(o + j + h, am + dm); save8(o + j + 2 * h, ac - de); save8(o + j + 3 * h, am - dm);
                }
        for (int j = 0; j < 128; j += 8) { F8 a = load8(o + j), c = load8(o + j + 128); save8(o + j, (a + c) * 0.0625f); save8(o + j + 128, (a - c) * 0.0625f); }
    }
}
static float largest(const float *x, int n) {
    F8 m = { 0 };
    for (int i = 0; i < n; i += 8) m = max8(m, abs8(load8(x + i)));
    float t = 0;
    for (int i = 0; i < 8; i++) if (m[i] > t) t = m[i];
    return t;
}

/* ---- one input ----
 * For every pair of inputs a table with what each pair of the book would add, as numbers from 1 to 255 around 128. */
void mat_tables(const Mat *m, const float *x, uint8_t *t, Spans *sp, int s) {
    int n = 1 << m->bits, top0 = 1, top1 = 1, from = s * SPAN, to = from + SPAN < m->cols ? from + SPAN : m->cols;
    t += (size_t)from / 2 * (size_t)n;
    for (int i = 0; i < n; i++) {
        int a = m->book[2 * i], b = m->book[2 * i + 1];
        if (a < 0) a = -a;
        if (b < 0) b = -b;
        if (a > top0) top0 = a;
        if (b > top1) top1 = b;
    }
    float bound = 1e-20f, near = largest(x + from, to - from) + 1e-20f;
    for (int i = from; i < to; i += 2) { float a = fabsf(x[i]) * (float)top0 + fabsf(x[i + 1]) * (float)top1; bound = a > bound ? a : bound; }
    float k = 127.f * 4096.f / bound;
    if (k * near > 32767.f) k = 32767.f / near; /* only if the book holds nothing but tiny numbers */
    sp->mul[s] = 4096.f / k;
#ifdef __AVX2__
    const __m256i half = _mm256_set1_epi32(2048), mid = _mm256_set1_epi8((char)0x80);
    const __m256 kv = _mm256_set1_ps(k);
    const __m256i *book = (const __m256i *)m->book;
    for (int i = from; i < to; i += 16) {
        __m256i q = _mm256_packs_epi32(_mm256_cvtps_epi32(_mm256_mul_ps(_mm256_loadu_ps(x + i), kv)), _mm256_cvtps_epi32(_mm256_mul_ps(_mm256_loadu_ps(x + i + 8), kv)));
        int32_t pair[8] __attribute__((aligned(32)));
        _mm256_store_si256((__m256i *)pair, _mm256_permute4x64_epi64(q, 0xd8));
        for (int j = 0; j < 8; j++) {
            __m256i v = _mm256_set1_epi32(pair[j]);
            for (int c = 0; c < n; c += 32, t += 32) {
#define P(o) _mm256_srai_epi32(_mm256_add_epi32(_mm256_madd_epi16(_mm256_loadu_si256(book + (c >> 3) + o), v), half), 12)
                __m256i lo = _mm256_packs_epi32(P(0), P(1)), hi = _mm256_packs_epi32(P(2), P(3));
#undef P
                _mm256_storeu_si256((__m256i *)t, _mm256_xor_si256(_mm256_packs_epi16(lo, hi), mid));
            }
        }
    }
#else
    for (int i = from; i < to; i += 2, t += n)
        for (int c = 0; c < n; c++) {
            int v = (int)((m->book[2 * c] * lrintf(x[i] * k) + m->book[2 * c + 1] * lrintf(x[i + 1] * k) + 2048) >> 12);
            t[book_at(c)] = (uint8_t)(v + 128);
        }
#endif
}

#ifdef __AVX2__
#define AHEAD 2048 /* bytes: what comes next is asked for while this part is worked on */
static inline __m256i bits_of(const uint8_t *p) { int v; memcpy(&v, p, 4); return _mm256_sllv_epi32(_mm256_set1_epi32(v), _mm256_set_epi32(7, 6, 5, 4, 3, 2, 1, 0)); }
static inline __m256i table(const uint8_t *t, int i) { return _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *)(t + 16 * i))); }
static inline __attribute__((always_inline)) __m256i look_up(__m256i t0, __m256i t1, __m256i t2, __m256i t3, __m256i low, const uint8_t *bits, int wide) {
    __m256i b = bits_of(bits), v = _mm256_blendv_epi8(_mm256_shuffle_epi8(t0, low), _mm256_shuffle_epi8(t1, low), b);
    return wide ? _mm256_blendv_epi8(v, _mm256_blendv_epi8(_mm256_shuffle_epi8(t2, low), _mm256_shuffle_epi8(t3, low), b), bits_of(bits + 4)) : v;
}
static inline __attribute__((always_inline)) void band(const uint8_t *c, const uint8_t *t, int cols, const float *mul, float *y, const float *scale, int bits) {
    const __m256i low = _mm256_set1_epi8(15);
    const int wide = bits == 6, cell = wide ? 48 : 40;
    __m256 r[8];
    for (int i = 0; i < 8; i++) r[i] = _mm256_setzero_ps();
    for (int left = cols / 2; left > 0; left -= SPAN / 2, mul++) {
        int n = left < SPAN / 2 ? left : SPAN / 2;
        __m256i s[2] = { _mm256_setzero_si256(), _mm256_setzero_si256() }, o[2] = { s[0], s[0] }; /* sums of all bytes in pairs, and of the odd ones */
        for (int j = 0; j < n; j++, c += cell, t += (size_t)1 << bits) {
            __builtin_prefetch(c + AHEAD);
            __m256i x = _mm256_loadu_si256((const __m256i *)c), t0 = table(t, 0), t1 = table(t, 1), t2 = wide ? table(t, 2) : t0, t3 = wide ? table(t, 3) : t0;
            __m256i v = look_up(t0, t1, t2, t3, _mm256_and_si256(x, low), c + 32, wide), w = look_up(t0, t1, t2, t3, _mm256_and_si256(_mm256_srli_epi16(x, 4), low), c + (wide ? 40 : 36), wide);
            s[0] = _mm256_add_epi16(s[0], v); o[0] = _mm256_add_epi16(o[0], _mm256_srli_epi16(v, 8));
            s[1] = _mm256_add_epi16(s[1], w); o[1] = _mm256_add_epi16(o[1], _mm256_srli_epi16(w, 8));
        }
        const __m256i bias = _mm256_set1_epi32(128 * n);
        const __m256 k = _mm256_set1_ps(*mul);
        for (int h = 0; h < 2; h++) {
            __m256i e = _mm256_sub_epi16(s[h], _mm256_slli_epi16(o[h], 8)), l = _mm256_unpacklo_epi16(e, o[h]), u = _mm256_unpackhi_epi16(e, o[h]);
#define ADD(i, q) r[4 * h + i] = _mm256_fmadd_ps(_mm256_cvtepi32_ps(_mm256_sub_epi32(_mm256_cvtepu16_epi32(q), bias)), k, r[4 * h + i])
            ADD(0, _mm256_castsi256_si128(l)); ADD(1, _mm256_castsi256_si128(u)); ADD(2, _mm256_extracti128_si256(l, 1)); ADD(3, _mm256_extracti128_si256(u, 1));
#undef ADD
        }
    }
    for (int i = 0; i < 8; i++) _mm256_storeu_ps(y + 8 * i, _mm256_mul_ps(r[i], _mm256_loadu_ps(scale + 8 * i)));
}
void mat_band(const Mat *m, const uint8_t *t, const Spans *sp, int g, float *y) {
    const uint8_t *c = m->code + mat_bytes(g * BAND, m->cols, m->bits);
    if (m->bits == 6) band(c, t, m->cols, sp->mul, y, m->scale + g * BAND, 6); else band(c, t, m->cols, sp->mul, y, m->scale + g * BAND, 5);
}
#else
static void codes(const uint8_t *c, int bits, uint8_t out[BAND]) { /* of one cell */
    for (int r = 0; r < 32; r++) { out[r] = c[r] & 15; out[32 + r] = c[r] >> 4; }
    for (int h = 0; h < 2; h++) for (int b = 4; b < bits; b++) for (int n = 0; n < 32; n++) out[32 * h + bit_row(n)] |= (uint8_t)((c[32 + 4 * (h * (bits - 4) + b - 4) + (n >> 3)] >> (n & 7) & 1) << b);
}
void mat_band(const Mat *m, const uint8_t *t, const Spans *sp, int g, float *y) {
    const uint8_t *c = m->code + mat_bytes(g * BAND, m->cols, m->bits);
    uint8_t code[BAND];
    for (int r = 0; r < BAND; r++) y[r] = 0;
    for (int f = 0, s = 0; f < m->cols; f += SPAN, s++) {
        int part[BAND] = { 0 }, end = f + SPAN < m->cols ? f + SPAN : m->cols;
        for (int i = f; i < end; i += 2, c += cell_bytes(m->bits), t += 1 << m->bits) { codes(c, m->bits, code); for (int r = 0; r < BAND; r++) part[r] += t[code[r]] - 128; }
        for (int r = 0; r < BAND; r++) y[r] += (float)part[r] * sp->mul[s];
    }
    for (int r = 0; r < BAND; r++) y[r] *= m->scale[g * BAND + r];
}
#endif

/* ---- many inputs ----
 * The weights of 32 rows and 256 columns are written out once, as numbers from 1 to 255, and used for every input. */
#define PART 256
void many_new(Many *q, int most, int cols, void *(*memory)(size_t)) {
    size_t parts = (size_t)most * (size_t)(cols / PART);
    *q = (Many){ most, cols, memory(parts * PART), memory(parts * sizeof(float)), memory(parts * sizeof(int32_t)) };
}
void many_fill(Many *q, int i, const float *x) {
    for (int b = 0; b < q->cols / PART; b++, x += PART) {
        int at = b * q->n + i;
        int8_t *o = q->x + (size_t)at * PART;
        float top = largest(x, PART) + 1e-20f, k = 64.f / top; /* 255 * 64 * 2 still fits in 16 bits */
        int32_t sum = 0;
        for (int j = 0; j < PART; j++) { int v = (int)__builtin_rintf(x[j] * k); o[j] = (int8_t)v; sum += v; }
        q->mul[at] = top / 64.f; q->sum[at] = sum;
    }
}
#ifdef __AVX2__
static void write_out(const uint8_t *c, int bits, int half, const uint8_t *b0, const uint8_t *b1, uint8_t *out) { /* four columns of a row side by side */
    const __m256i low = _mm256_set1_epi8(15);
    const int wide = bits == 6;
    const size_t cell = cell_bytes(bits);
    const uint8_t *b = c + 32 + (half ? 4 * (bits - 4) : 0);
    __m256i A[4], B[4];
    for (int i = 0; i < 4; i++) { A[i] = table(b0, wide ? i : i & 1); B[i] = table(b1, wide ? i : i & 1); }
    for (int j = 0; j < PART / 2; j += 2, c += 2 * cell, b += 2 * cell, out += 128) {
        __m256i e[2], o[2];
        for (int k = 0; k < 2; k++) {
            __m256i x = _mm256_loadu_si256((const __m256i *)(c + (size_t)k * cell)), l = _mm256_and_si256(half ? _mm256_srli_epi16(x, 4) : x, low);
            e[k] = look_up(A[0], A[1], A[2], A[3], l, b + (size_t)k * cell, wide); o[k] = look_up(B[0], B[1], B[2], B[3], l, b + (size_t)k * cell, wide);
        }
        __m256i l0 = _mm256_unpacklo_epi8(e[0], o[0]), h0 = _mm256_unpackhi_epi8(e[0], o[0]), l1 = _mm256_unpacklo_epi8(e[1], o[1]), h1 = _mm256_unpackhi_epi8(e[1], o[1]);
        _mm256_store_si256((__m256i *)out, _mm256_unpacklo_epi16(l0, l1)); _mm256_store_si256((__m256i *)(out + 32), _mm256_unpackhi_epi16(l0, l1));
        _mm256_store_si256((__m256i *)(out + 64), _mm256_unpacklo_epi16(h0, h1)); _mm256_store_si256((__m256i *)(out + 96), _mm256_unpackhi_epi16(h0, h1));
    }
}
#ifdef __AVXVNNI__
#define PLUS_DOT(s, w, q) _mm256_dpbusd_avx_epi32(s, w, q)
#else
#define PLUS_DOT(s, w, q) _mm256_add_epi32(s, _mm256_madd_epi16(_mm256_maddubs_epi16(w, q), _mm256_set1_epi16(1)))
#endif
static inline void dot_rows(const uint8_t *w, const int8_t *x, int32_t sum, float mul, float *y) { /* y: rows 0-3 and 16-19, 4-7 and 20-23, ... */
    __m256i a = _mm256_setzero_si256(), b = a, c = a, d = a;
    for (int j = 0; j < PART; j += 4, w += 128) {
        int v;
        memcpy(&v, x + j, 4);
        __m256i q = _mm256_set1_epi32(v);
        a = PLUS_DOT(a, _mm256_load_si256((const __m256i *)w), q); b = PLUS_DOT(b, _mm256_load_si256((const __m256i *)(w + 32)), q);
        c = PLUS_DOT(c, _mm256_load_si256((const __m256i *)(w + 64)), q); d = PLUS_DOT(d, _mm256_load_si256((const __m256i *)(w + 96)), q);
    }
    const __m256i bias = _mm256_set1_epi32(128 * sum);
    const __m256 k = _mm256_set1_ps(mul);
#define ADD(i, v) _mm256_store_ps(y + 8 * i, _mm256_fmadd_ps(_mm256_cvtepi32_ps(_mm256_sub_epi32(v, bias)), k, _mm256_load_ps(y + 8 * i)))
    ADD(0, a); ADD(1, b); ADD(2, c); ADD(3, d);
#undef ADD
}
#endif
void mat_band_many(const Mat *m, const Many *q, const int *which, int n, int g, float *y) {
    uint8_t w[32 * PART] __attribute__((aligned(64))), b0[64], b1[64];
    float acc[64][32] __attribute__((aligned(64)));
    const uint8_t *code = m->code + mat_bytes(g * BAND, m->cols, m->bits);
    for (int i = 0; i < 1 << m->bits; i++) { int c = book_at(i); b0[c] = (uint8_t)(m->book[2 * i] + 128); b1[c] = (uint8_t)(m->book[2 * i + 1] + 128); }
    for (int f = 0; f < n; f += 64, y += 64 * BAND) /* as many as fit in the fastest memory */
        for (int half = 0; half < 2; half++) {
            int k = n - f < 64 ? n - f : 64;
            const float *s = m->scale + g * BAND + 32 * half;
            memset(acc, 0, sizeof acc[0] * (size_t)k);
            for (int b = 0; b < m->cols / PART; b++) {
                const uint8_t *c = code + mat_bytes(BAND, PART, m->bits) * (size_t)b;
#ifdef __AVX2__
                write_out(c, m->bits, half, b0, b1, w);
                for (int i = 0; i < k; i++) { size_t at = (size_t)b * (size_t)q->n + (size_t)(which ? which[f + i] : f + i); dot_rows(w, q->x + at * PART, q->sum[at], q->mul[at], acc[i]); }
#else
                uint8_t cd[BAND];
                for (int j = 0; j < PART / 2; j++, c += cell_bytes(m->bits)) { codes(c, m->bits, cd); for (int r = 0; r < 32; r++) { w[r * PART + 2 * j] = b0[cd[32 * half + r]]; w[r * PART + 2 * j + 1] = b1[cd[32 * half + r]]; } }
                for (int i = 0; i < k; i++) {
                    size_t at = (size_t)b * (size_t)q->n + (size_t)(which ? which[f + i] : f + i);
                    const int8_t *x = q->x + at * PART;
                    for (int r = 0; r < 32; r++) { int32_t t = 0; for (int j = 0; j < PART; j++) t += w[r * PART + j] * x[j]; acc[i][r] += (float)(t - 128 * q->sum[at]) * q->mul[at]; }
                }
#endif
            }
            for (int i = 0; i < k; i++) {
                float *o = y + i * BAND + 32 * half;
#ifdef __AVX2__
                __m256 p[4];
                for (int j = 0; j < 4; j++) p[j] = _mm256_load_ps(acc[i] + 8 * j);
                _mm256_storeu_ps(o, _mm256_mul_ps(_mm256_permute2f128_ps(p[0], p[1], 0x20), _mm256_loadu_ps(s)));
                _mm256_storeu_ps(o + 8, _mm256_mul_ps(_mm256_permute2f128_ps(p[2], p[3], 0x20), _mm256_loadu_ps(s + 8)));
                _mm256_storeu_ps(o + 16, _mm256_mul_ps(_mm256_permute2f128_ps(p[0], p[1], 0x31), _mm256_loadu_ps(s + 16)));
                _mm256_storeu_ps(o + 24, _mm256_mul_ps(_mm256_permute2f128_ps(p[2], p[3], 0x31), _mm256_loadu_ps(s + 24)));
#else
                for (int r = 0; r < 32; r++) o[r] = acc[i][r] * s[r];
#endif
            }
        }
}
