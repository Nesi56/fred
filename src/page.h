/* A page that he wrote for show_visual. Nothing here could run its script, but some things can be seen by reading it. */
#ifndef FRED_PAGE_H
#define FRED_PAGE_H
#include "util.h"

/* Three mistakes of his that need no model to put right. wrong is what ui/app.js says of the page. NULL if it is something else,
 * or not that simple.
 * - He likes to write down the formulas first, and the sliders that they need after them: "can't access 'w' before
 *   initialization". The line goes behind the one that makes what it uses.
 * - The script stands above the table that it fills: "document.querySelector(...) is null". The scripts go to the end.
 * - He changes a line, and now a name is made twice: "redeclaration of const rows". The second time it only gets its new value. */
char *page_in_order(const char *page, const char *wrong);

/* "Moving Mass changes nothing." In a gyroscope the mass cancels out, and there are sliders he forgot to use. What is left is as
 * good without them, and another round takes him most of a minute. So the page with a line in front of it that leaves them out.
 * NULL if something else is wrong, too, or if that did not help. page_with_all() takes that line out again. */
char *page_without(const char *page, const char *wrong);
void page_with_all(char *page);

/* A loop that never ends stops all of Fred in the browser, not only the page: for (let t = 0; t <= T; t += T / 100), once the
 * slider behind T is at 0. So each loop asks fred.on() every time round (ui/visual.html), which throws after a few seconds. */
#define PAGE_ON "fred.on()" /* ui/app.js takes it out again, with the comma behind it, before it shows him a line */
void page_guarded(const char *page, size_t n, Buf *out);
#endif
