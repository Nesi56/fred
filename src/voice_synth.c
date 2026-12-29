/* Formant synthesis for Fred's voice.
 *
 * Voiced sound: a glottal pulse train through a cascade of resonators.
 * Hiss and bursts: noise through a small parallel bank.
 * The cascade/parallel layout and the duration rules follow the published
 * ideas of D. H. Klatt (1979, 1980); the code and tuning here are Fred's own. */
#include "voice.h"
#include "voice_text.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979323846
#define STEP 22 /* samples per control step, about 1 ms */

/* Balance between the sources. */
#ifndef MIX_VOICE
#define MIX_VOICE 0.42
#endif
#ifndef MIX_NOISE
#define MIX_NOISE 0.32
#endif
#ifndef MIX_BURST
#define MIX_BURST 1.25
#endif
#ifndef MIX_BREATH
#define MIX_BREATH 0.36
#endif

enum { VOWEL = 1, STOP = 2, FRIC = 4, NASAL = 8, GLIDE = 16, VOICED = 32, ASPIR = 64 };
enum { LAB = 1, ALV, VEL, PAL, DEN, NOPLACE };

typedef struct {
    char name[3];
    int kind, place;
    float f[3], b[3];  /* formant targets and bandwidths */
    float g[3];        /* second target for diphthongs, 0 if none */
    float dur, min;    /* inherent and minimum duration, ms */
    float av;          /* voicing level */
    float nf1, nb1, ng1, nf2, nb2, ng2, flat; /* noise shape */
} Def;

