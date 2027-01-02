/* guess MODEL PAIRS [TOKENS FIRST]: reads the same tokens one at a time, and again with guesses among them, right ones
 * and wrong ones. What follows each token, and what the chat remembers at the end, must be the same to the last bit.
 * It says "same", or what is not. It needs the model, and about 6 GB for it. */
#include "../engine/model.h"
#include "../engine/team.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { N = 72 };
static unsigned dice = 7;
static int roll(int below) { dice = dice * 1664525u + 1013904223u; return (int)((dice >> 16) % (unsigned)below); }
static void read_on(Chat *c, const int *t, int n, float *out) { Batch b = { .token = t, .n = n, .want = out ? 2 : 0, .out = out }; model_run(c, &b); }

int main(int argc, char **v) {
    int first = argc > 3 ? atoi(v[3]) : 21, wrong = 0, right = 0, passes = 0;
    if (argc < 3) { fputs("usage: guess MODEL PAIRS [TOKENS FIRST]\n", stderr); return 2; }
    team_start(0);
    if (model_open(v[1], v[2], NULL, 5e9, 512)) { printf("%s\n", load_error); return 1; }
    int *t = malloc(sizeof(int) * (size_t)(first + N + 1));
    for (int i = 0; i < first + N + 1; i++) t[i] = i % 7 > 2 && i > 40 ? t[i - 40] : 300 + roll(40000); /* any tokens will do; some come back */
    Chat one, two, other;
    if (chat_new(&one, first + N + 8, -1) || chat_new(&two, first + N + 8, -1) || chat_new(&other, 64, -1)) { puts("no memory"); return 1; }
    for (int at = 0; at < first; at += 512) { int n = first - at < 512 ? first - at : 512; read_on(&one, t + at, n, NULL); read_on(&two, t + at, n, NULL); }
    float *want = malloc(sizeof(float) * VOCAB * N), *got = malloc(sizeof(float) * VOCAB * (1 + GUESSES));
    uint8_t *a = malloc(state_bytes), *b = malloc(state_bytes);
    for (int i = 0; i < N; i++) read_on(&one, t + first + i, 1, want + (size_t)i * VOCAB);
    for (int at = 0; at < N; passes++) {
        int k = roll(1 + GUESSES), good = k ? roll(k + 1) : 0, in[1 + GUESSES];
        if (k > N - 1 - at) k = good = N - 1 - at < GUESSES ? N - 1 - at : GUESSES;
        for (int i = 0; i <= k; i++) in[i] = t[first + at + i] + (i > good ? 1 + roll(50) : 0);
        Batch g = { .token = in, .n = 1 + k, .want = 2, .out = got, .guessed = k > 0 };
        model_run(&two, &g);
        if (k) model_right(&two, good);
        for (int i = 0; i <= good; i++) if (memcmp(got + (size_t)i * VOCAB, want + (size_t)(at + i) * VOCAB, VOCAB * sizeof *got)) { printf("token %d differs, number %d of a pass with %d guesses, %d of them right\n", at + i, i, k, good); return 1; }
        at += 1 + good; right += good; wrong += k - good;
        if (two.n != first + at) { printf("the chat is at token %d and not at %d\n", two.n, first + at); return 1; }
        if (passes % 5 == 3) read_on(&other, t + roll(first), 1, NULL);      /* another chat in between */
        if (passes % 7 == 5) chat_save(&two, a);                             /* or a moment to go back to */
    }
    chat_save(&one, a); chat_save(&two, b);
    if (memcmp(a, b, state_bytes)) { size_t i = 0; while (a[i] == b[i]) i++; printf("what it remembers differs, from byte %zu of %zu\n", i, state_bytes); return 1; }
    if (!right || !wrong) { puts("there were no guesses of both kinds"); return 1; }
    chat_load(&one, a); read_on(&one, t + first, 1, want); chat_load(&two, b); read_on(&two, t + first, 1, got);
    puts(memcmp(want, got, VOCAB * sizeof *got) ? "it goes on differently" : "same");
    fprintf(stderr, "%d passes, %d guesses right, %d wrong\n", passes, right, wrong);
    return 0;
}
