/* Text to tokens and back. A token is a piece of a word that the model knows by number. */
#ifndef FRED_WORDS_H
#define FRED_WORDS_H
#include <stddef.h>

enum { END_TEXT = 248044, TURN_START = 248045, TURN_END = 248046, PICTURE_START = 248053, PICTURE_END = 248054, PICTURE = 248056,
       CALL_START = 248058, CALL_END = 248059, THINK_START = 248068, THINK_END = 248069, WORDS = 248077 };

typedef struct { int *t; int n, cap; } Tokens;
void token_add(Tokens *l, int t);
int words_open(const char *ranks, size_t n);           /* the list in the model file; it has to stay in memory. 0 if all is well */
void words_add(Tokens *l, const char *s, size_t n);    /* plain text: no control tokens come out of it */
const char *word(int token, int *n);                   /* the bytes of a token; control tokens have names such as <think> */
#endif