static const Def DEFS[] = {
 {"IY",VOWEL|VOICED,NOPLACE,{300,2080,2960},{50,120,250},{280,2180,3000},155,55,1.0f,0,0,0,0,0,0,0},
 {"IH",VOWEL|VOICED,NOPLACE,{405,1830,2570},{55,100,150},{0,0,0},135,45,1.0f,0,0,0,0,0,0,0},
 {"EY",VOWEL|VOICED,NOPLACE,{490,1770,2530},{65,100,180},{320,2080,2650},185,75,1.0f,0,0,0,0,0,0,0},
 {"EH",VOWEL|VOICED,NOPLACE,{545,1720,2500},{65,95,180},{0,0,0},150,60,1.0f,0,0,0,0,0,0,0},
 {"AE",VOWEL|VOICED,NOPLACE,{670,1690,2430},{75,120,220},{0,0,0},215,85,1.0f,0,0,0,0,0,0,0},
 {"AA",VOWEL|VOICED,NOPLACE,{715,1160,2550},{95,75,150},{0,0,0},220,90,1.0f,0,0,0,0,0,0,0},
 {"AO",VOWEL|VOICED,NOPLACE,{590,900,2520},{85,85,120},{0,0,0},220,90,1.0f,0,0,0,0,0,0,0},
 {"AH",VOWEL|VOICED,NOPLACE,{630,1210,2500},{75,70,140},{0,0,0},140,55,1.0f,0,0,0,0,0,0,0},
 {"AX",VOWEL|VOICED,NOPLACE,{500,1400,2450},{70,80,140},{0,0,0},85,42,0.9f,0,0,0,0,0,0,0},
 {"OW",VOWEL|VOICED,NOPLACE,{540,1080,2350},{75,75,110},{390,820,2300},205,80,1.0f,0,0,0,0,0,0,0},
 {"UH",VOWEL|VOICED,NOPLACE,{450,1130,2320},{70,90,120},{0,0,0},155,55,1.0f,0,0,0,0,0,0,0},
 {"UW",VOWEL|VOICED,NOPLACE,{325,1150,2230},{60,95,140},{300,900,2200},190,70,1.0f,0,0,0,0,0,0,0},
 {"ER",VOWEL|VOICED,NOPLACE,{470,1290,1620},{70,70,110},{0,0,0},180,70,1.0f,0,0,0,0,0,0,0},
 {"AY",VOWEL|VOICED,NOPLACE,{720,1230,2550},{90,75,170},{380,2000,2600},240,120,1.0f,0,0,0,0,0,0,0},
 {"AW",VOWEL|VOICED,NOPLACE,{710,1290,2500},{85,80,160},{410,880,2350},240,110,1.0f,0,0,0,0,0,0,0},
 {"OY",VOWEL|VOICED,NOPLACE,{540,860,2450},{80,80,140},{370,1920,2500},265,140,1.0f,0,0,0,0,0,0,0},

 {"W",GLIDE|VOICED,LAB,{300,640,2150},{55,85,120},{0,0,0},75,50,0.75f,0,0,0,0,0,0,0},
 {"Y",GLIDE|VOICED,PAL,{270,2180,3000},{50,130,280},{0,0,0},75,42,0.75f,0,0,0,0,0,0,0},
 {"R",GLIDE|VOICED,ALV,{330,1120,1480},{70,95,120},{0,0,0},75,40,0.8f,0,0,0,0,0,0,0},
 {"L",GLIDE|VOICED,ALV,{340,1080,2780},{55,95,240},{0,0,0},75,42,0.75f,0,0,0,0,0,0,0},

 {"M",NASAL|VOICED,LAB,{270,1150,2150},{70,220,250},{0,0,0},75,55,0.45f,0,0,0,0,0,0,0},
 {"N",NASAL|VOICED,ALV,{270,1500,2500},{70,260,260},{0,0,0},68,48,0.45f,0,0,0,0,0,0,0},
 {"NG",NASAL|VOICED,VEL,{270,2050,2750},{70,260,280},{0,0,0},88,58,0.45f,0,0,0,0,0,0,0},

 {"P",STOP,LAB,{230,950,2200},{90,140,200},{0,0,0},88,50,0,900,900,0.35f,2300,2500,0.10f,0.05f},
 {"B",STOP|VOICED,LAB,{210,950,2200},{70,110,160},{0,0,0},80,52,0,800,900,0.28f,2200,2500,0.06f,0.03f},
 {"T",STOP,ALV,{230,1750,2650},{100,150,250},{0,0,0},75,46,0,4200,1700,0.85f,6800,2600,0.45f,0.04f},
 {"D",STOP|VOICED,ALV,{210,1750,2650},{70,110,180},{0,0,0},70,42,0,4000,1700,0.55f,6200,2600,0.25f,0.02f},
 {"K",STOP,VEL,{230,1900,2350},{100,150,250},{0,0,0},82,52,0,1900,450,0.90f,4300,1800,0.15f,0.02f},
 {"G",STOP|VOICED,VEL,{210,1900,2350},{70,110,180},{0,0,0},76,50,0,1900,450,0.55f,4300,1800,0.08f,0.02f},
 {"CH",STOP|FRIC,PAL,{260,1850,2700},{100,150,250},{0,0,0},125,85,0,2750,700,0.85f,4600,1800,0.42f,0.02f},
 {"JH",STOP|FRIC|VOICED,PAL,{230,1850,2700},{70,120,200},{0,0,0},105,65,0.32f,2700,700,0.55f,4500,1800,0.28f,0.02f},

 {"F",FRIC,LAB,{300,1050,2200},{150,130,180},{0,0,0},105,70,0,1500,3000,0.045f,7600,4500,0.15f,0.03f},
 {"V",FRIC|VOICED,LAB,{260,1050,2200},{80,120,160},{0,0,0},62,42,0.5f,1500,3000,0.03f,7400,4500,0.07f,0.015f},
 {"TH",FRIC,DEN,{300,1350,2600},{150,130,200},{0,0,0},95,62,0,1700,2500,0.03f,6300,4500,0.10f,0.02f},
 {"DH",FRIC|VOICED,DEN,{270,1350,2600},{80,120,180},{0,0,0},50,32,0.5f,1600,2500,0.015f,6000,4500,0.035f,0.01f},
 {"S",FRIC,ALV,{300,1650,2600},{150,150,220},{0,0,0},110,68,0,5400,1500,0.55f,7600,2200,0.60f,0.02f},
 {"Z",FRIC|VOICED,ALV,{260,1650,2600},{80,120,180},{0,0,0},80,46,0.42f,5300,1500,0.34f,7500,2200,0.36f,0.01f},
 {"SH",FRIC,PAL,{300,1850,2700},{150,150,220},{0,0,0},115,80,0,2700,600,0.60f,4700,1800,0.38f,0.02f},
 {"ZH",FRIC|VOICED,PAL,{260,1850,2700},{80,130,200},{0,0,0},75,48,0.42f,2650,600,0.36f,4600,1800,0.22f,0.01f},
 {"HH",ASPIR,NOPLACE,{500,1400,2450},{180,150,220},{0,0,0},70,42,0,1500,2500,0.03f,0,0,0,0.0f},
 /* Flap: the quick American T/D in "water". */
 {"DX",STOP|VOICED,ALV,{300,1750,2600},{80,110,170},{0,0,0},28,24,0,4000,2000,0.10f,0,0,0,0},
};
#define NDEFS ((int)(sizeof DEFS / sizeof *DEFS))

