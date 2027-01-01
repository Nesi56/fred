/* When Fred guesses ahead and guesses wrong, a chat's running memory has to go back to where
 * it was, to the last bit. This puts one aside, writes over it, brings it back and compares.
 * It needs no model, only the room for one chat. It says "same", or what is not. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../engine/model.h"
#include "../engine/team.h"

#define MIND ((size_t)DELTAS * 32 * 8 * 128 * 16)
#define TAIL ((size_t)DELTAS * 3 * 8192)
#define ECHO ((size_t)9 * 8192)

static void scribble(void *to, size_t bytes, unsigned s) { /* any bits at all, which no rounding would leave as they are */
    unsigned *u = to;
    for (size_t i = 0; i < bytes / sizeof *u; i++) u[i] = s = s * 1664525u + 1013904223u;
}
static void fill(Chat *c, unsigned s) {
    scribble(c->mind, MIND * sizeof(float), s); scribble(c->tail, TAIL * sizeof(float), s + 1); scribble(c->echo, ECHO * sizeof(float), s + 2);
    scribble(c->group, sizeof c->group, s + 3); scribble(c->turn, sizeof c->turn, s + 4);
    c->n = (int)s; c->before[0] = (int)s + 5; c->before[1] = (int)s + 6; c->place = (int)s + 7;
}
static const char *differs(const Chat *c, const Chat *was) {
    return memcmp(c->mind, was->mind, MIND * sizeof(float)) ? "the memory" : memcmp(c->tail, was->tail, TAIL * sizeof(float)) ? "the tail"
         : memcmp(c->echo, was->echo, ECHO * sizeof(float)) ? "the echo" : memcmp(c->group, was->group, sizeof c->group) || memcmp(c->turn, was->turn, sizeof c->turn) ? "the open group"
         : c->n != was->n || c->before[0] != was->before[0] || c->before[1] != was->before[1] || c->place != was->place ? "the place" : NULL;
}
int main(void) {
    team_start(4);
    Chat c, was, aside = { 0 };
    if (chat_new(&c, PIECE_TOKENS, -1) || chat_new(&was, PIECE_TOKENS, -1)) { puts("no memory"); return 1; }
    for (unsigned round = 1; round <= 3; round++) { /* more than once, because going back trades the two places */
        fill(&c, round * 100); fill(&was, round * 100);
        if (chat_aside(&c, &aside)) { puts("no memory"); return 1; }
        const char *what = differs(&c, &was);
        if (what) { printf("putting it aside changed %s, round %u\n", what, round); return 1; }
        fill(&c, round * 100 + 50);
        if (!differs(&c, &was)) { puts("nothing was written over, so nothing was tested"); return 1; }
        chat_back(&c, &aside);
        if ((what = differs(&c, &was))) { printf("%s came back different, round %u\n", what, round); return 1; }
    }
    puts("same");
    return 0;
}
