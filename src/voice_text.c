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

/* Space-separated ARPAbet with stress digits, e.g. "F R EH1 D". */
static void push_word(PhoneList *l, const char *ph, int content) {
    int first = 1;
    int from = l->n;
    while (*ph) {
        while (*ph == ' ') ph++;
        if (!*ph) break;
        Phone p = { "", 0, 0, 0, 0 };
        int k = 0;
        while (isupper((unsigned char)*ph)) { if (k < 2) p.name[k++] = *ph; ph++; }
        if (isdigit((unsigned char)*ph)) p.stress = (unsigned char)(*ph++ - '0');
        while (*ph && *ph != ' ') ph++;
        if (!k) continue;
        p.word_start = (unsigned char)first; p.content = (unsigned char)content; first = 0;
        if (!strcmp(p.name, "AH") && !p.stress) strcpy(p.name, "AX");
        push(l, p);
    }
    if (!content) for (int i = from; i < l->n; i++) l->v[i].stress = l->v[i].stress ? 2 : 0;
    /* American flap: water, ladder, city */
    static const char *V = " IY IH EY EH AE AA AO AH AX OW UH UW ER AY AW OY ";
    for (int i = from + 1; i + 1 < l->n; i++) {
        Phone *q = &l->v[i];
        if (strcmp(q->name, "T") && strcmp(q->name, "D")) continue;
        char a[5], b[5];
        snprintf(a, sizeof a, " %s ", l->v[i - 1].name); snprintf(b, sizeof b, " %s ", l->v[i + 1].name);
        if ((strstr(V, a) || !strcmp(l->v[i - 1].name, "R")) && strstr(V, b) && !l->v[i + 1].stress) strcpy(q->name, "DX");
    }
}

/* ---- lexicon ---- */
static int lex_find(const char *word, char *out, size_t cap) {
    const char *lo = lexicon_start, *hi = lexicon_end;
    size_t wl = strlen(word);
    while (lo < hi) {
        const char *m = lo + (hi - lo) / 2;
        while (m > lo && m[-1] != '\n') m--;
        const char *e = memchr(m, '\n', (size_t)(hi - m));
        if (!e) e = hi;
        const char *sp = memchr(m, ' ', (size_t)(e - m));
        size_t kl = (size_t)((sp ? sp : e) - m);
        int c = strncmp(word, m, kl < wl ? kl : wl);
        if (!c) c = wl < kl ? -1 : wl > kl;
        if (!c && sp) {
            size_t n = (size_t)(e - sp - 1);
            if (n >= cap) n = cap - 1;
            memcpy(out, sp + 1, n); out[n] = 0;
            return 1;
        }
        if (c < 0) hi = m; else lo = e < hi ? e + 1 : hi;
    }
    return 0;
}

/* ---- letter-to-sound rules ----
 * Same idea as the 1976 Naval Research Laboratory rules: match a letter group
 * between a left and right context. In contexts:
 *   #  one or more vowels      :  zero or more consonants   ^  one consonant
 *   +  E, I or Y               %  a suffix (E ER ES ED ING ELY)
 *   &  a hissing sound (S C G Z X J CH SH)   .  a voiced consonant
 *   _  word edge */
typedef struct { const char *l, *m, *r, *p; } Rule;