static const Def *find_def(const char *name) {
    for (int i = 0; i < NDEFS; i++) if (!strcmp(DEFS[i].name, name)) return &DEFS[i];
    return NULL;
}

typedef struct {
    const Def *d;
    int stress, word_start, content;
    float f[3], g[3];          /* targets after context is applied */
    double ms;                 /* total length */
    double closure, burst, asp; /* stop phases; asp = breathy start of a vowel */
} Seg;

VoiceParams voice_fred(void) {
    VoiceParams p = { 200, 100, 0.55, 1.05, 0.7, 0.9 };
    return p;
}

/* ---- small DSP pieces ---- */
typedef struct { double a, b, c, y1, y2; } Reso;

static void reso_set(Reso *r, double f, double bw) { /* unity gain at DC */
    double e = exp(-PI * bw / VOICE_RATE);
    r->c = -e * e;
    r->b = 2 * e * cos(2 * PI * f / VOICE_RATE);
    r->a = 1 - r->b - r->c;
}
static double reso_run(Reso *r, double x) {
    double y = r->a * x + r->b * r->y1 + r->c * r->y2;
    r->y2 = r->y1; r->y1 = y;
    return y;
}
typedef struct { double a, b, c, x1, x2; } Zero;
static void zero_set(Zero *z, double f, double bw) {
    double e = exp(-PI * bw / VOICE_RATE), c = -e * e, b = 2 * e * cos(2 * PI * f / VOICE_RATE), a = 1 - b - c;
    z->a = 1 / a; z->b = -b / a; z->c = -c / a;
}
static double zero_run(Zero *z, double x) {
    double y = z->a * x + z->b * z->x1 + z->c * z->x2;
    z->x2 = z->x1; z->x1 = x;
    return y;
}
typedef struct { double b0, a1, a2, x1, x2, y1, y2; } Band;
static void band_set(Band *q, double f, double bw) { /* unity gain at the peak */
    if (f > VOICE_RATE * 0.47) f = VOICE_RATE * 0.47;
    double w = 2 * PI * f / VOICE_RATE, al = sin(w) * bw / (2 * f), n = 1 + al;
    q->b0 = al / n; q->a1 = -2 * cos(w) / n; q->a2 = (1 - al) / n;
}
static double band_run(Band *q, double x) {
    double y = q->b0 * (x - q->x2) - q->a1 * q->y1 - q->a2 * q->y2;
    q->x2 = q->x1; q->x1 = x; q->y2 = q->y1; q->y1 = y;
    return y;
}

typedef struct {
    Reso r[6], np; Zero nz; Band n1, n2;
    double phase, tilt, av, ah, af, f0;
    uint32_t seed;
    VoiceParams p;
    int16_t *out; size_t n, cap; int oom;
} Synth;

static double noise(Synth *s) {
    s->seed = s->seed * 1664525u + 1013904223u;
    return (double)(int32_t)s->seed / 2147483648.0;
}
static void emit(Synth *s, double x) {
    if (s->n == s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 65536;
        int16_t *o = realloc(s->out, cap * sizeof *o);
        if (!o) { s->oom = 1; return; }
        s->out = o; s->cap = cap;
    }
    x = tanh(x * 1.15) * 0.92 * s->p.volume;
    s->out[s->n++] = (int16_t)(x * 32767);
}

static double ease(double x) { /* 1 at the boundary, 0 once the move is done */
    if (x >= 1) return 0;
    if (x <= 0) return 1;
    return 0.5 + 0.5 * cos(PI * x);
}

/* How far consonant c lets vowel formant k pull the boundary value. */
static double pull(const Def *c, int k) {
    if (c->kind & GLIDE) return k == 0 ? 0.35 : 0.30;
    if (k == 0) return (c->kind & (STOP | NASAL)) ? 0.45 : 0.35;
    if (c->place == LAB) return k == 1 ? 0.62 : 0.55;
    if (c->place == VEL) return 0.55;
    if (c->place == PAL) return 0.35;
    return k == 1 ? 0.42 : 0.55;
}
static double vowel_move(const Def *c) { /* ms spent moving on the vowel side */
    if (c->kind & GLIDE) return 78;
    if (c->place == VEL) return 58;
    if (c->place == LAB) return 42;
    return 50;
}
static int openish(const Def *d) { return (d->kind & VOWEL) != 0; }

