#include "matrix.h"
#include "num.h"
#ifdef __AVX2__
#include <immintrin.h>
#endif

/* ---- the order in memory ----
 * A cell is 64 rows of two columns. Byte r of it holds the low halves of rows r and 32 + r. Bit n of the 4 bytes that
 * follow, for each further bit of 32 rows, belongs to row 4 * (7 - n % 8) + n / 8: when each of eight copies is shifted
 * by one more than the last, every row's bit arrives at the top of its own byte.
 * At 4 bits there are only the low halves. If each column has its own 4, the columns stand one after the other like that.
 * At 3 bits every half has a bit to spare: three cells are written like those of 4 bits, and the fourth is in what they spare. */
static inline int bit_row(int n) { return 4 * (7 - (n & 7)) + (n >> 3); }
__attribute__((unused)) static void repack_plain(const uint8_t *const row[BAND], int bits, uint8_t *out) {
    uint8_t c[BAND][32];
    for (int r = 0; r < BAND; r++) {
        const uint8_t *p = row[r];
        if (bits == 3) { for (int j = 0; j < 32; j++) c[r][j] = (uint8_t)((p[j & 7] >> (2 * (j >> 3)) & 3) | (p[8 + (j >> 3)] >> (j & 7) & 1) << 2); continue; }
        for (int j = 0; j < 16; j++) { c[r][j] = p[j] & 15; c[r][16 + j] = p[j] >> 4; }
        if (bits == 6) for (int j = 0; j < 32; j++) c[r][j] |= (uint8_t)((p[16 + (j & 7)] >> (2 * (j >> 3)) & 3) << 4);
        if (bits == 5) for (int j = 0; j < 32; j++) c[r][j] |= (uint8_t)((p[16 + (j >> 3)] >> (j & 7) & 1) << 4);
    }
    if (bits == 3) {
        for (int j = 0; j < 32; j += 4) for (int b = 0; b < 3; b++) for (int r = 0; r < 32; r++)
            *out++ = (uint8_t)(c[r][j + b] | (c[r][j + 3] >> b & 1) << 3 | c[r + 32][j + b] << 4 | (c[r + 32][j + 3] >> b & 1) << 7);
        return;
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
static inline __m128i low_halves(const uint8_t *p, int bits) { /* byte j: numbers j and 16 + j of a row */
    if (bits > 3) return _mm_loadu_si128((const __m128i *)p);
    const __m128i two = _mm_set1_epi8(0x33), each = _mm_set1_epi64x((long long)0x8040201008040201ull);
    __m128i a = _mm_loadl_epi64((const __m128i *)p), c = _mm_loadu_si32(p + 8);
    a = _mm_unpacklo_epi64(_mm_and_si128(a, two), _mm_and_si128(_mm_srli_epi16(a, 2), two));
    __m128i l = _mm_shuffle_epi8(c, _mm_set_epi64x(0x0101010101010101, 0)), h = _mm_shuffle_epi8(c, _mm_set_epi64x(0x0303030303030303, 0x0202020202020202));
    l = _mm_and_si128(_mm_cmpeq_epi8(_mm_and_si128(l, each), each), _mm_set1_epi8(4)); h = _mm_and_si128(_mm_cmpeq_epi8(_mm_and_si128(h, each), each), _mm_set1_epi8(0x40));
    return _mm_or_si128(a, _mm_or_si128(l, h));
}
static void repack_fast(const uint8_t *const row[BAND], int bits, uint8_t *to) {
    const __m128i low = _mm_set1_epi8(15), high = _mm_set1_epi8((char)0xf0);
    uint8_t part[32 * 32] __attribute__((aligned(32))), *out = bits == 3 ? part : to;
    const size_t cell = bits == 3 ? 32 : cell_bytes(bits);
    for (int half = 0; half < 2; half++) { /* bytes 0-15 of the cells, then 16-31 */
        __m256i v[16];
        for (int r = 0; r < 16; r++) {
            __m128i a = low_halves(row[16 * half + r], bits), b = low_halves(row[32 + 16 * half + r], bits);
            v[r] = _mm256_set_m128i(_mm_or_si128(_mm_and_si128(_mm_srli_epi16(a, 4), low), _mm_and_si128(b, high)), _mm_or_si128(_mm_and_si128(a, low), _mm_and_si128(_mm_slli_epi16(b, 4), high)));
        }
        turn16(v);
        for (int j = 0; j < 16; j++) {
            _mm_storeu_si128((__m128i *)(out + cell * (size_t)j + 16 * half), _mm256_castsi256_si128(v[j]));
            _mm_storeu_si128((__m128i *)(out + cell * (size_t)(16 + j) + 16 * half), _mm256_extracti128_si256(v[j], 1));
        }
    }
    if (bits == 3) for (int j = 0; j < 32; j += 4) {
        const __m256i *c = (const __m256i *)part + j, one = _mm256_set1_epi8(0x11);
        for (int b = 0; b < 3; b++, to += 32) _mm256_storeu_si256((__m256i *)to, _mm256_or_si256(c[b], _mm256_slli_epi16(_mm256_and_si256(_mm256_srl_epi16(c[3], _mm_cvtsi32_si128(b)), one), 3)));
    }
    if (bits > 4) for (int half = 0; half < 2; half++) {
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
    if (bits == 8) { bits = 4; cols *= 2; } /* in the file too, a column with its own 4 bits stands where two columns would */
    size_t part = (size_t)bits * 4, strip = (size_t)(cols / 64) * 4 * part; /* 64 columns of a row; four rows together */
    out += mat_bytes(from, cols, bits);
    for (int g = from; g < to; g += BAND)
        for (int k = 0; k < cols / 64; k++, out += 32 * cell_bytes(bits)) {
            for (int i = 0; i < BAND; i++) { int r = mat_row(rows, halves, g + i); row[i] = file + (size_t)(r / 4) * strip + (size_t)k * 4 * part + (size_t)(r & 3) * part; }
#ifdef __AVX2__
            repack_fast(row, bits, out);
#else
            repack_plain(row, bits, out);
#endif
        }
}
/* The tables are filled 32 entries at a time out of four groups of 8, and packing works within each half. Where 16
 * entries are enough, the halves are the tables of two neighbouring cells. */
static inline int book_at(int i) { return (i & ~31) + ((i & 4) ? 16 : 0) + (i & 3) + (i >> 1 & 12); }
void mat_book(const int8_t *file, int bits, int16_t *out) { /* in the file: all first weights, then all second ones */
    int n = 1 << bits;
    for (int i = 0; i < BOOK / 2; i++) {
        int c = book_at(i);
        if (bits == 8) { out[2 * i] = c & 16 ? 0 : file[c & 15]; out[2 * i + 1] = c & 16 ? file[c & 15] : 0; }
        else { out[2 * i] = file[c & (n - 1)]; out[2 * i + 1] = file[n + (c & (n - 1))]; }
    }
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

/* ---- one input, or a few ----
 * For every pair of inputs a table with what each pair of the book would add, as numbers from 1 to 255 around 128. */
void mat_tables(const Mat *m, const float *x, uint8_t *t, Spans *sp, int s) {
    int n = m->bits == 6 ? 64 : 32, two = m->bits < 5, top0 = 1, top1 = 1, from = s * SPAN, to = from + SPAN < m->cols ? from + SPAN : m->cols;
    t += (size_t)from / 2 * lookup_bytes(m->bits);
    for (int i = 0; i < n; i++) {
        int a = m->book[2 * i], b = m->book[2 * i + 1];
        if (a < 0) a = -a;
        if (b < 0) b = -b;
        if (a > top0) top0 = a;
        if (b > top1) top1 = b;
    }
    float bound = 1e-20f, near = largest(x + from, to - from) + 1e-20f;
    if (m->bits == 8) bound += near * (float)(top0 > top1 ? top0 : top1);
    else for (int i = from; i < to; i += 2) { float a = fabsf(x[i]) * (float)top0 + fabsf(x[i + 1]) * (float)top1; bound = a > bound ? a : bound; }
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
        for (int j = 0; j < 8; j += 1 + two) {
            __m256i v = _mm256_set_m128i(_mm_set1_epi32(pair[j + two]), _mm_set1_epi32(pair[j]));
            for (int c = 0; c < n; c += 32, t += 32) {
#define P(o) _mm256_srai_epi32(_mm256_add_epi32(_mm256_madd_epi16(_mm256_loadu_si256(book + (c >> 3) + o), v), half), 12)
                __m256i lo = _mm256_packs_epi32(P(0), P(1)), hi = _mm256_packs_epi32(P(2), P(3));
#undef P
                _mm256_storeu_si256((__m256i *)t, _mm256_xor_si256(_mm256_packs_epi16(lo, hi), mid));
            }
        }
    }
#else
    for (int i = from; i < to; i += 2 + 2 * two, t += n)
        for (int c = 0; c < n; c++) {
            const float *p = x + i + (two && c & 4 ? 2 : 0); /* book_at sends these to the second half */
            int v = (int)((m->book[2 * c] * lrintf(p[0] * k) + m->book[2 * c + 1] * lrintf(p[1] * k) + 2048) >> 12);
            t[book_at(c)] = (uint8_t)(v + 128);
        }
#endif
}

#ifdef __AVX2__
#define AHEAD 6144 /* bytes: what comes next is asked for while this is worked on */
#define ALWAYS static inline __attribute__((always_inline))
typedef struct { __m256i s[2], o[2]; } Sums; /* for 32 rows each: all bytes in pairs, and the odd ones alone */
ALWAYS void plus(Sums *a, int h, __m256i v) { a->s[h] = _mm256_add_epi16(a->s[h], v); a->o[h] = _mm256_add_epi16(a->o[h], _mm256_srli_epi16(v, 8)); }
ALWAYS __m256i bits_of(const uint8_t *p) { int v; memcpy(&v, p, 4); return _mm256_sllv_epi32(_mm256_set1_epi32(v), _mm256_set_epi32(7, 6, 5, 4, 3, 2, 1, 0)); }
ALWAYS __m256i table(const uint8_t *t, int i) { return _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *)(t + 16 * i))); }
ALWAYS __m256i half_of(__m256i x, int half) { return _mm256_and_si256(half ? _mm256_srli_epi16(x, 4) : x, _mm256_set1_epi8(15)); }
ALWAYS __m256i low_of(const uint8_t *c, int bits, int cell) { /* the low halves of a cell, counted from c */
    if (bits != 3) return _mm256_loadu_si256((const __m256i *)(c + (size_t)cell * (bits == 8 ? 32 : cell_bytes(bits))));
    const __m256i *p = (const __m256i *)(c + (size_t)(cell >> 2) * 96), spare = _mm256_set1_epi8((char)0x88);
    if ((cell & 3) < 3) return _mm256_loadu_si256(p + (cell & 3));
    __m256i a = _mm256_and_si256(_mm256_loadu_si256(p), spare), b = _mm256_and_si256(_mm256_loadu_si256(p + 1), spare), d = _mm256_and_si256(_mm256_loadu_si256(p + 2), spare);
    return _mm256_or_si256(_mm256_srli_epi16(a, 3), _mm256_or_si256(_mm256_srli_epi16(b, 2), _mm256_srli_epi16(d, 1)));
}
/* t: 16 entries for 4 bits and less, 32 for 5, 64 for 6, where b and d hold the further bits of these 32 rows. Entries 8-15
 * of a table for 3 bits repeat the first 8, so the spare bit does not matter. */
