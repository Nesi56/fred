/* Text to phonemes for Fred's voice: numbers, symbols, code identifiers,
 * an exception lexicon, and letter-to-sound rules for everything else. */
#include "voice.h"
#include "voice_text.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern const char lexicon_start[], lexicon_end[]; /* voice/lexicon.txt, see assets.S */

/* ---- growable string ---- */
typedef struct { char *s; size_t n, cap; } Str;
static void add_n(Str *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t cap = (b->n + n + 1) * 2;
        char *p = realloc(b->s, cap);
        if (!p) return;
        b->s = p; b->cap = cap;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n; b->s[b->n] = 0;
}
static void add(Str *b, const char *s) { add_n(b, s, strlen(s)); }

/* ---- phones ---- */
static void push(PhoneList *l, Phone p) {
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        Phone *v = realloc(l->v, (size_t)cap * sizeof *v);
        if (!v) return;
        l->v = v; l->cap = cap;
    }
    l->v[l->n++] = p;
}