static double edge(const Seg *a, const Seg *b, int k) { /* formant value at a|b */
    double x = a->g[k] > 0 ? a->g[k] : a->f[k], y = b->f[k];
    if (openish(a->d) && !openish(b->d)) return y + pull(b->d, k) * (x - y);
    if (openish(b->d) && !openish(a->d)) return x + pull(a->d, k) * (y - x);
    return 0.5 * (x + y);
}
static void moves(const Seg *a, const Seg *b, double *ta, double *tb) {
    if (openish(a->d) && openish(b->d)) { *ta = *tb = 45; return; }
    if (openish(a->d)) { *ta = vowel_move(b->d); *tb = (b->d->kind & GLIDE) ? 35 : 22; return; }
    if (openish(b->d)) { *tb = vowel_move(a->d); *ta = (a->d->kind & GLIDE) ? 30 : 18; return; }
    *ta = *tb = 22;
}

/* ---- timing ---- */
static void set_durations(Seg *s, int n, double speed) {
    int last_vowel = -1;
    for (int i = 0; i < n; i++) if (s[i].d->kind & VOWEL) last_vowel = i;
    for (int i = 0; i < n; i++) {
        const Def *d = s[i].d, *next = i + 1 < n ? s[i + 1].d : NULL;
        int next_new = i + 1 >= n || s[i + 1].word_start;
        double k = 1;
        if (d->kind & VOWEL) {
            int syl = 0;
            for (int j = i; j >= 0; j--) { if (s[j].d->kind & VOWEL) syl++; if (s[j].word_start) break; }
            for (int j = i + 1; j < n && !s[j].word_start; j++) if (s[j].d->kind & VOWEL) syl++;
            if (syl > 1) k *= 0.88;
            if (syl > 3) k *= 0.92;
            if (!s[i].stress) k *= 0.62;
            else if (s[i].stress == 2) k *= 0.85;
            if (!s[i].content) k *= 0.88;
            if (next && !next_new) {
                if ((next->kind & (STOP | FRIC)) && !(next->kind & VOICED)) k *= 0.78;
                else if ((next->kind & FRIC) && (next->kind & VOICED)) k *= 1.15;
                else if (next->kind & NASAL) k *= 0.9;
            }
        } else {
            int prev_c = i > 0 && !s[i].word_start && !(s[i - 1].d->kind & VOWEL);
            int next_c = next && !next_new && !(next->kind & VOWEL);
            if (prev_c || next_c) k *= 0.78;
            if (!s[i].word_start && !s[i].stress) k *= 0.88;
        }
        if (last_vowel >= 0 && i >= last_vowel) k *= (d->kind & VOWEL) ? 1.40 : 1.18;
        double ms = (d->dur - d->min) * k + d->min;
        s[i].ms = d->min * 0.75 > ms / speed ? d->min * 0.75 : ms / speed;
    }
}

