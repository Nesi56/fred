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
static const Rule RULES[] = {
 {"_","A","_","AH0"},{"_","ARE","_","AA1 R"},{"_","AR","O","AH0 R"},{"","AR","#","EH1 R"},{"^","AS","#","EY1 S"},
 {"","A","WA","AH0"},{"","AW","","AO1"},{"_:","ANY","","EH1 N IY0"},{"","A","^+#","EY1"},{"#:","ALLY","","AH0 L IY0"},
 {"_","AL","#","AH0 L"},{"","AGAIN","","AH0 G EH1 N"},{"#:","AG","E_","IH0 JH"},{"","A","^+:#","AE1"},{"_:","A","^+_","EY1"},
 {"","A","^%","EY1"},{"_","ARR","","AH0 R"},{"","ARR","","AE1 R"},{"_:","AR","_","AA1 R"},{"#:","AR","_","ER0"},{"","AR","","AA1 R"},
 {"","AIR","","EH1 R"},{"","AI","","EY1"},{"","AY","","EY1"},{"","AU","","AO1"},{"#:","AL","_","AH0 L"},{"#:","ALS","_","AH0 L Z"},
 {"","ALK","","AO1 K"},{"","AL","^","AO1 L"},{"_:","ABLE","","EY1 B AH0 L"},{"","ABLE","","AH0 B AH0 L"},{"","ANG","+","EY1 N JH"},
 {"^","A","^#","EY1"},{"","A","_","AH0"},{"","A","","AE1"},
 {"_","BE","^#","B IH0"},{"","BEING","","B IY1 IH0 NG"},{"_","BUIL","","B IH1 L"},{"","BB","","B"},{"M","B","_",""},{"","B","","B"},
 {"_","CH","^","K"},{"^E","CH","","K"},{"","CH","","CH"},{"_S","CI","#","S AY1"},{"","CI","A","SH"},{"","CI","O","SH"},{"","CI","EN","SH"},
 {"","C","+","S"},{"","CK","","K"},{"","COM","%","K AH1 M"},{"","CC","+","K S"},{"","CC","","K"},{"","C","","K"},
 {"#:","DED","_","D IH0 D"},{".E","D","_","D"},{"#:^E","D","_","T"},{"_","DE","^#","D IH0"},{"","DG","+","JH"},{"","DD","","D"},{"","DU","A","JH UW0"},{"","D","","D"},
 {"#:","E","_",""},{"_:","E","_","IY1"},{"#","ED","_","D"},{"#:","E","D_",""},{"","EV","ER","EH1 V"},{"","E","^%","IY1"},{"","ERI","#","IH1 R IY0"},
 {"","ERI","","EH1 R IH0"},{"#:","ER","#","ER0"},{"","ER","#","EH1 R"},{"#:","ER","","ER0"},{"","ER","","ER1"},{"_","EVEN","","IY1 V IH0 N"},{"#:","E","W",""},
 {"T","EW","","UW1"},{"S","EW","","UW1"},{"R","EW","","UW1"},{"D","EW","","UW1"},{"L","EW","","UW1"},{"N","EW","","UW1"},{"J","EW","","UW1"},{"","EW","","Y UW1"},
 {"","E","O","IY1"},{"#:&","ES","_","IH0 Z"},{"#:","E","S_",""},{"#:","ELY","_","L IY0"},{"#:","EMENT","","M AH0 N T"},{"","EFUL","","F AH0 L"},
 {"","EE","","IY1"},{"","EARN","","ER1 N"},{"_","EAR","^","ER1"},{"","EAD","","EH1 D"},{"#:","EA","_","IY0 AH0"},{"","EAR","","IH1 R"},{"","EA","SU","EH1"},{"","EA","","IY1"},
 {"","EIGH","","EY1"},{"","EI","","IY1"},{"_","EYE","","AY1"},{"","EY","","IY0"},{"","EU","","Y UW1"},{"#:","EN","_","AH0 N"},{"#:","EL","_","AH0 L"},{"#:","ET","_","AH0 T"},{"","E","","EH1"},
 {"","FUL","_","F AH0 L"},{"","FF","","F"},{"","F","","F"},
 {"","GIV","","G IH1 V"},{"_","G","I^","G"},{"","GE","T","G EH1"},{"","GGES","","G JH EH1 S"},{"","GG","","G"},{"_B#","G","","G"},{"","G","+","JH"},{"","GREAT","","G R EY1 T"},
 {"_","GN","","N"},{"","GN","_","N"},{"#","GH","",""},{"","GH","","G"},{"","G","","G"},
 {"_","HAV","","HH AE1 V"},{"_","HERE","","HH IY1 R"},{"_","HOUR","","AW1 ER0"},{"","HOW","","HH AW1"},{"","H","#","HH"},{"","H","",""},
 {"_","IN","","IH1 N"},{"_","I","_","AY1"},{"","IN","D_","AY1 N"},{"","IER","","IY0 ER0"},{"#:R","IED","","IY0 D"},{"","IED","_","AY1 D"},{"","IEN","","IY0 EH0 N"},
 {"","IE","T","AY1 EH0"},{"_:","I","%","AY1"},{"","I","%","IY0"},{"","IE","","IY1"},{"","I","^+:#","IH1"},{"","IR","#","AY1 R"},{"","IZ","%","AY0 Z"},{"","IS","%","AY1 Z"},
 {"","I","D%","AY1"},{"+^","I","^+","IH0"},{"","I","T%","AY1"},{"#:^","I","^+","IH0"},{"","I","^+","AY1"},{"","IR","","ER1"},{"","IGH","","AY1"},{"","ILD","","AY1 L D"},
 {"","IGN","_","AY1 N"},{"","IGN","^","AY1 N"},{"","IGN","%","AY1 N"},{"","IQUE","","IY1 K"},{"#:","ISM","_","IH2 Z AH0 M"},{"#:","IC","_","IH0 K"},{"#:","ING","_","IH0 NG"},{"","I","_","IY0"},{"","I","","IH1"},
 {"","J","","JH"},{"_","KN","","N"},{"","KK","","K"},{"","K","","K"},
 {"","LO","C#","L OW1"},{"L","L","",""},{"#:^","L","%","AH0 L"},{"","LEAD","","L IY1 D"},{"","L","","L"},
 {"","MOV","","M UW1 V"},{"M","M","",""},{"","M","","M"},
 {"E","NG","+","N JH"},{"","NG","R","NG G"},{"","NG","#","NG G"},{"","NGL","%","NG G AH0 L"},{"","NG","","NG"},{"","NK","","NG K"},{"_","NOW","_","N AW1"},{"","NN","","N"},{"","N","","N"},
 {"","OF","_","AH0 V"},{"","OROUGH","","ER1 OW0"},{"#:","OR","_","ER0"},{"#:","ORS","_","ER0 Z"},{"","OR","","AO1 R"},{"_","ONE","","W AH1 N"},{"","OW","","OW1"},{"_","OVER","","OW1 V ER0"},
 {"","OV","","AH1 V"},{"","O","^%","OW1"},{"","O","^EN","OW1"},{"","O","^I#","OW1"},{"","OL","D","OW1 L"},{"","OUGHT","","AO1 T"},{"","OUGH","","AH1 F"},{"_","OU","","AW1"},
 {"H","OU","S#","AW1"},{"#:","OUS","","AH0 S"},{"","OUR","","AO1 R"},{"","OULD","","UH1 D"},{"^","OU","^L","AH1"},{"","OUP","","UW1 P"},{"","OU","","AW1"},{"","OY","","OY1"},
 {"","OING","","OW1 IH0 NG"},{"","OI","","OY1"},{"","OOR","","AO1 R"},{"","OOK","","UH1 K"},{"","OOD","","UH1 D"},{"","OO","","UW1"},{"","O","E","OW1"},{"","O","_","OW0"},{"","OA","","OW1"},
 {"_","ONLY","","OW1 N L IY0"},{"_","ONCE","","W AH1 N S"},{"C","O","N","AA1"},{"","O","NG","AO1"},{"_:^","O","N","AH1"},{"I","ON","","AH0 N"},{"#:","ON","_","AH0 N"},{"#^","ON","","AH0 N"},
 {"","O","ST_","OW1"},{"","OF","^","AO1 F"},{"","OTHER","","AH1 DH ER0"},{"","OSS","_","AO1 S"},{"#:^","OM","","AH0 M"},{"","O","","AA1"},
 {"","PH","","F"},{"","PEOP","","P IY1 P"},{"","POW","","P AW1"},{"","PUT","_","P UH1 T"},{"_","PS","","S"},{"_","PN","","N"},{"","PP","","P"},{"","P","","P"},
 {"","QUAR","","K W AO1 R"},{"","QUE","_","K"},{"","QU","","K W"},{"","Q","","K"},
 {"_","RE","^#","R IY0"},{"","RH","","R"},{"","RR","","R"},{"","R","","R"},
 {"","SH","","SH"},{"#","SION","","ZH AH0 N"},{"","SOME","","S AH1 M"},{"#","SUR","#","ZH ER0"},{"","SUR","#","SH ER0"},{"#","SU","#","ZH UW0"},{"#","SSU","#","SH UW0"},{"#","SED","_","Z D"},
 {"#","S","#","Z"},{"","SAID","","S EH1 D"},{"^","SION","","SH AH0 N"},{"","S","S",""},{".","S","_","Z"},{"#:.E","S","_","Z"},{"#:^##","S","_","Z"},{"#:^#","S","_","S"},{"U","S","_","S"},
 {"_:#","S","_","Z"},{"_","SCH","","S K"},{"","S","C+",""},{"#","SM","","Z M"},{"","S","","S"},
 {"_","THE","_","DH AH0"},{"","TO","_","T UW1"},{"","THAT","","DH AE1 T"},{"_","THIS","_","DH IH1 S"},{"_","THEY","","DH EY1"},{"_","THERE","","DH EH1 R"},{"","THER","","DH ER0"},{"","THEIR","","DH EH1 R"},
 {"_","THAN","_","DH AE1 N"},{"_","THEM","_","DH EH1 M"},{"_","THESE","_","DH IY1 Z"},{"_","THEN","","DH EH1 N"},{"","THROUGH","","TH R UW1"},{"","THOSE","","DH OW1 Z"},{"","THOUGH","_","DH OW1"},
 {"_","THUS","","DH AH1 S"},{"","TH","","TH"},{"#:","TED","_","T IH0 D"},{"S","TI","#N","CH"},{"","TI","O","SH"},{"","TI","A","SH"},{"","TIEN","","SH AH0 N"},{"","TUR","#","CH ER0"},{"","TU","A","CH UW0"},
 {"_","TWO","","T UW1"},{"","TCH","","CH"},{"","TT","","T"},{"","T","","T"},
 {"_","UN","I","Y UW0 N"},{"_","UN","","AH0 N"},{"_","UPON","","AH0 P AO1 N"},{"T","UR","#","UH1 R"},{"S","UR","#","UH1 R"},{"R","UR","#","UH1 R"},{"D","UR","#","UH1 R"},{"L","UR","#","UH1 R"},{"N","UR","#","UH1 R"},
 {"","UR","#","Y UH1 R"},{"","UR","","ER1"},{"","U","^_","AH1"},{"","U","^^","AH1"},{"","UY","","AY1"},{"_G","U","#",""},{"G","U","%",""},{"G","U","#","W"},{"#N","U","","Y UW1"},
 {"T","U","","UW1"},{"S","U","","UW1"},{"R","U","","UW1"},{"D","U","","UW1"},{"L","U","","UW1"},{"N","U","","UW1"},{"","U","","Y UW1"},
 {"","VIEW","","V Y UW1"},{"","VV","","V"},{"","V","","V"},
 {"_","WERE","","W ER1"},{"","WA","S","W AA1"},{"","WA","T","W AA1"},{"","WHERE","","W EH1 R"},{"","WHAT","","W AH1 T"},{"","WHOL","","HH OW1 L"},{"","WHO","","HH UW1"},{"","WH","","W"},{"","WAR","","W AO1 R"},
 {"","WOR","^","W ER1"},{"","WR","","R"},{"","W","#","W"},{"","W","",""},
 {"_","X","","Z"},{"","X","","K S"},
 {"","YOUNG","","Y AH1 NG"},{"_","YOU","","Y UW1"},{"_","YES","","Y EH1 S"},{"_","Y","#","Y"},{"#:^","Y","_","IY0"},{"#:^","Y","I","IY0"},{"_:","Y","_","AY1"},{"_:","Y","#","AY1"},
 {"_:","Y","^+:#","IH1"},{"_:","Y","^#","AY1"},{"#","Y","#","Y"},{"","Y","_","IY0"},{"","Y","","IH1"},
 {"","ZZ","","Z"},{"","Z","","Z"},
};
#define NRULES ((int)(sizeof RULES / sizeof *RULES))

