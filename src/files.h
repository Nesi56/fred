#ifndef FRED_FILES_H
#define FRED_FILES_H
#include "util.h"

/* A project is one folder, and every chat has one of its own. Fred reads and works only inside them. */

/* Full path of rel inside root, or NULL if it would leave the folder (.. or a
 * link pointing outside). Parent folders are created when make is set. */
char *project_path(const char *root, const char *rel, int make);

/* A name that is not taken in root yet: rel, or rel with -2, -3 and so on before its ending. */
char *file_unused(const char *root, const char *rel);
/* A short file name made of some words: "A weight on a spring" gives a-weight-on-a-spring. */
char *file_named(const char *words);
/* Another file with the same bytes. It is there as a whole or not at all. */
int file_copy(const char *from, const char *to);
/* Takes away a folder and all that is in it. Links in it are taken away, not followed. */
int folder_remove(const char *path);

/* Text of a file: source, notes, PDF, Word, slides. NULL and *why on failure. */
char *file_text(const char *path, const char **why);
/* Whether that is a PDF, Word or similar file, so that file_text gives what is in it, not the file itself. */
int file_document(const char *path);

/* The image type if these bytes are a picture the chat can show, or NULL. */
const char *picture_type(const char *data, size_t n);
int picture_name(const char *path); /* does the name look like a picture? */
/* The same, for a file, read from its first bytes. NULL and *why if it is not one. */
const char *picture_of(const char *path, const char **why);
/* Why the engine cannot be given this picture, although the chat can show it. NULL if it can. */
const char *picture_unseen(const char *path);
/* A picture as a data: address for the engine, which reads fewer kinds than the chat shows.
 * NULL and *why on failure. */
char *picture_uri(const char *path, const char **why);

/* The files Fred can see, in order of their paths, with size and time of the last change. */
typedef struct { char *path; long long size, changed; } FileInfo;
FileInfo *project_files(const char *root, int *n);
void files_free(FileInfo *f, int n);
int files_old(const char *path); /* in a folder called _archive: results of earlier runs */

/* The passages that best match the query, formatted with file and line. skip: a folder to leave out, or NULL. */
int project_search(const char *root, const char *skip, const char *query, int hits, size_t each, Buf *out, Json *sources);

/* Which of some texts fit the query, the best one first: their numbers go into order, and where the piece
 * of it that fits best begins and how long it is into at and len. names may be NULL. Returns how many. */
int texts_best(const char *const *names, const char *const *texts, int n, const char *query, size_t each, int *order, size_t *at, size_t *len);

/* The next word of a text, in small letters and without its ending, as it is searched for, into t. Moves *s behind it. 0 if there is none. */
#define TLEN 32
size_t next_term(const char **s, char *t);
int stop_word(const char *term); /* such as the, how or please: it does not say what a text is about */

/* The pieces of one text that best match the query, in their order, up to
 * about max bytes. 0 if nothing in it matches. */
int text_passages(const char *text, const char *query, size_t each, size_t max, Buf *out);

void files_cache_dir(const char *dir);
#endif
