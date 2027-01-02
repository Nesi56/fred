/* The model: tokens go in, and what may come next comes out. */
#ifndef FRED_MODEL_H
#define FRED_MODEL_H
#include "weights.h"

#define DELTAS 30        /* layers that keep a running memory of fixed size */
#define FULLS 10         /* layers that look back at the tokens themselves */
#define LOOK 2048        /* the most tokens such a layer looks at */

typedef struct { /* everything the model remembers of one chat */
    int n, most;         /* tokens read, and the most there is room for */
    int before[2];       /* the two tokens before the next one */
    int place;           /* position of the next token: pictures take fewer places than tokens */
    float *mind;         /* [DELTAS][32 heads][8 blocks][128][16] */
    float *tail;         /* [DELTAS][3][8192] */
    float *echo;         /* [9][8192] */
    uint8_t *past;       /* what the other layers keep of every token, in pieces of 1024 tokens; in a file, if there is one */
    int past_file, pieces;
    float group[FULLS][128], turn[64]; /* the group of four tokens that is not complete yet */
} Chat;

#define PIECE_TOKENS 1024
extern const size_t piece_bytes, state_bytes;

int model_open(const char *path, const char *pairs, const char *usage, double limit, int most); /* most: tokens in one batch. 0 if all is well */
extern File model_file;
int model_uncensor(const char *path, double by); /* takes the refusal direction out of what every layer writes */
/* Write down what each layer produces for one token of the next batch, in [LAYERS + 1][DIM]:
 * the layers in order, then the words' own numbers last. NULL stops it. */
void model_watch(float *to, int token);
int model_open_by(double by); /* change how much is taken out; -1 if no directions were loaded */
int chat_new(Chat *c, int most, int file);  /* file: where to keep the past, or -1 for memory only. It is kept open */
int chat_room(Chat *c, int tokens);         /* makes room for so many tokens; -1 if the disk is full */
void chat_clear(Chat *c);
void chat_free(Chat *c);
/* All of it but the past, in state_bytes: enough to go back to this moment, because the past only grows. */
void chat_save(Chat *c, uint8_t *to);
void chat_load(Chat *c, const uint8_t *from);

typedef struct {
    const int *token;
    int n;
    const float *picture;  /* [n][DIM], or NULL: what to use in place of the tokens */
    const int (*place)[3]; /* or NULL: one after the other */
    int want;              /* 0 nothing, 1 what follows the last token, 2 what follows each */
    float *out;            /* [want == 2 ? n : 1][VOCAB] */
    int guessed;           /* 1: every token but the first is only a guess, at most GUESSES of them */
} Batch;
void model_run(Chat *c, const Batch *b);
#define GUESSES 3          /* with so few in one pass every digit is the same as one token at a time */
void model_right(Chat *c, int right); /* after a batch with guesses: so many of them were right, and the chat goes on behind those */
extern double model_time[8]; /* seconds spent in each kind of work */
extern void (*model_layer)(int layer); /* called before each layer, or NULL: to show how far it is */
#endif