static int is_v(char c) { return c && strchr("AEIOUY", c) != NULL; }
static int is_c(char c) { return c >= 'A' && c <= 'Z' && !is_v(c); }

/* w has '_' at both ends. Walks the context away from the match. */
static int ctx(const char *w, int i, const char *pat, int dir, int len) {
    int pn = (int)strlen(pat);
    for (int k = 0; k < pn; k++) {
        char p = dir > 0 ? pat[k] : pat[pn - 1 - k];
        char c = i >= 0 && i < len ? w[i] : 0;
        switch (p) {
        case '#':
            if (!is_v(c)) return 0;
            while (i >= 0 && i < len && is_v(w[i])) i += dir;
            break;
        case ':': while (i >= 0 && i < len && is_c(w[i])) i += dir; break;
        case '^': if (!is_c(c)) return 0; i += dir; break;
        case '.': if (!c || !strchr("BDVGJLMNRWZ", c)) return 0; i += dir; break;
        case '+': if (!c || !strchr("EIY", c)) return 0; i += dir; break;
        case '&':
            if (!c || !strchr("SCGZXJH", c)) return 0;
            if (c == 'H') { i += dir; if (i < 0 || i >= len || !strchr("CS", w[i])) return 0; }
            i += dir; break;
        case '%': {
            static const char *const SUF[] = { "E_", "ER_", "ES_", "ED_", "ING_", "ELY_", "ERS_", "INGS_" };
            int ok = 0;
            for (int s = 0; s < 8 && !ok; s++) ok = !strncmp(w + i, SUF[s], strlen(SUF[s]));
            if (!ok) return 0;
            break;
        }
        default: if (c != p) return 0; i += dir;
        }
    }
    return 1;
}

