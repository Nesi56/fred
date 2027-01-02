/* A page that he wrote for show_visual. Nothing here could run its script, but two things can be seen by reading it. */
#ifndef FRED_PAGE_H
#define FRED_PAGE_H
#include "util.h"

/* He likes to write down the formulas first, and the sliders that they need after them. There the browser stops: "can't access
 * 'w' before initialization". Only the order is wrong, and that needs no model: the line goes behind the one that makes what it
 * uses. wrong is what ui/app.js says of the page. NULL if it is something else, or not that simple. */
char *page_in_order(const char *page, const char *wrong);

/* A loop that never ends stops all of Fred in the browser, not only the page: for (let t = 0; t <= T; t += T / 100), once the
 * slider behind T is at 0. So each loop asks fred.on() every time round (ui/visual.html), which throws after a few seconds. */
#define PAGE_ON "fred.on()" /* ui/app.js takes it out again, with the comma behind it, before it shows him a line */
void page_guarded(const char *page, size_t n, Buf *out);
#endif