static void set_context(Seg *s, int n) {
    for (int i = 0; i < n; i++) {
        const Def *d = s[i].d;
        Seg *prev = i ? &s[i - 1] : NULL, *next = i + 1 < n ? &s[i + 1] : NULL;
        for (int k = 0; k < 3; k++) { s[i].f[k] = d->f[k]; s[i].g[k] = d->g[k]; }
        if (d->place == VEL) { /* tongue body follows the vowel */
            const Def *v = next && openish(next->d) ? next->d : prev && openish(prev->d) ? prev->d : NULL;
            if (v) {
                double f2 = v == (prev ? prev->d : NULL) && v->g[1] > 0 ? v->g[1] : v->f[1];
                f2 = f2 * 0.85 + 420;
                s[i].f[1] = (float)(f2 < 1100 ? 1100 : f2 > 2350 ? 2350 : f2);
                s[i].f[2] = s[i].f[1] + 420 > 2300 ? s[i].f[1] + 420 : 2300;
            }
        }
        if (!strcmp(d->name, "L") && prev && openish(prev->d) && !(next && openish(next->d))) {
            s[i].f[0] = 430; s[i].f[1] = 830; s[i].f[2] = 2650; /* dark L */
        }
        if (!strcmp(d->name, "UW") && prev && (prev->d->place == ALV || prev->d->place == PAL)) {
            s[i].f[1] = 1500; s[i].g[1] = 1080; /* "new", "to" sit further forward */
        }
    }
    for (int i = n - 1; i >= 0; i--) if ((s[i].d->kind & ASPIR) && i + 1 < n)
        for (int k = 0; k < 3; k++) s[i].f[k] = s[i + 1].f[k];

    for (int i = 0; i < n; i++) if (s[i].d->kind & STOP) {
        const Def *d = s[i].d;
        Seg *next = i + 1 < n ? &s[i + 1] : NULL;
        int voiced = d->kind & VOICED;
        if (!strcmp(d->name, "DX")) { s[i].closure = s[i].ms * 0.8; s[i].burst = s[i].ms * 0.2; continue; }
        if (d->kind & FRIC) { s[i].closure = s[i].ms * 0.36; s[i].burst = s[i].ms - s[i].closure; continue; }
        s[i].burst = voiced ? 9 : d->place == VEL ? 22 : d->place == ALV ? 17 : 11;
        s[i].closure = s[i].ms * 0.8;
        if (next && (next->d->kind & (STOP | FRIC)) && !next->word_start) s[i].burst *= 0.6;
        s[i].ms = s[i].closure + s[i].burst;
        if (!voiced && next && (next->d->kind & (VOWEL | GLIDE))) {
            int after_s = i > 0 && !strcmp(s[i - 1].d->name, "S") && !s[i].word_start;
            double a = after_s ? 6 : (next->stress || s[i].word_start) ? 52 : 28;
            if (next->d->kind & GLIDE) a += after_s ? 0 : 12;
            next->asp = a; next->ms += a * 0.6;
        } else if (!voiced && !next) s[i].ms += 32; /* breath after a final stop */
    }
}

/* ---- pitch ---- */
typedef struct { double at, width, height; } Accent;

static double pitch_at(double t, double total, const Accent *a, int na, double nucleus, char end, const VoiceParams *p) {
    double q = p->inflection, f = 1.05 - 0.12 * q * (total > 0 ? t / total : 0);
    for (int i = 0; i < na; i++) {
        double x = fabs(t - a[i].at) / a[i].width;
        if (x < 1) f += a[i].height * q * (0.5 + 0.5 * cos(PI * x));
    }
    if (t > nucleus && total > nucleus) {
        double x = (t - nucleus) / (total - nucleus);
        if (end == '?') f += 0.62 * q * x * x;
        else if (end == ',') f += 0.16 * q * x - 0.10 * q * sin(PI * x);
        else f -= 0.40 * q * x;
    }
    return p->pitch * f;
}

static void silence(Synth *s, double ms) {
    int n = (int)(ms * VOICE_RATE / 1000);
    s->av = s->ah = s->af = 0;
    for (int i = 0; i < n; i++) emit(s, 0);
}

