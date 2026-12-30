/* Whether code that was just written can be read at all. A mistake that is found right away costs one more edit; one that
 * is found when the program does not start costs reading everything again. */
#ifndef FRED_SYNTAX_H
#define FRED_SYNTAX_H
#include "util.h"

/* Asks the language's own program, if it is on this computer: node for JavaScript, also inside a web page, python3 and bash.
 * They only read the text and run nothing of it. Returns 1 and says in out what is wrong, or 0 if nothing is known to be. */
int syntax_wrong(const char *path, const char *text, Flag *stop, Buf *out);
#endif
