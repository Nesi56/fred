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
          "  -H SCALE  voice size, above 1 is smaller, default 1.05\n"
          "  -v 0..1   volume\n"
          "  -m        input is Markdown; skip code blocks\n"
          "  -P        print phonemes instead of speaking\n", f);
    return f == stderr ? 2 : 0;
}

int main(int argc, char **argv) {
    VoiceParams v = voice_fred();
    const char *out = NULL;
    int c, md = 0, ph = 0;
    while ((c = getopt(argc, argv, "o:r:p:i:b:H:v:mPh")) != -1) switch (c) {
        case 'o': out = optarg; break;
        case 'r': v.wpm = atof(optarg); break;
        case 'p': v.pitch = atof(optarg); break;
        case 'i': v.inflection = atof(optarg); break;
        case 'b': v.buzz = atof(optarg); break;
        case 'H': v.head = atof(optarg); break;
        case 'v': v.volume = atof(optarg); break;
        case 'm': md = 1; break;
        case 'P': ph = 1; break;
        case 'h': return usage(stdout);
        default: return usage(stderr);
    }
    size_t n = 0, cap = 4096;
    char *text = malloc(cap);
    if (!text) return 1;
    if (optind < argc) {
        for (int i = optind; i < argc; i++) {
            size_t l = strlen(argv[i]);
            while (n + l + 2 > cap) { cap *= 2; char *t = realloc(text, cap); if (!t) return 1; text = t; }
            if (n) text[n++] = ' ';
            memcpy(text + n, argv[i], l); n += l;
        }
    } else for (size_t r; (r = fread(text + n, 1, cap - n - 1, stdin)) > 0;) {
        n += r;
        if (cap - n < 2) { cap *= 2; char *t = realloc(text, cap); if (!t) return 1; text = t; }
    }
    text[n] = 0;
    if (md) { char *t = voice_plain(text); free(text); text = t; }
    if (ph) { char *s = voice_phonemes(text); fputs(s ? s : "", stdout); free(s); free(text); return 0; }
    size_t bytes = 0;
    unsigned char *wav = voice_wav(text, &v, &bytes);
    free(text);
    if (!wav) { fputs("fred-say: out of memory\n", stderr); return 1; }
    FILE *f = !out ? popen("aplay -q -", "w") : !strcmp(out, "-") ? stdout : fopen(out, "wb");
    if (!f) { perror(out ? out : "aplay"); return 1; }
    int ok = fwrite(wav, 1, bytes, f) == bytes;
    free(wav);
    if (!out) { if (pclose(f)) { fputs("fred-say: could not play sound (is alsa-utils installed? try -o file.wav)\n", stderr); return 1; } }
    else if (f != stdout) ok = !fclose(f) && ok;
    else ok = !fflush(f) && ok;
    return ok ? 0 : 1;
}