static void render(Synth *s, Seg *seg, int n, char end) {
    double total = 0, nucleus = 0, t0 = 0;
    Accent *acc = calloc((size_t)(n > 0 ? n : 1), sizeof *acc);
    if (!acc) { s->oom = 1; return; }
    int na = 0;
    for (int i = 0; i < n; i++) {
        if ((seg[i].d->kind & VOWEL) && seg[i].stress == 1 && seg[i].content) {
            acc[na].at = total + seg[i].ms * 0.4; acc[na].width = 130 + seg[i].ms * 0.4;
            acc[na].height = na == 0 ? 0.24 : 0.17; na++;
            nucleus = total + seg[i].ms * 0.4;
        }
        total += seg[i].ms;
    }
    const double head = s->p.head, buzz = s->p.buzz;
    for (int i = 0; i < n && !s->oom; i++) {
        Seg *c = &seg[i], *pr = i ? &seg[i - 1] : NULL, *nx = i + 1 < n ? &seg[i + 1] : NULL;
        const Def *d = c->d;
        double lt = 0, rt = 0, dummy;
        if (pr) moves(pr, c, &dummy, &lt);
        if (nx) moves(c, nx, &rt, &dummy);
        if (lt + rt > c->ms && lt + rt > 0) { /* keep short segments from overshooting */
            double k = c->ms / (lt + rt) * 0.5 + 0.5; lt *= k; rt *= k;
        }
        int steps = (int)(c->ms * VOICE_RATE / 1000 / STEP + 0.5);
        if (nx || pr) if (steps < 1) steps = 1;
        for (int j = 0; j < steps; j++) {
            double t = (j + 0.5) * STEP * 1000.0 / VOICE_RATE, f[3], bw[3];
            for (int k = 0; k < 3; k++) {
                double base = c->f[k];
                if (c->g[k] > 0) {
                    double x = (t / c->ms - 0.22) / 0.6;
                    x = x < 0 ? 0 : x > 1 ? 1 : x;
                    base += (c->g[k] - c->f[k]) * (0.5 - 0.5 * cos(PI * x));
                }
                f[k] = base; bw[k] = d->b[k];
                if (pr && lt > 0) f[k] += (edge(pr, c, k) - c->f[k]) * ease(t / lt);
                if (nx && rt > 0) f[k] += (edge(c, nx, k) - (c->g[k] > 0 ? c->g[k] : c->f[k])) * ease((c->ms - t) / rt);
                f[k] *= k ? head : sqrt(head);
            }
            /* source levels */
            double av = d->av, ah = 0, af = 0;
            const Def *shape = d;
            if (d->kind & STOP) {
                av = 0;
                if (t < c->closure) av = (d->kind & VOICED) ? (!strcmp(d->name, "DX") ? 0.35 : 0.16) : 0;
                else if (t < c->closure + c->burst) {
                    double x = (t - c->closure) / c->burst;
                    if (d->kind & FRIC) { af = x < 0.12 ? 1.0 : 0.85 * (1 - 0.45 * x); av = d->av; }
                    else { af = MIX_BURST * (1 - 0.75 * x); av = (d->kind & VOICED) ? 0.25 : 0; }
                } else { ah = 0.10; af = 0.10; }
            } else if (d->kind & FRIC) {
                double r = t / 25, q = (c->ms - t) / 22;
                af = r < 1 ? 0.3 + 0.7 * r : 1;
                if (q < 1) af *= 0.35 + 0.65 * q;
            } else if (d->kind & ASPIR) {
                ah = 0.34; af = 1;
                if (pr && (pr->d->kind & VOICED)) av = 0.18;
            } else if (c->asp > 0 && t < c->asp) {
                av = 0; ah = MIX_BREATH;
                bw[0] += 160;
            } else if (openish(d)) {
                if (!pr && t < 25) av *= 0.35 + 0.65 * t / 25;
                if (!nx && c->ms - t < 70) av *= 0.15 + 0.85 * (c->ms - t) / 70;
                if (!c->stress) av *= 0.88;
            } else if (!nx && c->ms - t < 50) av *= 0.2 + 0.8 * (c->ms - t) / 50;

            /* nasal coupling spreads a little into neighbours */
            double nz = 270;
            if (d->kind & NASAL) nz = 470;
            else if (openish(d)) {
                if (pr && (pr->d->kind & NASAL)) nz += 130 * ease(t / 50);
                if (nx && (nx->d->kind & NASAL)) nz += 130 * ease((c->ms - t) / 70);
            }
            for (int k = 0; k < 3; k++) reso_set(&s->r[k], f[k], bw[k]);
            reso_set(&s->np, 270, 100);
            zero_set(&s->nz, nz, 100);
            if (shape->nf1 > 0) {
                double c1 = shape->nf1;
                if (d->place == VEL) c1 = c->f[1] * head;
                band_set(&s->n1, c1, shape->nb1);
                if (shape->nf2 > 0) band_set(&s->n2, shape->nf2, shape->nb2);
            }
            double now = t0 + t, want = pitch_at(now, total, acc, na, nucleus, end, &s->p);
            if (s->f0 <= 0) s->f0 = want;
            s->f0 += (want - s->f0) * 0.06;

            double open = 0.62 - 0.17 * buzz, tk = 0.42 - 0.34 * buzz;
            double quick = (d->kind & STOP) ? 0.05 : 0.012; /* level smoothing */
            for (int q = 0; q < STEP; q++) {
                s->av += (av - s->av) * 0.015;
                s->ah += (ah - s->ah) * 0.02;
                s->af += (af - s->af) * quick;
                double g = 0;
                for (int o = 0; o < 4; o++) { /* oversampled pulse keeps pitch smooth */
                    s->phase += s->f0 / (VOICE_RATE * 4.0);
                    if (s->phase >= 1) s->phase -= 1;
                    double x = s->phase / open;
                    if (x < 1) g += 2 * x - 3 * x * x;
                }
                g *= 0.25;
                s->tilt += (g - s->tilt) * (1 - tk);
                double w = noise(s);
                double src = s->tilt * s->av + w * s->ah * (s->phase < open ? 0.7 : 0.45);
                double y = zero_run(&s->nz, reso_run(&s->np, src));
                for (int k = 5; k >= 0; k--) y = reso_run(&s->r[k], y);
                double fr = 0;
                if (s->af > 1e-4) {
                    double m = w * s->af * ((d->kind & VOICED) && (d->kind & FRIC) ? (s->phase < open ? 1.15 : 0.6) : 1);
                    fr = shape->ng1 * band_run(&s->n1, m) + shape->flat * m;
                    if (shape->nf2 > 0) fr += shape->ng2 * band_run(&s->n2, m);
                }
                emit(s, y * MIX_VOICE + fr * MIX_NOISE);
            }
        }
        t0 += c->ms;
    }
    free(acc);
}

