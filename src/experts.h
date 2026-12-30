#ifndef FRED_EXPERTS_H
#define FRED_EXPERTS_H
#include "util.h"

/* The architecture of a project. An expert is a folder with one job, written
 * down in its CONTEXT.md: what it reads, does and writes, and how the result
 * is checked. It is told that and nothing else, so it starts quickly and keeps
 * to its subject. Results are files in its output folder, and they also show
 * how far the work is. The layout is that of the Interpretable Context
 * Methodology, https://github.com/RinDig/icm-architect. */

/* {about, entry, experts, folders: [{path, about}], problems: [{path, text}]} */
Json *experts_map(const char *root);

/* One expert, or NULL if the folder has no contract:
 * {path, title, job, reads: [{path, kind, found, tokens}], needs: [path], writes: [name], load, check,
 *  by: person|command|fred, command, back, state: none|made|pass|fail, why, made: [{path, size}], late: [path]}
 * needs are inputs that are not there; late those that changed after the results were made;
 * back is the expert that puts a failure right, where the check names another one. */
Json *expert_load(const char *root, const char *dir);

/* What an expert is told: its contract and everything that says to read. */
void expert_brief(const char *root, const Json *expert, Buf *out, Json *sources);
/* What whoever checks the result has to see: what went in and what came out. */
void expert_results(const char *root, const Json *expert, Buf *out);

/* Where a path that an expert names is in the project; NULL if outside of it. */
char *expert_path(const char *root, const Json *expert, const char *path);
/* Whether that is in its output folder, where it may put results without asking. */
int expert_owns(const char *root, const Json *expert, const char *path);

/* What it really changes in the project, be it with a command, so that a check need not take its word for it.
 * expert_before: the files as they are when it starts. expert_changed: adds what is different now to was,
 * {path: the text before, null if there was no such file, true if it is not known}; 1 if there is something.
 * expert_diff: puts all of that beside its results, as changes.diff. */
typedef struct Before Before;
Before *expert_before(const char *root, const char *dir);
int expert_changed(const char *root, const char *dir, Before *b, Json *was); /* frees b */
void expert_diff(const char *root, const char *dir, const Json *was);
/* Writes down whether the result is good, beside it. */
int expert_checked(const char *root, const char *dir, int pass, const char *why, const char *notes);

/* The next one in the same row whose work is still to be done, or NULL. */
char *expert_next(const char *root, const char *dir);

/* Makes a row of experts from a ready set. Files that exist are left alone. */
int experts_make(const char *root, const char *set, const char **why);
/* Adds one at the end of the row, for the user to fill in. */
char *expert_new(const char *root, const char *name, const char *job, const char **why);
/* Puts all results into _archive, for a new start. Their place goes to where. */
int experts_fresh(const char *root, Buf *where, const char **why);
#endif
