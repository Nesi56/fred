#ifndef FRED_FILES_H
#define FRED_FILES_H
#include "util.h"

/* A project is one folder. Fred reads and works only inside it. */

/* Full path of rel inside root, or NULL if it would leave the folder (.. or a
 * link pointing outside). Parent folders are created when make is set. */
char *project_path(const char *root, const char *rel, int make);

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

/* The passages that best match the query, formatted with file and line. */
int project_search(const char *root, const char *query, int hits, size_t each, Buf *out, Json *sources);

/* The pieces of one text that best match the query, in their order, up to
 * about max bytes. 0 if nothing in it matches. */
int text_passages(const char *text, const char *query, size_t each, size_t max, Buf *out);

void files_cache_dir(const char *dir);
#endif