static void by_rule(const char *word, Str *out) {
    char w[96];
    int n = 0;
    w[n++] = '_';
    for (const char *p = word; *p && n < 94; p++) if (isalpha((unsigned char)*p)) w[n++] = (char)toupper((unsigned char)*p);
    w[n++] = '_'; w[n] = 0;
    Str raw = { 0 };
    for (int i = 1; i < n - 1;) {
        int hit = 0;
        for (int r = 0; r < NRULES && !hit; r++) {
            const Rule *q = &RULES[r];
            size_t ml = strlen(q->m);
            if (q->m[0] != w[i] || strncmp(w + i, q->m, ml)) continue;
            if (!ctx(w, i - 1, q->l, -1, n) || !ctx(w, i + (int)ml, q->r, 1, n)) continue;
            if (*q->p) { add(&raw, q->p); add(&raw, " "); }
            i += (int)ml; hit = 1;
        }
        if (!hit) i++;
    }
    /* Rules mark every full vowel as stressed: keep one, usually the first,
     * or the syllable before endings such as -tion and -ic. */
    if (!raw.s) return;
    int vowels = 0, full = 0, at[32], keep = -1;
    for (size_t k = 0; k < raw.n; k++) if (isdigit((unsigned char)raw.s[k])) {
        if (raw.s[k] == '1' && full < 32) at[full++] = vowels;
        vowels++;
    }
    if (full) keep = at[0];
    size_t wl = strlen(word);
    const char *t = wl > 4 ? word + wl - 4 : "";
    if (vowels > 2 && (!strcmp(t, "tion") || !strcmp(t, "sion") || (wl > 2 && !strcmp(word + wl - 2, "ic")))) keep = vowels - 2;
    int v = 0;
    for (size_t k = 0; k < raw.n; k++) if (isdigit((unsigned char)raw.s[k])) {
        if (v == keep) raw.s[k] = '1';
        else if (raw.s[k] == '1') raw.s[k] = '0';
        v++;
    }
    add(out, raw.s);
    free(raw.s);
}

