/* A page that he wrote for show_visual. Nothing here could run its script, but one thing can be seen by reading it. */
#ifndef FRED_PAGE_H
#define FRED_PAGE_H
#include "util.h"

/* He likes to write down the formulas first, and the sliders that they need after them. There the browser stops: "can't access
 * 'w' before initialization". Only the order is wrong, and that needs no model: the line goes behind the one that makes what it
 * uses. wrong is what ui/app.js says of the page. NULL if it is something else, or not that simple. */
char *page_in_order(const char *page, const char *wrong);
#endif
