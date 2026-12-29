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