static const char *const LETTER[26] = {
 "EY1","B IY1","S IY1","D IY1","IY1","EH1 F","JH IY1","EY1 CH","AY1","JH EY1","K EY1","EH1 L","EH1 M","EH1 N","OW1","P IY1",
 "K Y UW1","AA1 R","EH1 S","T IY1","Y UW1","V IY1","D AH1 B AH0 L Y UW0","EH1 K S","W AY1","Z IY1" };

static const char *const WEAK[] = { "a","an","and","are","as","at","be","been","but","by","can","could","did","do","does","for","from","had","has","have","he",
 "her","him","his","i","if","in","into","is","it","its","me","my","of","on","or","our","shall","she","should","so","than","that","the","their","them","then","there",
 "these","they","this","to","us","was","we","were","which","who","will","with","would","you","your" };

static int weak(const char *w) {
    for (size_t i = 0; i < sizeof WEAK / sizeof *WEAK; i++) if (!strcmp(WEAK[i], w)) return 1;
    return 0;
}

static void last_phone(const char *ph, char out[4]) {
    size_t n = strlen(ph);
    while (n && ph[n - 1] == ' ') n--;
    size_t e = n;
    while (n && ph[n - 1] != ' ') n--;
    size_t k = 0;
    for (; n < e && k < 3; n++) if (isupper((unsigned char)ph[n])) out[k++] = ph[n];
    out[k] = 0;
}

