/* Every kind of packed matrix against plain multiplication. The matrices are made up, written out as the file format
 * describes them, and then go the same way as the real ones. Prints what is wrong, and nothing if all is well. */
#include "../engine/matrix.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t seed = 1;
static uint32_t any(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (uint32_t)((uint64_t)seed * n >> 32); }
static float bell(void) { float t = 0; for (int i = 0; i < 12; i++) t += (float)any(1 << 20) / (1 << 20); return t - 6; }
static void *space(size_t n) { void *p = aligned_alloc(64, (n + 63) & ~(size_t)63); memset(p, 0, (n + 63) & ~(size_t)63); return p; }

/* One row of 64 columns in the file: strips of four rows, 64 columns (or 32, if each column has its own 4 bits) at a time. */
static void put_row(uint8_t *file, int cols, int bits, int r, int block, const uint8_t *code /* 32, or 64 */) {
    int parts = bits == 8 ? 2 : 1, n = bits == 8 ? 16 : 4 * bits;
    for (int h = 0; h < parts; h++, code += 32) {
        uint8_t *p = file + ((size_t)(r / 4) * (size_t)(cols / 64 * parts) + (size_t)(block * parts + h)) * (size_t)(4 * n) + (size_t)(r % 4 * n);
        if (bits == 3) {
            for (int j = 0; j < 32; j++) { p[j % 8] |= (uint8_t)((code[j] & 3) << (j / 8 * 2)); p[8 + j / 8] |= (uint8_t)((code[j] >> 2) << (j % 8)); }
            continue;
        }
        for (int j = 0; j < 16; j++) p[j] = (uint8_t)((code[j] & 15) | (code[16 + j] & 15) << 4);
        if (bits == 5) for (int j = 0; j < 32; j++) p[16 + j / 8] |= (uint8_t)((code[j] >> 4) << (j % 8));
        if (bits == 6) for (int j = 0; j < 32; j++) p[16 + j % 8] |= (uint8_t)((code[j] >> 4) << (j / 8 * 2));
    }
}
#define MOST 7 /* the inputs are rounded to 7 or 8 bits on their way, which leaves the sums off by 1 or 2 percent */
static int check(int bits, int rows, int cols, int halves) {
    const int per = bits == 8 ? 64 : 32, values = bits == 8 ? 16 : 1 << bits;
    int8_t book[128];
    uint8_t *file = space(mat_bytes(rows, cols, bits)), *packed = space(mat_bytes(rows, cols, bits));
    float *w = space(sizeof(float) * (size_t)rows * (size_t)cols), *scale = space(sizeof(float) * (size_t)rows), *x = space(sizeof(float) * MOST * (size_t)cols);
    double *want = space(sizeof(double) * MOST * (size_t)rows);
    int16_t *bk = space(sizeof(int16_t) * BOOK);
    for (int i = 0; i < book_bytes(bits); i++) { float v = roundf(bell() * 40); book[i] = (int8_t)(v > 127 ? 127 : v < -127 ? -127 : v); }
    for (int r = 0; r < rows; r++) for (int b = 0; b < cols / 64; b++) {
        uint8_t code[64];
        for (int j = 0; j < per; j++) code[j] = (uint8_t)any((uint32_t)values);
        put_row(file, cols, bits, r, b, code);
        float *o = w + (size_t)r * (size_t)cols + b * 64;
        if (bits == 8) for (int j = 0; j < 64; j++) o[j] = book[code[j]];
        else for (int j = 0; j < 32; j++) { o[2 * j] = book[code[j]]; o[2 * j + 1] = book[values + code[j]]; }
    }
    for (int r = 0; r < rows; r++) scale[r] = 0.01f + (float)any(1000) * 1e-5f;
    for (int i = 0; i < MOST * cols; i++) x[i] = bell() * (i / cols % 2 ? 0.03f : 20.f);
    double size = 0;
    for (int i = 0; i < MOST; i++) for (int r = 0; r < rows; r++) {
        const float *row = w + (size_t)mat_row(rows, halves, r) * (size_t)cols;
        double t = 0;
        for (int c = 0; c < cols; c++) t += (double)row[c] * x[i * cols + c];
        want[i * rows + r] = t * scale[r];
    }
    for (int from = 0; from < rows; from += 128) mat_repack(file, rows, cols, bits, halves, from, from + 128 < rows ? from + 128 : rows, packed);
    mat_book(book, bits, bk);
    Mat m = { rows, cols, bits, packed, bk, scale, NULL, NULL };
    Spans sp[MOST];
    size_t step = mat_table_bytes(&m);
    uint8_t *tables = space(step * MOST);
    Many many;
    many_new(&many, MOST, cols, space);
    for (int i = 0; i < MOST; i++) { many_fill(&many, i, x + i * cols); for (int s = 0; s < mat_spans(cols); s++) mat_tables(&m, x + i * cols, tables + step * (size_t)i, &sp[i], s); }
    int bad = 0, which[MOST] = { 6, 2, 0, 3, 5, 1, 4 };
    float y[MOST * 5 * BAND];
#define CLOSE(token, row, got) do { double d = (got) - want[(token) * rows + (row)]; wrong += d * d; size += want[(token) * rows + (row)] * want[(token) * rows + (row)]; } while (0)
#define VERDICT(how) do { double e = sqrt(wrong / size); if (getenv("SHOW")) printf("%d bits, %s: %.4f\n", bits, how, e); if (!(e < 0.025)) { printf("%d bits, %d x %d%s, %s: off by %.4f\n", bits, rows, cols, halves ? " in halves" : "", how, e); bad = 1; } wrong = size = 0; } while (0)
    double wrong = 0;
    for (int i = 0; i < MOST; i++) for (int g = 0; g < rows / BAND; g++) { mat_band(&m, tables + step * (size_t)i, &sp[i], g, y); for (int r = 0; r < BAND; r++) CLOSE(i, g * BAND + r, y[r]); }
    VERDICT("one input");
    for (int n = 1; n <= MOST; n++) for (int bands = 1; bands <= 5; bands += 2) {
        for (int g = 0; g < rows / BAND; g += bands) {
            int to = g + bands < rows / BAND ? g + bands : rows / BAND;
            mat_bands(&m, tables, step, sp, n, g, to, n % 2 ? mat_at(&m, to) : NULL, y);
            for (int i = 0; i < n; i++) for (int r = 0; r < (to - g) * BAND; r++) CLOSE(i, g * BAND + r, y[i * (to - g) * BAND + r]);
        }
        char how[40];
        snprintf(how, sizeof how, "%d inputs, %d bands", n, bands);
        VERDICT(how);
    }
    for (int g = 0; g < rows / BAND; g++) { mat_band_many(&m, &many, NULL, MOST, g, y); for (int i = 0; i < MOST; i++) for (int r = 0; r < BAND; r++) CLOSE(i, g * BAND + r, y[i * BAND + r]); }
    VERDICT("many inputs");
    for (int g = 0; g < rows / BAND; g++) { mat_band_many(&m, &many, which, MOST - 1, g, y); for (int i = 0; i < MOST - 1; i++) for (int r = 0; r < BAND; r++) CLOSE(which[i], g * BAND + r, y[i * BAND + r]); }
    VERDICT("some of many inputs");
    free(file); free(packed); free(w); free(scale); free(x); free(want); free(bk); free(tables); free(many.x); free(many.mul); free(many.sum);
    return bad;
}
int main(void) {
    static const int kinds[] = { 3, 4, 5, 6, 8 };
    int bad = 0;
    for (int k = 0; k < 5; k++) {
        bad |= check(kinds[k], 256, 2048, 0);
        bad |= check(kinds[k], 1024, 2048, 1); /* as the experts are kept */
        bad |= check(kinds[k], 512, 256, 0);
        bad |= check(kinds[k], 64, 512, 0);
        bad |= check(kinds[k], 320, 768, 0); /* the last span is not full */
    }
    return bad;
}
