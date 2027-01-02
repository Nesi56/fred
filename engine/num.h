/* Eight numbers at a time, written once for every kind of processor. */
#ifndef FRED_NUM_H
#define FRED_NUM_H
#include <math.h>
#include <stdint.h>
#include <string.h>

typedef float F8 __attribute__((vector_size(32), aligned(4), may_alias));
typedef int32_t I8 __attribute__((vector_size(32), aligned(4), may_alias));
typedef uint16_t H8 __attribute__((vector_size(16), aligned(2), may_alias));
typedef int8_t B8 __attribute__((vector_size(8), aligned(1), may_alias));
#define MIX(v, ...) __builtin_shufflevector(v, v, __VA_ARGS__)

static inline F8 load8(const float *p) { return *(const F8 *)p; }
static inline void save8(float *p, F8 v) { *(F8 *)p = v; }
static inline F8 same8(float x) { return (F8){ x, x, x, x, x, x, x, x }; }
static inline F8 brain8(const uint16_t *p) { return (F8)(__builtin_convertvector(*(const H8 *)p, I8) << 16); } /* the exact weights: the upper half of a float */
static inline F8 byte8(const int8_t *p) { return __builtin_convertvector(__builtin_convertvector(*(const B8 *)p, I8), F8); }
static inline F8 abs8(F8 v) { return (F8)((I8)v & 0x7fffffff); }
static inline F8 pick8(I8 m, F8 a, F8 b) { return (F8)(((I8)a & m) | ((I8)b & ~m)); }
static inline F8 max8(F8 a, F8 b) { return pick8(a > b, a, b); }
static inline F8 min8(F8 a, F8 b) { return pick8(a < b, a, b); }
static inline F8 fused8(F8 a, F8 b, F8 c) { /* a * b + c, rounded once. Said outright where two loops have to give the same last bit */
#ifdef __FMA__
    return (F8)__builtin_ia32_vfmaddps256(a, b, c);
#else
    return a * b + c;
#endif
}
static inline float sum8(F8 v) { v = v + MIX(v, 4, 5, 6, 7, 0, 1, 2, 3); v = v + MIX(v, 2, 3, 0, 1, 6, 7, 4, 5); return v[0] + v[1]; }
static inline F8 exp8(F8 x) {
    x = min8(max8(x, same8(-87.f)), same8(88.f));
    F8 k = x * 1.44269504f + 12582912.f; /* rounds to a whole number of doublings */
    I8 n = (I8)k - 0x4b400000;
    k -= 12582912.f;
    F8 r = x - k * 0.693359375f + k * 2.12194440e-4f;
    F8 p = 1.f + r * (1.f + r * (0.5f + r * (0.16666667f + r * (0.041666667f + r * (0.0083333333f + r * 0.0013888889f)))));
    return p * (F8)((n + 127) << 23);
}
static inline F8 sigmoid8(F8 x) { return 1.f / (1.f + exp8(-x)); }
static inline F8 silu8(F8 x) { return x / (1.f + exp8(-x)); }

static inline float dot(const float *a, const float *b, int n) {
    F8 s = { 0 }, t = { 0 }, u = { 0 }, v = { 0 };
    for (int i = 0; i < n; i += 32) { s += load8(a + i) * load8(b + i); t += load8(a + i + 8) * load8(b + i + 8); u += load8(a + i + 16) * load8(b + i + 16); v += load8(a + i + 24) * load8(b + i + 24); }
    return sum8(s + t + u + v);
}
static inline float dot_brain(const uint16_t *a, const float *b, int n) {
    F8 s = { 0 }, t = { 0 }, u = { 0 }, v = { 0 };
    for (int i = 0; i < n; i += 32) { __builtin_prefetch(a + i + 2048); /* the next row of a big table: the processor itself does not look beyond its page */ s += brain8(a + i) * load8(b + i); t += brain8(a + i + 8) * load8(b + i + 8); u += brain8(a + i + 16) * load8(b + i + 16); v += brain8(a + i + 24) * load8(b + i + 24); }
    return sum8(s + t + u + v);
}
static inline float half_to_float(uint16_t h) { /* 16-bit floats, as the scales are stored */
    int e = h >> 10 & 31, m = h & 1023;
    float f = e == 31 ? (m ? NAN : INFINITY) : e ? ldexpf((float)(m | 1024), e - 25) : ldexpf((float)m, -24);
    return h >> 15 ? -f : f;
}
/* Brings n numbers to the size that the next part expects, then weighs each. */
static inline void level(const float *x, const float *w, int n, float *out) {
    float k = 1.f / sqrtf(dot(x, x, n) / (float)n + 1e-6f);
    for (int i = 0; i < n; i += 8) save8(out + i, load8(x + i) * k * load8(w + i));
}
#endif