/* Look a lowercase word up, trying common endings on known stems. */
static int known(const char *w, Str *out) {
    char ph[256], stem[96], lp[4];
    if (lex_find(w, ph, sizeof ph)) { add(out, ph); return 1; }
    size_t n = strlen(w);
    if (n < 4 || n > 90) return 0;
    strcpy(stem, w);
    if (!strcmp(w + n - 2, "'s") || (w[n - 1] == 's' && w[n - 2] != 's')) {
        int ap = w[n - 2] == '\'';
        stem[n - (ap ? 2 : 1)] = 0;
        int ok = lex_find(stem, ph, sizeof ph);
        if (!ok && !ap && w[n - 2] == 'e') { stem[n - 2] = 0; ok = lex_find(stem, ph, sizeof ph); }
        if (ok) {
            last_phone(ph, lp); add(out, ph);
            if (strstr(" S Z SH ZH CH JH ", lp) && *lp) add(out, " IH0 Z");
            else if (strstr("P T K F TH", lp)) add(out, " S");
            else add(out, " Z");
            return 1;
        }
        strcpy(stem, w);
    }
    static const struct { const char *suf, *ph; } SUF[] = { {"ing"," IH0 NG"}, {"ed",""}, {"er"," ER0"}, {"ers"," ER0 Z"}, {"ly"," L IY0"}, {"able"," AH0 B AH0 L"}, {"less"," L AH0 S"}, {"ness"," N AH0 S"} };
    for (size_t i = 0; i < sizeof SUF / sizeof *SUF; i++) {
        size_t sl = strlen(SUF[i].suf);
        if (n < sl + 3 || strcmp(w + n - sl, SUF[i].suf)) continue;
        strcpy(stem, w); stem[n - sl] = 0;
        size_t m = n - sl;
        int ok = lex_find(stem, ph, sizeof ph);
        if (!ok) { stem[m] = 'e'; stem[m + 1] = 0; ok = lex_find(stem, ph, sizeof ph); stem[m] = 0; }
        if (!ok && m > 3 && stem[m - 1] == stem[m - 2]) { stem[m - 1] = 0; ok = lex_find(stem, ph, sizeof ph); }
        if (!ok) continue;
        add(out, ph);
        if (!strcmp(SUF[i].suf, "ed")) {
            last_phone(ph, lp);
            if (!strcmp(lp, "T") || !strcmp(lp, "D")) add(out, " IH0 D");
            else if (*lp && strstr("P K F TH S SH CH", lp)) add(out, " T");
            else add(out, " D");
        } else add(out, SUF[i].ph);
        return 1;
    }
    /* run-together names such as "filename" or "webserver" */
    for (size_t cut = n - 3; cut >= 3; cut--) {
        char a[256];
        strcpy(stem, w); stem[cut] = 0;
        if (lex_find(stem, a, sizeof a) && lex_find(w + cut, ph, sizeof ph)) { add(out, a); add(out, " "); add(out, ph); return 1; }
    }
    return 0;
}

static void say_word(PhoneList *l, const char *w) { /* lowercase */
    Str ph = { 0 };
    if (!known(w, &ph)) by_rule(w, &ph);
    if (ph.s) push_word(l, ph.s, !weak(w));
    free(ph.s);
}
static void say_letters(PhoneList *l, const char *w) {
    for (; *w; w++) if (isalpha((unsigned char)*w)) push_word(l, LETTER[tolower((unsigned char)*w) - 'a'], 1);
}
static void clause(PhoneList *l, char end) {
    if (l->n && !l->v[l->n - 1].name[0]) { /* keep the stronger of two marks */
        if (end != ',') l->v[l->n - 1].end = end;
        return;
    }
    if (!l->n) return;
    Phone p = { "", 0, 0, 0, end };
    push(l, p);
}

/* ---- numbers ---- */
static const char *const ONES[] = { "zero","one","two","three","four","five","six","seven","eight","nine","ten","eleven","twelve","thirteen","fourteen","fifteen","sixteen","seventeen","eighteen","nineteen" };
static const char *const TENS[] = { "","","twenty","thirty","forty","fifty","sixty","seventy","eighty","ninety" };

static void say_small(PhoneList *l, int n) { /* 0..999 */
    if (n >= 100) { say_word(l, ONES[n / 100]); say_word(l, "hundred"); n %= 100; if (!n) return; }
    if (n >= 20) { say_word(l, TENS[n / 10]); n %= 10; if (!n) return; }
    say_word(l, ONES[n]);
}
static void say_digits(PhoneList *l, const char *d) { for (; *d; d++) if (isdigit((unsigned char)*d)) say_word(l, ONES[*d - '0']); }
static void say_int(PhoneList *l, const char *d) {
    size_t n = strlen(d);
    if (n > 15 || (n > 1 && d[0] == '0')) { say_digits(l, d); return; }
    long long v = atoll(d);
    if (!v) { say_word(l, "zero"); return; }
    static const struct { long long u; const char *w; } U[] = { {1000000000000LL,"trillion"},{1000000000LL,"billion"},{1000000LL,"million"},{1000LL,"thousand"} };
    for (int i = 0; i < 4; i++) if (v >= U[i].u) { say_small(l, (int)(v / U[i].u)); say_word(l, U[i].w); v %= U[i].u; }
    if (v) say_small(l, (int)v);
}
static void say_year(PhoneList *l, int y) {
    say_small(l, y / 100);
    if (y % 100 == 0) say_word(l, "hundred");
    else { if (y % 100 < 10) say_word(l, "o"); say_small(l, y % 100); }
}
static void say_ordinal(PhoneList *l, int n) { /* 1..99 */
    static const char *const O[] = { "zeroth","first","second","third","fourth","fifth","sixth","seventh","eighth","ninth","tenth","eleventh","twelfth","thirteenth","fourteenth","fifteenth","sixteenth","seventeenth","eighteenth","nineteenth" };
    static const char *const T[] = { "","","twentieth","thirtieth","fortieth","fiftieth","sixtieth","seventieth","eightieth","ninetieth" };
    if (n < 20) say_word(l, O[n]);
    else if (n % 10 == 0) say_word(l, T[n / 10]);
    else { say_word(l, TENS[n / 10]); say_word(l, O[n % 10]); }
}

