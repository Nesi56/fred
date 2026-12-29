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
#define MIX_BREATH 0.25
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

