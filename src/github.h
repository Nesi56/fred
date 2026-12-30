#ifndef FRED_GITHUB_H
#define FRED_GITHUB_H
#include "util.h"

/* The user's GitHub projects. git and curl do the work. The access token is
 * kept in one file that only the user can read. It is never passed on a
 * command line, shown in the browser or given to the model. */

void github_init(const char *data);
/* {connected, login, gh}: gh if this computer has a GitHub login that could be used */
Json *github_state(void);
int github_connect(const char *token, const char **why); /* checks and keeps it */
int github_borrow(const char **why);                     /* takes the token of the gh program */
void github_forget(void);
Json *github_repos(const char **why); /* newest first; NULL on failure */
/* "owner/name" from that or an address; NULL if it is neither. */
char *github_name(const char *text);
int github_clone(const char *repo, const char *dir, Buf *why);

/* {repo, branch, main, ahead, behind, files: [{path, state, secret}]}, or NULL if the folder is not a git project. */
Json *git_state(const char *root);
int git_diff(const char *root, const char *path, Buf *out); /* path NULL: everything */
/* Commits the files (an array of paths) and pushes to a branch, made if it is new.
 * What happened, or why not, goes to out. */
int git_save(const char *root, const char *branch, const char *message, const Json *files, Flag *stop, Buf *out);
int git_update(const char *root, Buf *out); /* gets what is new on GitHub */

int github_issues(const char *root, int number, Flag *stop, Buf *out); /* 0: the list */
#endif
