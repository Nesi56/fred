/* Fred's voice: a formant speech synthesizer written from scratch.
 * No recordings, no voice data files, no network. libc and libm only. */
#ifndef FRED_VOICE_H
#define FRED_VOICE_H
#include <stddef.h>
#include <stdint.h>

#define VOICE_RATE 22050

typedef struct {
    double wpm;        /* speaking rate, words per minute */
    double pitch;      /* base pitch in Hz */
    double inflection; /* 0 = pure monotone, 1 = lively */
    double head;       /* vocal tract scale: >1 smaller head, <1 bigger head */
    double buzz;       /* 0 = soft, 1 = sharp and electronic */
    double volume;     /* 0..1 */
} VoiceParams;

VoiceParams voice_fred(void);

/* Speak UTF-8 text. Returns malloc'd mono 16-bit PCM, or NULL if out of memory. */
int16_t *voice_speak(const char *text, const VoiceParams *p, size_t *samples);

/* Same, wrapped in a WAV header. */
unsigned char *voice_wav(const char *text, const VoiceParams *p, size_t *bytes);

/* Phonemes that would be spoken, for checking pronunciation. */
char *voice_phonemes(const char *text);

/* Turn Markdown into something worth reading aloud. Code blocks are skipped. */
char *voice_plain(const char *markdown);
#endif