int16_t *voice_speak(const char *text, const VoiceParams *vp, size_t *samples) {
    Synth s;
    memset(&s, 0, sizeof s);
    s.p = vp ? *vp : voice_fred();
    if (s.p.wpm < 60) s.p.wpm = 60;
    if (s.p.wpm > 500) s.p.wpm = 500;
    if (s.p.pitch < 40) s.p.pitch = 40;
    if (s.p.pitch > 400) s.p.pitch = 400;
    s.seed = 19840124u;
    reso_set(&s.r[3], 3350 * s.p.head, 230);
    reso_set(&s.r[4], 3900 * s.p.head, 300);
    reso_set(&s.r[5], 5100 * s.p.head, 700);
    double speed = s.p.wpm / 175.0;

    PhoneList pl = { 0 };
    text_to_phones(text, &pl);
    Seg *seg = calloc((size_t)pl.n + 1, sizeof *seg);
    if (!seg) { free(pl.v); return NULL; }
    silence(&s, 20);
    int n = 0;
    for (int i = 0; i < pl.n && !s.oom; i++) {
        Phone *q = &pl.v[i];
        if (q->name[0]) {
            const Def *d = find_def(q->name);
            if (!d) continue;
            seg[n].d = d; seg[n].stress = q->stress; seg[n].word_start = q->word_start; seg[n].content = q->content;
            n++;
            continue;
        }
        if (n) {
            set_durations(seg, n, speed);
            set_context(seg, n);
            render(&s, seg, n, q->end);
            memset(seg, 0, sizeof *seg * (size_t)n);
            n = 0;
        }
        silence(&s, (q->end == ',' ? 170 : 340) / (speed > 1 ? sqrt(speed) : speed));
        s.f0 = 0;
    }
    free(seg); free(pl.v);
    if (s.oom) { free(s.out); return NULL; }
    if (samples) *samples = s.n;
    return s.out;
}

static void put32(unsigned char *p, uint32_t v) { p[0] = v & 255; p[1] = v >> 8 & 255; p[2] = v >> 16 & 255; p[3] = v >> 24; }

unsigned char *voice_wav(const char *text, const VoiceParams *p, size_t *bytes) {
    size_t n = 0;
    int16_t *pcm = voice_speak(text, p, &n);
    if (!pcm) return NULL;
    unsigned char *w = malloc(44 + n * 2);
    if (!w) { free(pcm); return NULL; }
    memcpy(w, "RIFF....WAVEfmt ", 16);
    put32(w + 4, (uint32_t)(36 + n * 2));
    put32(w + 16, 16);
    w[20] = 1; w[21] = 0; w[22] = 1; w[23] = 0;
    put32(w + 24, VOICE_RATE); put32(w + 28, VOICE_RATE * 2);
    w[32] = 2; w[33] = 0; w[34] = 16; w[35] = 0;
    memcpy(w + 36, "data", 4);
    put32(w + 40, (uint32_t)(n * 2));
    for (size_t i = 0; i < n; i++) { w[44 + i * 2] = (unsigned char)(pcm[i] & 255); w[45 + i * 2] = (unsigned char)(pcm[i] >> 8 & 255); }
    free(pcm);
    if (bytes) *bytes = 44 + n * 2;
    return w;
}
