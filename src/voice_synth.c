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

