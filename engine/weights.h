/* The model's files, and the store that decides which experts stay in memory. */
#ifndef FRED_WEIGHTS_H
#define FRED_WEIGHTS_H
#include "matrix.h"
#include <stdint.h>

#define LAYERS 40
#define EXPERTS 256
#define PICKED 8      /* experts that work on a token in each layer */
#define DIM 2048
#define STREAMS 4
#define WIDE (DIM * STREAMS)
#define VOCAB 248320

typedef struct { const char *s; int n; } Str;
typedef struct { /* one tensor in a file */
    Str name, sign, perm;
    int bits, rows, cols;       /* bits: 3 to 8 for every two weights, 0 if it is not packed, -1 if nobody here knows how */
    float unit;
    uint64_t data, book, scale; /* places, counted from the start of the file */
} Entry;
typedef struct { int fd; uint64_t base; char *head; Entry *e; int n; } File;

int file_open(File *f, const char *path);                                                /* 0 if it is a model file */
const Entry *file_find(const File *f, const char *name, ...) __attribute__((format(printf, 2, 3))); /* NULL if there is none */
int file_get(const File *f, uint64_t at, void *to, size_t n);                            /* 0 if all of it could be read */
uint64_t file_part(const File *f, const char *name, size_t *n);                          /* a text file inside the model file */
void *keep(size_t n);                                                                    /* memory for good, in large pages */

/* Loading: all matrices are named first and then read together, on all threads. */
void load_mat(const File *f, Mat *m, const char *name, ...) __attribute__((format(printf, 3, 4)));
uint16_t *load_exact(const File *f, int n, const char *name, ...) __attribute__((format(printf, 3, 4))); /* as in the file */
float *load_floats(const File *f, int n, float add, const char *name, ...) __attribute__((format(printf, 4, 5)));
int load_all(void);
extern char load_error[200];

/* ---- the experts ---- */
int store_open(const File *f, const char *usage, double limit); /* limit: bytes for experts, 0 to go by the free memory */
void store_want(int layer, const uint16_t *uses);               /* uses[e]: how many tokens picked expert e. Fetches those that are not here */
int store_get(int layer, int expert, Mat *up, Mat *down);       /* 1 once it is in memory */
int store_bits(int layer, int expert);                          /* how finely it is kept, as in Mat */
void store_done(int layer, int expert);                         /* this layer is finished with it */
void store_hint(int layer, const uint16_t *experts, int n);     /* these may be needed soon */
void store_order(int layer, Mat *m);                            /* only how its experts want their input turned */
void store_save(void);
typedef struct { double bytes, limit, all; long long hits, misses; int here; } StoreInfo;
void store_info(StoreInfo *i, float *uses /* LAYERS * EXPERTS, or NULL */);
double memory_free(void); /* bytes that programs could still take */
#endif