/* Reads a number at p; returns the first character after it. */
static const char *say_number(PhoneList *l, const char *p) {
    char d[64]; int n = 0, commas = 0;
    int money = p[0] == '$';
    if (money) p++;
    for (;;) {
        if (isdigit((unsigned char)*p)) { if (n < 63) d[n++] = *p; p++; }
        else if (*p == ',' && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) && !isdigit((unsigned char)p[4])) { commas = 1; p++; }
        else break;
    }
    d[n] = 0;
    if (money) {
        char c[3] = "";
        say_int(l, d);
        if (*p == '.' && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) && !isdigit((unsigned char)p[3])) { c[0] = p[1]; c[1] = p[2]; c[2] = 0; p += 3; }
        say_word(l, !strcmp(d, "1") ? "dollar" : "dollars");
        if (atoi(c)) { say_word(l, "and"); say_small(l, atoi(c)); say_word(l, "cents"); }
        return p;
    }
    if (*p == ':' && n <= 2 && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) && !isdigit((unsigned char)p[3])) {
        int m = (p[1] - '0') * 10 + p[2] - '0';
        say_int(l, d);
        if (m && m < 10) say_word(l, "o");
        if (m) say_small(l, m);
        return p + 3;
    }
    if (n <= 2 && n && (!strncmp(p, "st", 2) || !strncmp(p, "nd", 2) || !strncmp(p, "rd", 2) || !strncmp(p, "th", 2)) && !isalpha((unsigned char)p[2])) {
        say_ordinal(l, atoi(d)); return p + 2;
    }
    int y = n == 4 && !commas ? atoi(d) : 0;
    if (y >= 1100 && y < 2100 && y / 100 != 20 && *p != '.') say_year(l, y);
    else if (y >= 2010 && y < 2100 && *p != '.') say_year(l, y);
    else say_int(l, d);
    while (*p == '.' && isdigit((unsigned char)p[1])) { /* decimals and versions */
        char f[64]; int k = 0;
        p++;
        while (isdigit((unsigned char)*p)) { if (k < 63) f[k++] = *p; p++; }
        f[k] = 0;
        say_word(l, "point"); say_digits(l, f);
    }
    if (*p == '%') { say_word(l, "percent"); p++; }
    return p;
}

/* A run of letters: split camelCase and spell out initials. */
static void say_token(PhoneList *l, const char *t, size_t n) {
    static const struct { const char *a, *w; } ABBR[] = { {"mr","mister"},{"mrs","missus"},{"dr","doctor"},{"vs","versus"},{"etc","et cetera"},{"approx","approximately"},
        {"stdin","standard in"},{"stdout","standard out"},{"stderr","standard error"},{"async","A sink"},{"ok","okay"},{"src","source"},{"tmp","temp"},{"repo","ree poe"},{"json","jayson"},{"gui","gooey"} };
    char w[96];
    size_t i = 0;
    while (i < n) {
        size_t s = i;
        i++;
        if (isupper((unsigned char)t[s]) && i < n && isupper((unsigned char)t[i])) {
            while (i < n && isupper((unsigned char)t[i]) && !(i + 1 < n && islower((unsigned char)t[i + 1]) && t[i + 1] != 's')) i++;
            if (i + 1 == n && t[i] == 's') i++; /* APIs */
        } else while (i < n && (islower((unsigned char)t[i]) || t[i] == '\'')) i++;
        size_t k = i - s;
        if (k > 90) k = 90;
        int upper = 0, vowels = 0;
        for (size_t j = 0; j < k; j++) { w[j] = (char)tolower((unsigned char)t[s + j]); upper += isupper((unsigned char)t[s + j]) != 0; vowels += strchr("aeiouy", w[j]) != NULL; }
        w[k] = 0;
        while (k && w[k - 1] == '\'') w[--k] = 0;
        if (!k) continue;
        char sub[64]; int done = 0;
        for (size_t a = 0; a < sizeof ABBR / sizeof *ABBR && !done; a++) if (!strcmp(ABBR[a].a, w)) {
            snprintf(sub, sizeof sub, "%s", ABBR[a].w);
            char *save = NULL;
            for (char *x = strtok_r(sub, " ", &save); x; x = strtok_r(NULL, " ", &save)) {
                if (!strcmp(x, "A")) push_word(l, "EY1", 1); else say_word(l, x);
            }
            done = 1;
        }
        if (done) continue;
        char ph[256];
        int in_lex = lex_find(w, ph, sizeof ph);
        int plural = upper > 1 && k > 2 && t[s + k - 1] == 's';
        if (k == 1 && strcmp(w, "a") && strcmp(w, "i")) say_letters(l, w);
        else if (k == 1 && upper && n == 1 && !strcmp(w, "a")) push_word(l, "AH0", 0);
        else if ((upper >= 2 && !in_lex && k <= 5) || (!vowels && !in_lex && k <= 6)) {
            if (plural) w[k - 1] = 0;
            say_letters(l, w);
            if (plural) { Phone z = { "Z", 0, 0, 1, 0 }; push(l, z); }
        } else say_word(l, w);
    }
}

