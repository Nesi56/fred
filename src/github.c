/* Works on the user's GitHub projects, through git and curl. */
#include "github.h"
#include "web.h"
#include <ctype.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LONG (30 * 60000) /* a large project over a slow connection */

static char *token_file, *who_file;
static pthread_mutex_t who_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *site(void) { const char *v = getenv("FRED_GITHUB_URL"); return v && *v ? v : "https://github.com"; }
static const char *api(void) { const char *v = getenv("FRED_GITHUB_API"); return v && *v ? v : "https://api.github.com"; }

void github_init(const char *data) {
    Buf a = { 0 }, b = { 0 };
    buf_fmt(&a, "%s/github-token", data); buf_fmt(&b, "%s/github-user.json", data);
    token_file = buf_take(&a); who_file = buf_take(&b);
}
static int connected(void) { return !access(token_file, R_OK); }

/* ---- the service ---- */
static Json *call(const char *path, Flag *stop, const char **why) {
    Buf u = { 0 }, b = { 0 };
    buf_fmt(&u, "%s%s", api(), path);
    int s = web_get(u.s, connected() ? token_file : NULL, 32u << 20, stop, &b, why);
    Json *j = s == 200 && b.s ? json_parse(b.s) : NULL;
    if (s && !j) {
        int limit = b.s && strcasestr(b.s, "rate limit");
        *why = s == 401 ? "GitHub no longer accepts the access token. Connect again" : limit ? "GitHub asks to wait a while before more requests"
             : s == 403 ? "the access token does not allow this" : s == 404 ? "GitHub has no such thing, or the access token does not include it" : "GitHub reported an error";
    }
    buf_free(&u); buf_free(&b);
    return j;
}
static Json *who(void) {
    pthread_mutex_lock(&who_lock);
    char *s = connected() ? file_read(who_file, 65536, NULL) : NULL;
    pthread_mutex_unlock(&who_lock);
    Json *j = s ? json_parse(s) : NULL;
    free(s);
    return j;
}
static int have_gh(void) {
    static Flag known = -1;
    if (known < 0) {
        char *argv[] = { "gh", "auth", "token", NULL };
        Buf o = { 0 };
        known = !run_capture(argv, NULL, 0, 5000, 4096, NULL, &o);
        if (o.s) memset(o.s, 0, o.n);
        buf_free(&o);
    }
    return known;
}
Json *github_state(void) {
    Json *o = json_obj(), *w = who();
    json_set(o, "connected", json_parse(w ? "true" : "false"));
    json_set_str(o, "login", json_str(w, "login", ""));
    json_set(o, "gh", json_parse(!w && have_gh() ? "true" : "false"));
    json_free(w);
    return o;
}
int github_connect(const char *token, const char **why) {
    size_t n = strlen(token);
    *why = "That does not look like a GitHub access token.";
    if (n < 20 || n > 255 || strspn(token, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != n) return 0;
    Buf f = { 0 }, b = { 0 }, line = { 0 }, u = { 0 };
    int ok = 0;
    buf_fmt(&f, "%s.new-XXXXXX", token_file);
    buf_fmt(&line, "Authorization: Bearer %s\n", token);
    int fd = mkstemp(f.s); /* only the user can read it */
    if (fd < 0 || write(fd, line.s, line.n) != (ssize_t)line.n) *why = "The access token could not be saved.";
    else {
        const char *w = "";
        buf_fmt(&u, "%s/user", api());
        int s = web_get(u.s, f.s, 1u << 20, NULL, &b, &w);
        Json *j = s == 200 ? json_parse(b.s) : NULL;
        if (*json_str(j, "login", "")) {
            Json *k = json_obj();
            Buf o = { 0 };
            json_set_str(k, "login", json_str(j, "login", "")); json_set_str(k, "name", json_str(j, "name", "")); json_set_num(k, "id", json_num(j, "id", 0));
            json_write(&o, k);
            pthread_mutex_lock(&who_lock);
            ok = file_write(who_file, o.s, o.n) && !rename(f.s, token_file);
            pthread_mutex_unlock(&who_lock);
            if (!ok) *why = "The access token could not be saved.";
            json_free(k); buf_free(&o);
        } else *why = s == 401 ? "GitHub does not accept that access token." : s ? "GitHub did not say whose access token that is." : "GitHub cannot be reached. Is this computer connected to the internet?";
        json_free(j);
    }
    if (fd >= 0) { close(fd); if (!ok) unlink(f.s); }
    memset(line.s, 0, line.n);
    buf_free(&f); buf_free(&b); buf_free(&line); buf_free(&u);
    return ok;
}
int github_borrow(const char **why) {
    char *argv[] = { "gh", "auth", "token", NULL };
    Buf o = { 0 };
    int ok = 0;
    if (run_capture(argv, NULL, 0, 5000, 4096, NULL, &o) || !o.n) *why = "The gh program is not signed in.";
    else { o.s[strcspn(o.s, "\r\n")] = 0; ok = github_connect(o.s, why); memset(o.s, 0, o.n); }
    buf_free(&o);
    return ok;
}
void github_forget(void) { pthread_mutex_lock(&who_lock); unlink(token_file); unlink(who_file); pthread_mutex_unlock(&who_lock); }

Json *github_repos(const char **why) {
    Json *all = json_arr(), **tail = &all->child;
    for (int page = 1; page <= 10; page++) {
        char path[96];
        snprintf(path, sizeof path, "/user/repos?per_page=100&sort=pushed&page=%d", page);
        Json *j = call(path, NULL, why);
        if (!j || j->type != J_ARR) { json_free(j); if (page == 1) { json_free(all); return NULL; } break; }
        int n = 0;
        for (const Json *r = j->child; r; r = r->next, n++) {
            Json *o = json_obj();
            json_set_str(o, "repo", json_str(r, "full_name", ""));
            json_set_str(o, "about", json_str(r, "description", ""));
            json_set_str(o, "pushed", json_str(r, "pushed_at", ""));
            json_set(o, "private", json_parse(json_true(r, "private") ? "true" : "false"));
            *tail = o; tail = &o->next;
        }
        json_free(j);
        if (n < 100) break;
    }
    return all;
}

char *github_name(const char *s) {
    static const char *const P[] = { "https://github.com/", "http://github.com/", "https://www.github.com/", "github.com/", "git@github.com:", "ssh://git@github.com/" };
    const char *own = site();
    while (isspace((unsigned char)*s)) s++;
    size_t n = strlen(own);
    if (!strncmp(s, own, n) && s[n] == '/') s += n + 1;
    else for (size_t i = 0; i < sizeof P / sizeof *P; i++) if (!strncasecmp(s, P[i], strlen(P[i]))) { s += strlen(P[i]); break; }
    static const char OK[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.";
    size_t a = strspn(s, OK), b = s[a] == '/' ? strspn(s + a + 1, OK) : 0;
    const char *name = s + a + 1, *rest = b ? name + b : "";
    if (b > 4 && !strncmp(name + b - 4, ".git", 4)) b -= 4;
    if (!a || a > 60 || !b || b > 100 || *s == '-' || *s == '.' || *name == '-' || (b == 1 && *name == '.') || (b == 2 && !strncmp(name, "..", 2)) || (*rest && !strchr("/ \t\r\n#?", *rest))) return NULL;
    Buf r = { 0 };
    buf_add(&r, s, a); buf_str(&r, "/"); buf_add(&r, name, b);
    return buf_take(&r);
}

/* ---- git ---- */
/* Runs git with settings that a project cannot use to start programs, and
 * lets it take the token, for GitHub only, from the file. */
static int git(const char *dir, int both, int ms, size_t max, Flag *stop, Buf *out, const char *const *args) {
    Buf key = { 0 }, helper = { 0 };
    buf_fmt(&key, "credential.%s.helper=", site());
    if (connected()) {
        buf_str(&helper, key.s);
        buf_str(&helper, "!f() { test \"$1\" = get || exit 0; echo username=x-access-token; sed -n 's/^Authorization: Bearer /password=/p' '");
        for (const char *p = token_file; *p; p++) if (*p == '\'') buf_str(&helper, "'\\''"); else buf_add(&helper, p, 1);
        buf_str(&helper, "'; }; f");
    }
    char *argv[80] = { "env", "-u", "GIT_ASKPASS", "-u", "SSH_ASKPASS", "GIT_TERMINAL_PROMPT=0", "LC_ALL=C", "git", "-c", "core.hooksPath=/dev/null", "-c", "core.fsmonitor=false", "-c", "protocol.ext.allow=never", "-c", "core.quotePath=false", "-c", "advice.diverging=false" };
    int n = 18;
    if (helper.n) { argv[n++] = "-c"; argv[n++] = key.s; argv[n++] = "-c"; argv[n++] = helper.s; } /* the empty one switches others off */
    while (*args && n < 79) argv[n++] = (char *)*args++;
    argv[n] = NULL;
    int rc = run_capture(argv, dir, both, ms, max, stop, out);
    buf_free(&key); buf_free(&helper);
    return rc;
}
#define GIT(dir, both, ms, out, ...) git(dir, both, ms, 4u << 20, NULL, out, (const char *const[]){ __VA_ARGS__, NULL })
static char *one(const char *root, const char *a, const char *b, const char *c, const char *d) { /* one line of output, "" if it failed */
    Buf o = { 0 };
    const char *const args[] = { a, b, c, d, NULL };
    if (git(root, 0, 20000, 65536, NULL, &o, args)) { buf_free(&o); return xstrdup(""); }
    char *s = buf_take(&o);
    s[strcspn(s, "\r\n")] = 0;
    return s;
}
static int is_git(const char *root) {
    Buf g = { 0 };
    struct stat st;
    buf_fmt(&g, "%s/.git", root);
    int ok = !lstat(g.s, &st) && S_ISDIR(st.st_mode);
    buf_free(&g);
    return ok;
}
/* git's own explanation: its last line that says something. */
static void reason(const Buf *o, Buf *out) {
    const char *best = NULL;
    size_t n = 0;
    for (const char *p = o->s ? o->s : ""; *p;) {
        size_t k = strcspn(p, "\n");
        if (!strncmp(p, "fatal: ", 7) || !strncmp(p, "error: ", 7)) { best = p + 7; n = k - 7; }
        else if (!best && k) { best = p; n = k; }
        p += k; if (*p) p++;
    }
    if (best) buf_add(out, best, n); else buf_str(out, "git gave no reason");
}
static void explain(int rc, const Buf *o, Buf *out) {
    const char *s = o->s ? o->s : "";
    if (rc == 127) buf_str(out, "git is not installed.");
    else if (rc == -2) buf_str(out, "It took too long.");
    else if (rc == -3) buf_str(out, "Stopped by the user.");
    else if (strstr(s, "Could not resolve host") || strstr(s, "Failed to connect")) buf_str(out, "GitHub cannot be reached. Is this computer connected to the internet?");
    else if (strstr(s, "could not read Username") || strstr(s, "Authentication failed")) buf_str(out, connected() ? "GitHub did not accept the access token." : "Connect GitHub first. The project may be private.");
    else if (strstr(s, "Repository not found") || strstr(s, "' not found") || strstr(s, "returned error: 404")) buf_str(out, "GitHub has no such project, or the access token does not include it.");
    else if (strstr(s, "returned error: 403") || strstr(s, "Permission to")) buf_str(out, "The access token does not allow changes to this project.");
    else if (strstr(s, "[rejected]") || strstr(s, "non-fast-forward") || strstr(s, "fetch first")) buf_str(out, "GitHub has newer changes on that branch. Get them first, then save again.");
    else reason(o, out);
}
/* Whose changes these are: as git is set up here, else the GitHub account. */
static void identity(const char *root, const Json *w, Buf *name, Buf *mail) {
    char *n = one(root, "config", "--get", "user.name", NULL), *m = one(root, "config", "--get", "user.email", NULL);
    const char *login = json_str(w, "login", "");
    if (*n && *m) { buf_fmt(name, "user.name=%s", n); buf_fmt(mail, "user.email=%s", m); }
    else if (*login) {
        buf_fmt(name, "user.name=%s", *json_str(w, "name", "") ? json_str(w, "name", "") : login);
        buf_fmt(mail, "user.email=%.0f+%s@users.noreply.github.com", json_num(w, "id", 0), login);
    } else {
        free(n); free(m);
        n = one(root, "log", "-1", "--format=%cn", NULL); m = one(root, "log", "-1", "--format=%ce", NULL);
        buf_fmt(name, "user.name=%s", n); buf_fmt(mail, "user.email=%s", m);
    }
    free(n); free(m);
}
int github_clone(const char *repo, const char *dir, Buf *why) {
    Buf u = { 0 }, o = { 0 };
    buf_fmt(&u, "%s/%s.git", site(), repo);
    int rc = GIT(NULL, 1, LONG, &o, "clone", "-q", "--", u.s, dir);
    if (rc) explain(rc, &o, why);
    buf_free(&u); buf_free(&o);
    return !rc;
}

static int secret(const char *path) { /* names that often hold passwords */
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    size_t n = strlen(b);
    static const char *const END[] = { ".pem", ".key", ".p12", ".pfx", ".kdbx", ".keystore", ".jks" };
    for (size_t i = 0; i < sizeof END / sizeof *END; i++) if (n > strlen(END[i]) && !strcasecmp(b + n - strlen(END[i]), END[i])) return 1;
    if (!strncmp(b, ".env", 4)) return !(strstr(b, "example") || strstr(b, "sample") || strstr(b, "template"));
    return !strncmp(b, "id_rsa", 6) || !strncmp(b, "id_ed25519", 10) || !strncmp(b, "id_ecdsa", 8) || !strcmp(b, ".netrc") || !strcmp(b, ".npmrc") || !strcmp(b, ".pypirc") || !strcasecmp(b, "credentials.json") || !strcasecmp(b, "secrets.json");
}
Json *git_state(const char *root) {
    if (!is_git(root)) return NULL;
    Json *o = json_obj(), *files = json_arr(), **tail = &files->child;
    char *origin = one(root, "config", "--get", "remote.origin.url", NULL), *repo = github_name(origin), *branch = one(root, "symbolic-ref", "-q", "--short", "HEAD"), *main = one(root, "symbolic-ref", "-q", "--short", "refs/remotes/origin/HEAD"),
         *count = one(root, "rev-list", "--left-right", "--count", "@{upstream}...HEAD");
    int behind = 0, ahead = 0;
    if (!*branch) { free(branch); branch = one(root, "symbolic-ref", "-q", "--short", "HEAD"); }
    sscanf(count, "%d %d", &behind, &ahead);
    json_set_str(o, "repo", repo ? repo : "");
    json_set_str(o, "branch", branch);
    json_set_str(o, "main", !strncmp(main, "origin/", 7) ? main + 7 : main);
    json_set_num(o, "behind", behind); json_set_num(o, "ahead", ahead);
    Buf s = { 0 };
    if (!GIT(root, 0, 60000, &s, "status", "--porcelain=v1", "-z", "--untracked-files=all", "--no-renames", "--ignore-submodules")) {
        int n = 0;
        for (size_t at = 0; at + 3 < s.n && n < 2000; n++) {
            const char *e = s.s + at, x = e[0], y = e[1];
            Json *f = json_obj();
            json_set_str(f, "path", e + 3);
            json_set_str(f, "state", x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D') ? "conflict" : x == '?' || x == 'A' ? "new" : x == 'D' || y == 'D' ? "deleted" : "changed");
            if (secret(e + 3)) json_set(f, "secret", json_parse("true"));
            *tail = f; tail = &f->next;
            at += strlen(e) + 1;
        }
    }
    json_set(o, "files", files);
    buf_free(&s); free(origin); free(repo); free(branch); free(main); free(count);
    return o;
}
int git_diff(const char *root, const char *path, Buf *out) {
    if (!is_git(root)) return 0;
    const char *none = path ? path : ".";
    GIT(root, 0, 60000, out, "--literal-pathspecs", "diff", "--no-ext-diff", "--no-textconv", "--no-renames", "HEAD", "--", none);
    /* Files git does not know yet are not in that. */
    Buf l = { 0 };
    GIT(root, 0, 60000, &l, "--literal-pathspecs", "ls-files", "-z", "--others", "--exclude-standard", "--", none);
    for (size_t at = 0; at < l.n && out->n < (2u << 20); at += strlen(l.s + at) + 1)
        GIT(root, 0, 20000, out, "diff", "--no-ext-diff", "--no-textconv", "--no-index", "--", "/dev/null", l.s + at);
    buf_free(&l);
    if (!out->n) buf_add(out, "", 0);
    return 1;
}
int git_save(const char *root, const char *branch, const char *message, const Json *files, Flag *stop, Buf *out) {
    Json *st = git_state(root), *w = who();
    Buf o = { 0 }, name = { 0 }, mail = { 0 }, to = { 0 };
    int ok = 0, rc, n = 0, made = 0;
    const char *now = json_str(st, "branch", ""), *repo = json_str(st, "repo", "");
    char *before = one(root, "rev-parse", "-q", "--verify", "HEAD");
    if (!branch || !*branch) branch = now;
    while (isspace((unsigned char)*message)) message++;
    if (!st) { buf_str(out, "This project is not from GitHub."); goto end; }
    if (!*repo) { buf_str(out, "This project has no place on GitHub."); goto end; }
    if (!w) { buf_str(out, "Connect GitHub first."); goto end; }
    if (!*message) { buf_str(out, "Describe the changes first."); goto end; }
    if (*branch == '-' || GIT(root, 0, 10000, &o, "check-ref-format", "--branch", branch)) { buf_str(out, "That is not a possible name for a branch."); goto end; }
    if (strcmp(branch, now)) {
        Buf ref = { 0 };
        buf_fmt(&ref, "refs/heads/%s", branch);
        int there = !GIT(root, 0, 10000, &o, "show-ref", "--verify", "-q", ref.s);
        buf_free(&ref); o.n = 0;
        rc = there ? GIT(root, 1, 60000, &o, "switch", "-q", branch) : GIT(root, 1, 60000, &o, "switch", "-q", "--no-track", "-c", branch);
        if (rc) { buf_str(out, "Could not change to that branch: "); explain(rc, &o, out); goto end; }
        made = !there;
    }
    for (const Json *f = files ? files->child : NULL; f; f = f->next) n += f->type == J_STR;
    if (n) {
        /* The paths go through a file, because there may be many. */
        Buf list = { 0 }, all = { 0 };
        for (const Json *f = files->child; f; f = f->next) if (f->type == J_STR) buf_add(&all, f->str, strlen(f->str) + 1);
        buf_fmt(&list, "%s/.git/fred-paths", root);
        int put = file_write(list.s, all.s, all.n);
        buf_fmt(&to, "--pathspec-from-file=%s", list.s);
        o.n = 0;
        rc = put ? GIT(root, 1, 120000, &o, "--literal-pathspecs", "add", "-A", to.s, "--pathspec-file-nul") : -1;
        identity(root, w, &name, &mail);
        if (!rc) { o.n = 0; rc = GIT(root, 1, 120000, &o, "-c", name.s, "-c", mail.s, "--literal-pathspecs", "commit", "-q", "--no-verify", "-m", message, "--only", to.s, "--pathspec-file-nul"); }
        unlink(list.s);
        buf_free(&list); buf_free(&all); buf_free(&to);
        if (rc && !(o.s && (strstr(o.s, "nothing to commit") || strstr(o.s, "no changes added")))) { buf_str(out, "Could not save the changes: "); explain(rc, &o, out); goto end; }
    }
    char *after = one(root, "rev-parse", "-q", "--verify", "HEAD");
    int same = !strcmp(before, after);
    free(after);
    if (same && !made && json_num(st, "ahead", 0) < 1) { buf_str(out, "There is nothing new to save."); goto end; }
    o.n = 0;
    buf_fmt(&to, "HEAD:refs/heads/%s", branch);
    const char *const push[] = { "push", "-q", "-u", "origin", to.s, NULL };
    rc = git(root, 1, LONG, 1u << 20, stop, &o, push);
    if (rc) { buf_str(out, same ? "" : "The changes are committed here, but not on GitHub yet. "); explain(rc, &o, out); goto end; }
    const char *main = json_str(st, "main", "");
    buf_fmt(out, "Saved to %s, branch %s.", repo, branch);
    if (*main && strcmp(main, branch)) buf_fmt(out, " Open a pull request: %s/%s/compare/%s?expand=1", site(), repo, branch);
    ok = 1;
end:
    free(before); json_free(st); json_free(w); buf_free(&o); buf_free(&name); buf_free(&mail); buf_free(&to);
    return ok;
}
int git_update(const char *root, Buf *out) {
    Buf o = { 0 }, name = { 0 }, mail = { 0 };
    int ok = 0, rc;
    if (!is_git(root)) { buf_str(out, "This project is not from GitHub."); return 0; }
    char *was = one(root, "rev-parse", "-q", "--verify", "HEAD"), *up = NULL, *count = NULL;
    rc = GIT(root, 1, LONG, &o, "fetch", "-q", "--prune", "origin");
    if (rc) { explain(rc, &o, out); goto end; }
    up = one(root, "rev-parse", "-q", "--verify", "@{upstream}");
    if (!*up) { buf_str(out, "This branch is not on GitHub yet, so there is nothing to get."); ok = 1; goto end; }
    count = one(root, "rev-list", "--left-right", "--count", "@{upstream}...HEAD");
    int behind = 0, ahead = 0;
    sscanf(count, "%d %d", &behind, &ahead);
    if (!behind) { buf_str(out, "You have the newest version."); ok = 1; goto end; }
    o.n = 0;
    if (!ahead) rc = GIT(root, 1, 120000, &o, "merge", "-q", "--ff-only", "@{upstream}");
    else {
        Json *w = who();
        identity(root, w, &name, &mail);
        json_free(w);
        rc = GIT(root, 1, 120000, &o, "-c", name.s, "-c", mail.s, "rebase", "-q", "@{upstream}");
    }
    if (rc) {
        Buf t = { 0 };
        if (ahead) GIT(root, 1, 60000, &t, "rebase", "--abort");
        buf_free(&t);
        buf_str(out, o.s && (strstr(o.s, "would be overwritten") || strstr(o.s, "unstaged changes") || strstr(o.s, "uncommitted changes")) ? "Some files you changed here also changed on GitHub, so nothing was done. Save your changes to a new branch first."
                   : "Your changes and those on GitHub touch the same lines, so nothing was done. Save yours to a new branch, then combine them on GitHub.");
        goto end;
    }
    buf_fmt(out, "Got %d new change%s from GitHub.", behind, behind == 1 ? "" : "s");
    ok = 1;
end:
    free(was); free(up); free(count); buf_free(&o); buf_free(&name); buf_free(&mail);
    return ok;
}

/* ---- issues and pull requests ---- */
static void entry(const Json *i, Buf *out) {
    const char *day = json_str(i, "created_at", "");
    buf_fmt(out, "#%d %s: %s (%s, by %s, %.10s)\n", (int)json_num(i, "number", 0), json_get(i, "pull_request") ? "Pull request" : "Issue", json_str(i, "title", ""), json_str(i, "state", ""), json_str(json_get(i, "user"), "login", "?"), day);
}
static void words(Buf *out, const char *s, size_t max) { size_t n = utf8_cut(s, max); buf_add(out, s, n); buf_str(out, s[n] ? "\n[cut]\n" : "\n"); }
int github_issues(const char *root, int number, Flag *stop, Buf *out) {
    Json *st = git_state(root);
    const char *repo = json_str(st, "repo", ""), *why = "";
    Buf p = { 0 };
    Json *j = NULL;
    if (!*repo) { buf_str(out, "Error: this project is not from GitHub."); json_free(st); return 0; }
    if (number > 0) buf_fmt(&p, "/repos/%s/issues/%d", repo, number); else buf_fmt(&p, "/repos/%s/issues?state=open&per_page=30", repo);
    j = call(p.s, stop, &why);
    if (!j) buf_fmt(out, "Error: %s.", why);
    else if (number > 0) {
        entry(j, out); buf_str(out, "\n"); words(out, json_str(j, "body", ""), 3500);
        if (json_num(j, "comments", 0) > 0) {
            p.n = 0; buf_fmt(&p, "/repos/%s/issues/%d/comments?per_page=30", repo, number);
            Json *c = call(p.s, stop, &why);
            for (const Json *m = c && c->type == J_ARR ? c->child : NULL; m && out->n < 6500; m = m->next) { buf_fmt(out, "\nComment by %s:\n", json_str(json_get(m, "user"), "login", "?")); words(out, json_str(m, "body", ""), 1200); }
            json_free(c);
        }
    } else {
        for (const Json *i = j->type == J_ARR ? j->child : NULL; i; i = i->next) entry(i, out);
        if (!out->n) buf_str(out, "There are no open issues or pull requests.");
    }
    int ok = j != NULL;
    json_free(j); json_free(st); buf_free(&p);
    return ok;
}
