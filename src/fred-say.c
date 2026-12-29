/* fred-say: Fred's voice as a plain command. Text in, sound out. */
#include "voice.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int usage(FILE *f) {
    fputs("fred-say [options] [text...]      (reads stdin when no text is given)\n"
          "  -o FILE   write a WAV file (- for stdout); otherwise play it with aplay\n"
          "  -r WPM    speed, default 200\n"
          "  -p HZ     pitch, default 100\n"
          "  -i 0..1   inflection, 0 is a flat monotone\n"
          "  -b 0..1   buzz, 1 is the most electronic\n"
          "  -H SCALE  voice size, above 1 is smaller, default 1\n"
          "  -v 0..1   volume\n"
          "  -m        input is Markdown; skip code blocks\n"
          "  -P        print phonemes instead of speaking\n", f);
    return f == stderr ? 2 : 0;
}

