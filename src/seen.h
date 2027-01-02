/* What the model has already seen of the project's files.
 *
 * Reading is the slow part: a file of 300 lines takes a laptop two minutes. So a line that still stands above in the
 * chat, just as it is in the file, is not shown a second time. The newest message about a file keeps a mark for each
 * of its lines, in "saw", which the model is not sent. */
#ifndef FRED_SEEN_H
#define FRED_SEEN_H
#include "util.h"

/* Whether its lines are shown with numbers. Those of a program are. In a table or a text a number looks like a part of the
 * file: the small model read such a table twice, or set out to repair it. */
int seen_numbered(const char *path);
/* The file from line start on, up to about most characters or so many lines (0: all). What the model has seen and what has
 * not changed is only named, unless again is set. to: the message this goes into. Returns 1 if something was left out. */
int seen_show(Json *messages, Json *to, const char *path, const char *text, int start, int lines, int again, size_t most, Buf *out);
/* The model wrote the whole file. */
void seen_wrote(Json *messages, Json *to, const char *path, const char *text);
/* The model put len bytes at that place of now, where was had others. Shows the lines there as they are now. */
void seen_edited(Json *messages, Json *to, const char *path, const char *as, const char *was, const char *now, size_t at, size_t len, Buf *out);
void seen_forget(Json *messages, const char *path); /* so that it is shown again; NULL: every file */

/* Text the model wanted to replace, but did not copy exactly. If it is there but for the space around its lines or the line
 * numbers, returns where, with its length in *n and the new text, set in as far as the old, in *with. Otherwise -1, and
 * out gets the lines that come closest, if any do. */
long seen_find(const char *path, const char *text, const char *old, const char *new_text, size_t *n, char **with, Buf *out);
#endif
