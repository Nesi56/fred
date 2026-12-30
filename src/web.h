#ifndef FRED_WEB_H
#define FRED_WEB_H
#include "util.h"

/* The internet, for chats in which the user switched it on. curl does the
 * talking. Addresses in the user's own network are refused, so that a web page
 * cannot make Fred look around in it (FRED_WEB_LOCAL=1 allows them). */

void web_init(const char *cache); /* folder for downloads under way */

/* One request. head is a file with extra header lines, or NULL. The answer
 * goes to body. Returns the HTTP status, or 0 and *why. No redirects. */
int web_get(const char *url, const char *head, size_t max, Flag *stop, Buf *body, const char **why);

/* The results of a search, ready for the model. 0 and an explanation in out if it failed. */
int web_search(const char *query, Flag *stop, Buf *out);
/* The text of a page or document: the passages about something, or part 1, 2... */
int web_read(const char *url, const char *about, int part, Flag *stop, Buf *out);

/* The text of an HTML page, with its links gathered below it. */
char *html_text(const char *html, const char *base);

int web_key_ok(const char *key);
#endif