/* Map UTF-8 punctuation and accents onto ASCII. */
static char *to_ascii(const char *s) {
    static const struct { const char *u, *a; } MAP[] = {
        {"\xE2\x80\x99","'"},{"\xE2\x80\x98","'"},{"\xE2\x80\x9C"," "},{"\xE2\x80\x9D"," "},{"\xE2\x80\x94",", "},{"\xE2\x80\x93"," to "},{"\xE2\x80\xA6",". "},
        {"\xE2\x86\x92"," to "},{"\xE2\x89\xA4"," less than or equal to "},{"\xE2\x89\xA5"," greater than or equal to "},{"\xE2\x89\xA0"," not equal to "},{"\xC3\x97"," times "},
        {"\xC3\xB7"," divided by "},{"\xC2\xB0"," degrees "},{"\xE2\x82\xAC"," euros "},{"\xC2\xA3"," pounds "},{"\xE2\x80\xA2",", "},{"\xC2\xA0"," "},
        {"\xC3\xA9","e"},{"\xC3\xA8","e"},{"\xC3\xAA","e"},{"\xC3\xAB","e"},{"\xC3\xA1","a"},{"\xC3\xA0","a"},{"\xC3\xA2","a"},{"\xC3\xA4","a"},{"\xC3\xA5","a"},{"\xC3\xAD","i"},{"\xC3\xAF","i"},
        {"\xC3\xB3","o"},{"\xC3\xB4","o"},{"\xC3\xB6","o"},{"\xC3\xBA","u"},{"\xC3\xBC","u"},{"\xC3\xB1","n"},{"\xC3\xA7","s"} };
    Str b = { 0 };
    add(&b, "");
    while (*s) {
        if (!((unsigned char)*s & 0x80)) { add_n(&b, s++, 1); continue; }
        size_t i, hit = 0;
        for (i = 0; i < sizeof MAP / sizeof *MAP && !hit; i++) {
            size_t n = strlen(MAP[i].u);
            if (!strncmp(s, MAP[i].u, n)) { add(&b, MAP[i].a); hit = n; }
        }
        if (hit) { s += hit; continue; }
        s++;
        while (((unsigned char)*s & 0xC0) == 0x80) s++;
        add(&b, " ");
    }
    return b.s;
}

