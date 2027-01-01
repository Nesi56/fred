/* Packed matrices. Two neighbouring weights are one number of 3 to 6 bits, which picks a pair from the matrix's own
 * small book; in the finest kind each weight has 4 bits of its own. The file keeps those numbers row by row. In memory
 * they stand column by column, 64 rows at a time, because then one lookup gives a finished part of the sum, and the
 * memory is read in one straight line. */
#ifndef FRED_MATRIX_H
#define FRED_MATRIX_H
#include <stddef.h>
#include <stdint.h>

#define BAND 64    /* rows worked on together */
#define SPAN 512   /* columns that share one scale: their sums cannot overflow 16 bits */

typedef struct {
    int rows, cols, bits;    /* bits for every two columns: 3, 4, 5, 6, or 8 if each column has its own 4 */
    const uint8_t *code;     /* 8 * bits bytes for 64 rows and 2 columns; matrix.c says how they are laid out */
    const int16_t *book;     /* BOOK numbers, in the order in which the tables are filled */
    const float *scale;      /* one for each row */
    const uint8_t *sign;     /* how the input is turned before it is multiplied */
    const uint16_t *perm;
} Mat;

#define BOOK 128
static inline size_t cell_bytes(int bits) { return (size_t)bits * 8; }
static inline int book_bytes(int bits) { return bits == 8 ? 16 : 2 << bits; } /* in the file */
static inline size_t lookup_bytes(int bits) { return bits == 6 ? 64 : bits < 5 ? 16 : 32; } /* of the table for two columns */
static inline size_t mat_bytes(int rows, int cols, int bits) { return (size_t)rows / BAND * (size_t)(cols / 2) * cell_bytes(bits); }

/* From the file's order to the order in memory, for rows from..to (multiples of 64); cols: a multiple of 64.
 * halves: every band takes 32 rows from the first half of the matrix and 32 from the second. out: the whole matrix. */
void mat_repack(const uint8_t *file, int rows, int cols, int bits, int halves, int from, int to, uint8_t *out);
void mat_book(const int8_t *file, int bits, int16_t *out);
static inline int mat_row(int rows, int halves, int r) { return !halves ? r : r / BAND * 32 + r % 32 + (r % BAND < 32 ? 0 : rows / 2); } /* which row of the file is row r in memory */

/* The input as the packed matrices expect it: reordered, signs changed, and mixed in blocks of 256 (from..to). */
void mat_turn(const float *x, int from, int to, const uint8_t *sign, const uint16_t *perm, float *out);

/* One input, or a few. First the tables of each, span by span, then the bands, both on any thread. */
typedef struct { float mul[16]; } Spans; /* what one step of the sums is worth, for each span */
static inline int mat_spans(int cols) { return (cols + SPAN - 1) / SPAN; }
static inline size_t mat_table_bytes(const Mat *m) { return (size_t)m->cols / 2 * lookup_bytes(m->bits); }
void mat_tables(const Mat *m, const float *turned, uint8_t *table, Spans *sp, int span);
void mat_band(const Mat *m, const uint8_t *table, const Spans *sp, int band, float *y);
/* The same for n inputs and bands from..to, so that the weights come from the slow memory only once.
 * table: n tables of the size above, step bytes apart. y: [n][(to - from) * BAND]
 * then: the weights this thread will probably need after these, so that they can be on their way; NULL if nobody knows. */
void mat_bands(const Mat *m, const uint8_t *table, size_t step, const Spans *sp, int n, int from, int to, const uint8_t *then, float *y);
static inline const uint8_t *mat_at(const Mat *m, int band) { return band * BAND < m->rows ? m->code + mat_bytes(BAND, m->cols, m->bits) * (size_t)band : NULL; } /* where a band begins */

/* Many inputs at a time, as small numbers made once for all matrices that share them. */
typedef struct { int n, cols; int8_t *x; float *mul; int32_t *sum; } Many;
void many_new(Many *q, int most, int cols, void *(*memory)(size_t));
void many_fill(Many *q, int i, const float *turned); /* input number i */
void mat_band_many(const Mat *m, const Many *q, const int *which, int n, int band, float *y /* [n][BAND] */); /* which: NULL for the first n */
#endif