ALWAYS __m256i look_up(const uint8_t *t, __m256i low, __m256i b, __m256i d, int bits) {
    __m256i v = _mm256_shuffle_epi8(table(t, 0), low);
    if (bits == 5 || bits == 6) v = _mm256_blendv_epi8(v, _mm256_shuffle_epi8(table(t, 1), low), b);
    return bits == 6 ? _mm256_blendv_epi8(v, _mm256_blendv_epi8(_mm256_shuffle_epi8(table(t, 2), low), _mm256_shuffle_epi8(table(t, 3), low), b), d) : v;
}
/* What n cells of a band add, for one input or for two. next: where the codes go on after these. */
ALWAYS void cells(const uint8_t *c, const uint8_t *next, int n, int bits, int two, const uint8_t *const *t, const float *k, float *const *y) {
    const int step = bits == 3 ? 4 : 1, wide = bits == 6, more = bits > 4;
    const size_t cell = cell_bytes(bits), size = lookup_bytes(bits);
    const uint8_t *end = c + cell * (size_t)n;
    const ptrdiff_t jump = next - end, ahead = end - c < AHEAD ? end - c : AHEAD;
    Sums a[2];
    memset(a, 0, sizeof a);
    for (int j = 0; j < n; j += step, c += cell * (size_t)step) {
        const uint8_t *soon = c + ahead;
        __builtin_prefetch(soon < end ? soon : soon + jump);
        if (bits == 3) __builtin_prefetch((soon < end ? soon : soon + jump) + 64);
        __m256i b[4];
        if (more) for (int e = 0; e < (wide ? 4 : 2); e++) b[e] = bits_of(c + 32 + 4 * e);
        else b[0] = b[1] = b[2] = b[3] = _mm256_setzero_si256();
        for (int e = 0; e < step; e++) {
            __m256i x = low_of(c, bits, e), l = half_of(x, 0), h = half_of(x, 1);
            for (int i = 0; i <= two; i++) {
                const uint8_t *q = t[i] + size * (size_t)(j + e);
                plus(&a[i], 0, look_up(q, l, b[0], b[1], bits));
                plus(&a[i], 1, look_up(q, h, wide ? b[2] : b[1], b[3], bits));
            }
        }
    }
    const __m256i bias = _mm256_set1_epi32(128 * n);
    for (int i = 0; i <= two; i++) for (int h = 0; h < 2; h++) {
        const __m256 by = _mm256_set1_ps(k[i]);
        float *o = y[i] + 32 * h;
        __m256i e = _mm256_sub_epi16(a[i].s[h], _mm256_slli_epi16(a[i].o[h], 8)), l = _mm256_unpacklo_epi16(e, a[i].o[h]), u = _mm256_unpackhi_epi16(e, a[i].o[h]);
#define ADD(r, q) _mm256_storeu_ps(o + r, _mm256_fmadd_ps(_mm256_cvtepi32_ps(_mm256_sub_epi32(_mm256_cvtepu16_epi32(q), bias)), by, _mm256_loadu_ps(o + r)))
        ADD(0, _mm256_castsi256_si128(l)); ADD(8, _mm256_castsi256_si128(u)); ADD(16, _mm256_extracti128_si256(l, 1)); ADD(24, _mm256_extracti128_si256(u, 1));
#undef ADD
    }
}
static void span_sum(const Mat *m, const uint8_t *c, const uint8_t *next, int cols, int inputs, const uint8_t *const *t, const float *k, float *const *y) {
    int two = inputs > 1, n = cols / 2;
#define KIND(b) case b: if (two) cells(c, next, n, b, 1, t, k, y); else cells(c, next, n, b, 0, t, k, y); return
    switch (m->bits) {
    KIND(3); KIND(4); KIND(5); KIND(6);
    case 8: for (int f = 0; f < 2; f++, c += 32 * (size_t)n) { /* twice as many lookups as fit in a sum, so two sums */
            const uint8_t *q[2] = { t[0] + 16 * (size_t)(f * n), two ? t[1] + 16 * (size_t)(f * n) : NULL };
            const uint8_t *then = f ? next : c + 32 * (size_t)n;
            if (two) cells(c, then, n, 4, 1, q, k, y); else cells(c, then, n, 4, 0, q, k, y);
        }
    }
#undef KIND
}
#else
static void codes(const uint8_t *band, int bits, int pair, uint8_t out[BAND]) { /* of two columns; if each has its own 4 bits, the second one is the upper half */
    const uint8_t *c = band + (bits == 3 ? (size_t)(pair / 4) * 96 : (size_t)pair * cell_bytes(bits));
    for (int r = 0; r < BAND; r++) {
        int i = r % 32, h = r / 32 * 4;
        if (bits == 3) out[r] = (uint8_t)(pair % 4 < 3 ? c[pair % 4 * 32 + i] >> h & 7 : (c[i] >> (h + 3) & 1) | (c[32 + i] >> (h + 3) & 1) << 1 | (c[64 + i] >> (h + 3) & 1) << 2);
        else out[r] = (uint8_t)((c[i] >> h & 15) | (bits == 8 ? (c[32 + i] >> h & 15) << 4 : 0));
    }
    if (bits == 5 || bits == 6) for (int h = 0; h < 2; h++) for (int b = 4; b < bits; b++) for (int n = 0; n < 32; n++) out[32 * h + bit_row(n)] |= (uint8_t)((c[32 + 4 * (h * (bits - 4) + b - 4) + (n >> 3)] >> (n & 7) & 1) << b);
}
static void span_sum(const Mat *m, const uint8_t *c, const uint8_t *next, int cols, int inputs, const uint8_t *const *t, const float *k, float *const *y) {
    uint8_t code[BAND];
    int part[2][BAND] = { { 0 } };
    (void)next;
    for (int j = 0; j < cols / 2; j++) {
        codes(c, m->bits, j, code);
        for (int i = 0; i < inputs; i++) {
            const uint8_t *q = t[i] + lookup_bytes(m->bits) * (size_t)j;
            for (int r = 0; r < BAND; r++) part[i][r] += m->bits == 8 ? q[code[r] & 15] + q[16 + (code[r] >> 4)] - 256 : q[code[r]] - 128;
        }
    }
    for (int i = 0; i < inputs; i++) for (int r = 0; r < BAND; r++) y[i][r] += (float)part[i][r] * k[i];
}
#endif
void mat_bands(const Mat *m, const uint8_t *table, size_t step, const Spans *sp, int n, int from, int to, const uint8_t *then, float *y) {
    const size_t line = mat_bytes(BAND, m->cols, m->bits), span = mat_bytes(BAND, SPAN, m->bits), entries = SPAN / 2 * lookup_bytes(m->bits);
    const int bands = to - from, spans = mat_spans(m->cols);
    const uint8_t *code = m->code + line * (size_t)from;
    memset(y, 0, sizeof(float) * (size_t)(n * bands) * BAND);
    for (int s = 0; s < spans; s++) /* the tables of one span stay in the fastest memory while all these bands use them */
        for (int g = 0; g < bands; g++) {
            const uint8_t *c = code + line * (size_t)g + span * (size_t)s, *next = g + 1 < bands ? c + line : s + 1 < spans || !then ? code + span * (size_t)(s + 1) : then;
            int cols = m->cols - s * SPAN < SPAN ? m->cols - s * SPAN : SPAN;
            for (int i = 0; i < n; i += 2) { /* two at a time: then all sums have a register */
                int k = n - i < 2 ? 1 : 2;
                const uint8_t *t[2] = { table + step * (size_t)i + entries * (size_t)s, k > 1 ? table + step * (size_t)(i + 1) + entries * (size_t)s : NULL };
                const float by[2] = { sp[i].mul[s], k > 1 ? sp[i + 1].mul[s] : 0 };
                float *o[2] = { y + (size_t)(i * bands + g) * BAND, k > 1 ? y + (size_t)((i + 1) * bands + g) * BAND : NULL };
                span_sum(m, c, next, cols, k, t, by, o);
            }
        }
    const float *scale = m->scale + from * BAND;
    for (int i = 0; i < n; i++, y += bands * BAND) for (int r = 0; r < bands * BAND; r += 8) save8(y + r, load8(y + r) * load8(scale + r));
}
void mat_band(const Mat *m, const uint8_t *table, const Spans *sp, int g, float *y) { mat_bands(m, table, 0, sp, 1, g, g + 1, NULL, y); }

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
ALWAYS void write_kind(const uint8_t *c, int bits, int half, const uint8_t *b0, const uint8_t *b1, uint8_t *out) { /* four columns of a row side by side */
    for (int j = 0; j < PART / 2; j += 2, out += 128) {
        __m256i e[2], o[2];
        for (int k = 0; k < 2; k++) {
            __m256i b = _mm256_setzero_si256(), d = b;
            if (bits == 8) { e[k] = look_up(b0, half_of(low_of(c, 8, 2 * (j + k)), half), b, d, 4); o[k] = look_up(b1 + 16, half_of(low_of(c, 8, 2 * (j + k) + 1), half), b, d, 4); continue; }
            __m256i l = half_of(low_of(c, bits, j + k), half);
            if (bits > 4) { const uint8_t *p = c + (size_t)(j + k) * cell_bytes(bits) + 32 + (half ? 4 * (bits - 4) : 0); b = bits_of(p); if (bits == 6) d = bits_of(p + 4); }
            e[k] = look_up(b0, l, b, d, bits); o[k] = look_up(b1, l, b, d, bits);
        }
        __m256i l0 = _mm256_unpacklo_epi8(e[0], o[0]), h0 = _mm256_unpackhi_epi8(e[0], o[0]), l1 = _mm256_unpacklo_epi8(e[1], o[1]), h1 = _mm256_unpackhi_epi8(e[1], o[1]);
        _mm256_store_si256((__m256i *)out, _mm256_unpacklo_epi16(l0, l1)); _mm256_store_si256((__m256i *)(out + 32), _mm256_unpackhi_epi16(l0, l1));
        _mm256_store_si256((__m256i *)(out + 64), _mm256_unpacklo_epi16(h0, h1)); _mm256_store_si256((__m256i *)(out + 96), _mm256_unpackhi_epi16(h0, h1));
    }
}
static void write_out(const uint8_t *c, int bits, int half, const uint8_t *b0, const uint8_t *b1, uint8_t *out) {
    switch (bits) {
    case 3: write_kind(c, 3, half, b0, b1, out); break;
    case 4: write_kind(c, 4, half, b0, b1, out); break;
    case 5: write_kind(c, 5, half, b0, b1, out); break;
    case 6: write_kind(c, 6, half, b0, b1, out); break;
    case 8: write_kind(c, 8, half, b0, b1, out); break;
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
    for (int i = 0; i < BOOK / 2; i++) { int c = book_at(i); b0[c] = (uint8_t)(m->book[2 * i] + 128); b1[c] = (uint8_t)(m->book[2 * i + 1] + 128); }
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
                for (int j = 0; j < PART / 2; j++) {
                    codes(c, m->bits, j, cd);
                    for (int r = 0; r < 32; r++) { int v = cd[32 * half + r], own = m->bits == 8; w[r * PART + 2 * j] = b0[own ? v & 15 : v]; w[r * PART + 2 * j + 1] = b1[own ? 16 + (v >> 4) : v]; }
                }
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