void text_to_phones(const char *utf8, PhoneList *l) {
    char *t = to_ascii(utf8 ? utf8 : "");
    if (!t) return;
    const char *p = t;
    while (*p) {
        unsigned char c = (unsigned char)*p;
        char prev = p > t ? p[-1] : ' ', next = p[1];
        if (!strncmp(p, "e.g.", 4)) { say_word(l, "for"); say_word(l, "example"); p += 4; continue; }
        if (!strncmp(p, "i.e.", 4)) { say_word(l, "that"); say_word(l, "is"); p += 4; continue; }
        if (!strncmp(p, "http://", 7) || !strncmp(p, "https://", 8)) {
            while (*p && !isspace((unsigned char)*p) && *p != ')') p++;
            say_word(l, "link"); continue;
        }
        if (isalpha(c)) {
            const char *s = p;
            while (isalpha((unsigned char)*p) || (*p == '\'' && isalpha((unsigned char)p[1]))) p++;
            say_token(l, s, (size_t)(p - s));
            if (*p == '.' && isspace((unsigned char)p[1]) && ((p - s == 2 && (!strncasecmp(s, "mr", 2) || !strncasecmp(s, "dr", 2) || !strncasecmp(s, "vs", 2))) || (p - s == 3 && !strncasecmp(s, "mrs", 3)))) p++;
            continue;
        }
        if (isdigit(c) || (c == '$' && isdigit((unsigned char)next))) { p = say_number(l, p); continue; }
        int in = isalnum((unsigned char)prev) && isalnum((unsigned char)next);
        const char *w = NULL;
        switch (c) {
        case '.':
            if (in) w = "dot";
            else if (isalpha((unsigned char)next) && isspace((unsigned char)prev)) w = "dot"; /* .bashrc */
            else clause(l, '.');
            break;
        case '?': clause(l, '?'); break;
        case '!': clause(l, '!'); break;
        case ',': case ';': case '(': case ')': clause(l, ','); break;
        case ':': if (next == ':' ) p++; else clause(l, ','); break;
        case '\n': { const char *q = p + 1; while (*q == ' ' || *q == '\t') q++; if (*q == '\n' || !*q) clause(l, '.'); else if (!isalnum((unsigned char)*q) || isupper((unsigned char)*q)) clause(l, ','); break; }
        case '-':
            if (next == '-' && isalpha((unsigned char)p[2])) { say_word(l, "dash"); w = "dash"; p++; }
            else if (next == '>') { w = "arrow"; p++; }
            else if (isdigit((unsigned char)next) && !isalnum((unsigned char)prev)) w = "minus";
            else if (isspace((unsigned char)prev) && isspace((unsigned char)next)) clause(l, ',');
            else if (isspace((unsigned char)prev) && isalpha((unsigned char)next)) w = "dash";
            break;
        case '/': if (isalnum((unsigned char)next) || isalnum((unsigned char)prev)) w = "slash"; break;
        case '\\': if (isalnum((unsigned char)next)) w = "backslash"; break;
        case '+': if (next == '+') { say_word(l, "plus"); p++; } w = "plus"; break;
        case '=': if (next == '=') { say_word(l, "equals"); p++; } w = "equals"; break;
        case '&': if (next == '&') p++; w = "and"; break;
        case '@': w = "at"; break;
        case '%': w = "percent"; break;
        case '<': say_word(l, "less"); w = "than"; break;
        case '>': say_word(l, "greater"); w = "than"; break;
        case '#': if (isdigit((unsigned char)next)) w = "number"; else if (toupper((unsigned char)prev) == 'C') w = "sharp"; break;
        default: break;
        }
        if (w) say_word(l, w);
        p++;
    }
    clause(l, '.');
    free(t);
}

char *voice_phonemes(const char *text) {
    PhoneList l = { 0 };
    Str b = { 0 };
    add(&b, "");
    text_to_phones(text, &l);
    for (int i = 0; i < l.n; i++) {
        char x[16];
        if (!l.v[i].name[0]) { snprintf(x, sizeof x, " %c\n", l.v[i].end); add(&b, x); continue; }
        if (l.v[i].word_start && i && l.v[i - 1].name[0]) add(&b, " |");
        snprintf(x, sizeof x, l.v[i].stress ? " %s%d" : " %s", l.v[i].name, l.v[i].stress);
        add(&b, x);
    }
    free(l.v);
    return b.s;
}

char *voice_plain(const char *m) {
    Str b = { 0 };
    add(&b, "");
    int bol = 1;
    while (*m) {
        if (bol) {
            const char *q = m;
            while (*q == ' ' || *q == '\t') q++;
            if (!strncmp(q, "```", 3)) { /* skip the block */
                const char *e = strstr(q + 3, "\n```");
                if (!e) break;
                m = e + 4;
                while (*m && *m != '\n') m++;
                add(&b, ".\n");
                if (*m) m++;
                continue;
            }
            if (*q == '#') { while (*q == '#' || *q == ' ') q++; m = q; }
            else if (*q == '>' || ((*q == '-' || *q == '*' || *q == '+') && q[1] == ' ')) m = q + 1;
            else if (*q == '|') { /* table row: cells become a list; rule rows vanish */
                size_t span = strspn(q, "|-: \t");
                if (q[span] == '\n' || !q[span]) { m = q + span; if (*m) m++; continue; }
            }
            bol = 0;
            continue;
        }
        if (*m == '\n') { add(&b, "\n"); bol = 1; m++; continue; }
        if (*m == '`' || (*m == '*' && (m[1] == '*' || !isspace((unsigned char)m[1])))) { m++; continue; }
        if (*m == '|') { add(&b, ", "); m++; continue; }
        if (*m == '[') { /* [text](url) keeps the text */
            const char *e = strstr(m, "](");
            const char *nl = strchr(m, '\n');
            const char *c = e ? strchr(e, ')') : NULL;
            if (c && (!nl || c < nl)) { add_n(&b, m + 1, (size_t)(e - m - 1)); m = c + 1; continue; }
        }
        add_n(&b, m++, 1);
    }
    return b.s;
}
