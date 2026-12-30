/* The architecture of a project: its experts, what its folders are for, and
 * what in it is broken. */
#include "experts.h"
#include "files.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CONTRACT "CONTEXT.md"
#define EACH 14000    /* characters of one input that are handed over */
#define ALL 30000     /* and of all of them: about 8,000 tokens */
#define MANY 8000     /* tokens an expert should have to read at most */
#define DIFF "changes.diff" /* expert_diff */
#define LATE 60       /* seconds; files that were copied together are not late */
#define PROBLEMS 40
#define SCAN (16u << 20) /* text searched for broken links */

extern const char set_software_start[], set_writing_start[], set_security_start[];
static const struct { const char *name, *text; } SETS[] = { { "software", set_software_start }, { "writing", set_writing_start }, { "security", set_security_start } };

static double tokens(double bytes) { return bytes / 3.6; } /* a fair guess for text and code */

/* ---- paths ---- */
/* dir/rel without . and .. in it; NULL if it leaves the project. */
static char *join(const char *dir, const char *rel) {
    if (*rel == '/') return NULL;
    Buf b = { 0 };
    buf_fmt(&b, "%s/%s", dir, rel);
    char *out = xmalloc(b.n + 1);
    size_t n = 0;
    for (const char *p = b.s; *p;) {
        size_t k = strcspn(p, "/");
        if (k == 2 && p[0] == '.' && p[1] == '.') {
            if (!n) { free(out); buf_free(&b); return NULL; }
            while (n && out[n - 1] != '/') n--;
            if (n) n--;
        } else if (k && !(k == 1 && *p == '.')) { if (n) out[n++] = '/'; memcpy(out + n, p, k); n += k; }
        p += k;
        if (*p) p++;
    }
    out[n] = 0;
    buf_free(&b);
    return out;
}
static char *folder_of(const char *path) { const char *s = strrchr(path, '/'); return s ? xstrndup(path, (size_t)(s - path)) : xstrdup(""); }
static const char *name_of(const char *path) { const char *s = strrchr(path, '/'); return s ? s + 1 : path; }
static int inside(const char *path, const char *dir) { size_t n = strlen(dir); return !strncmp(path, dir, n) && path[n] == '/'; }
static int there(const char *root, const char *rel, struct stat *st) {
    char *full = project_path(root, *rel ? rel : ".", 0);
    int ok = full && !stat(full, st);
    free(full);
    return ok;
}
/* A path in a contract: beside the contract or, failing that, in the project. */
static char *locate(const char *root, const char *dir, const char *path, struct stat *st, int *found) {
    char *a = join(dir, path), *b = join("", path);
    *found = a && there(root, a, st);
    if (!*found && b && there(root, b, st)) *found = 1; else { free(b); b = NULL; }
    if (b || !a) { free(a); return b; }
    if (!*found && path[0] != '.') { /* in neither place: where its folder is */
        char *f = folder_of(a);
        int beside = there(root, f, st);
        free(f);
        if (!beside) { free(a); return join("", path); }
    }
    return a;
}
char *expert_path(const char *root, const Json *e, const char *path) {
    const char *dir = json_str(e, "path", "");
    struct stat st;
    if (*path == '/') return xstrdup(path);
    while (!strncmp(path, "./", 2)) path += 2;
    if (!strncmp(path, "../", 3) || (!strncmp(path, "output/", 7) && !there(root, "output", &st))) return join(dir, path);
    for (const Json *w = json_get(e, "writes")->child; w; w = w->next) if (!strcmp(w->str, path) && !there(root, path, &st)) {
        Buf b = { 0 };
        buf_fmt(&b, "%s/output/%s", dir, path);
        return buf_take(&b);
    }
    return join("", path);
}
int expert_owns(const char *root, const Json *e, const char *path) {
    Buf out = { 0 };
    buf_fmt(&out, "%s/output", json_str(e, "path", ""));
    int own = inside(path, out.s);
    for (char *p = out.s; own && p; ) { /* a link could lead to somewhere else */
        struct stat st;
        char *next = strchr(p + 1, '/');
        if (next) *next = 0;
        char *full = project_path(root, out.s, 0);
        if (full && !lstat(full, &st) && S_ISLNK(st.st_mode)) own = 0;
        free(full);
        if (next) *next = '/';
        p = next;
    }
    buf_free(&out);
    return own;
}

/* ---- Markdown ---- */
/* The words of a line, without its marks. */
static char *plain(const char *s, size_t n) {
    Buf b = { 0 };
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '*' || s[i] == '`' || s[i] == '\r') continue;
        if (s[i] == '[') { const char *e = memmem(s + i, n - i, "](", 2); if (e) continue; }
        if (s[i] == ']' && i + 1 < n && s[i + 1] == '(') { const char *e = memchr(s + i, ')', n - i); if (e) { i = (size_t)(e - s); continue; } }
        if (b.n || !isspace((unsigned char)s[i])) buf_add(&b, s + i, 1);
    }
    while (b.n && isspace((unsigned char)b.s[b.n - 1])) b.s[--b.n] = 0;
    return buf_take(&b);
}
static int path_like(const char *t) {
    const char *dot = strrchr(t, '.');
    if (!*t || *t == '#' || t[strcspn(t, "\t{}<>*?|\"")] || strstr(t, "://") || !strncmp(t, "mailto:", 7)) return 0;
    size_t n = dot && dot > t ? strlen(dot + 1) : 0;
    return strchr(t, '/') || (n && n <= 5 && strspn(dot + 1, "0123456789") < n && strspn(dot + 1, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == n);
}
static char *link_target(const char *s, size_t n) { /* undoes %20 and the like, and leaves out a title */
    while (n && *s == ' ') { s++; n--; }
    if (n && *s == '<') { s++; const char *e = memchr(s, '>', --n); if (e) n = (size_t)(e - s); } else n = strcspn(s, " \t") < n ? strcspn(s, " \t") : n;
    char *o = xmalloc(n + 1), hex[3] = { 0 };
    size_t k = 0;
    for (size_t i = 0; i < n; i++) if (s[i] == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) { hex[0] = s[i + 1]; hex[1] = s[i + 2]; o[k++] = (char)strtol(hex, NULL, 16); i += 2; } else o[k++] = s[i];
    o[k] = 0;
    return o;
}
/* The next path in a line, in backticks or as a link; NULL at its end. */
static char *next_path(const char **p) {
    for (const char *s = *p; *s; s++) {
        int link = *s == ']' && s[1] == '(';
        const char *from = s + 1 + link, *e = *s == '`' ? strchr(from, '`') : link ? strchr(from, ')') : NULL;
        if (!e) continue;
        char *t = link ? link_target(from, (size_t)(e - from)) : xstrndup(from, (size_t)(e - from));
        s = e;
        if (path_like(t)) { *p = e + 1; return t; }
        free(t);
    }
    *p += strlen(*p);
    return NULL;
}
/* Goes through a text line by line, leaving out blocks of code. */
typedef struct { const char *at; char *line; int fence; } Lines;
static const char *next_line(Lines *l) { /* without the space before it; NULL at the end */
    for (;;) {
        free(l->line); l->line = NULL;
        if (!*l->at) return NULL;
        size_t n = strcspn(l->at, "\n");
        l->line = xstrndup(l->at, n && l->at[n - 1] == '\r' ? n - 1 : n);
        l->at += n + (l->at[n] == '\n');
        const char *s = l->line + strspn(l->line, " \t");
        if (!strncmp(s, "```", 3) || !strncmp(s, "~~~", 3)) l->fence = !l->fence;
        else if (!l->fence) return s;
    }
}
static int is_item(const char *s) { return (*s && strchr("-*+", *s) && s[1] == ' ') || *s == '|' || (isdigit((unsigned char)*s) && s[strspn(s, "0123456789")] && strchr(".)", s[strspn(s, "0123456789")])); }
static const char *body(const char *text) { /* after the lines between --- at the top */
    const char *e = !strncmp(text, "---\n", 4) || !strncmp(text, "---\r", 4) ? strstr(text + 3, "\n---") : NULL;
    return e ? e + 4 + strcspn(e + 4, "\n") : text;
}
/* What a text says it is about: the first sentence of its first paragraph. */
static char *about(const char *text) {
    Lines l = { .at = body(text) };
    Buf b = { 0 };
    for (const char *s; b.n < 400 && (s = next_line(&l));) {
        if (!*s || strchr("#<|>=@", *s) || is_item(s) || !strncmp(s, "---", 3) || !strncmp(s, "![", 2) || !strncmp(s, "[!", 2)) {
            if (b.n && b.s[b.n - 1] == ':') b.s[b.n = 0] = 0; /* only leads up to a list */
            if (b.n) break;
            continue;
        }
        char *w = plain(s, strlen(s));
        if (*w) buf_fmt(&b, "%s%s", b.n ? " " : "", w);
        free(w);
    }
    free(l.line);
    char *t = buf_take(&b);
    for (char *p = t; (p = strpbrk(p, ".!?")); p++) if (p - t > 15 && isspace((unsigned char)p[1]) && !isdigit((unsigned char)p[-1])) { p[1] = 0; break; }
    size_t n = utf8_cut(t, 180);
    if (t[n]) { while (n && t[n] != ' ') n--; t[n] = 0; char *c = xmalloc(n + 4); sprintf(c, "%s…", t); free(t); t = c; }
    return t;
}

/* ---- contracts ---- */
enum { OTHER, READS, DOES, WRITES, CHECKS };
static int section_of(const char *h) {
    static const struct { const char *word; int is; } S[] = { { "input", READS }, { "process", DOES }, { "step", DOES }, { "output", WRITES }, { "check", CHECKS }, { "verify", CHECKS } };
    while (*h && !isalpha((unsigned char)*h)) h++;
    for (size_t i = 0; i < sizeof S / sizeof *S; i++) if (!strncasecmp(h, S[i].word, strlen(S[i].word))) return S[i].is;
    return OTHER;
}
static int document(const char *p) { const char *d = strrchr(p, '.'); return d && (!strcasecmp(d, ".pdf") || !strcasecmp(d, ".docx") || !strcasecmp(d, ".pptx") || !strcasecmp(d, ".odt")); }

/* Files directly or further down in a folder that count: not check.md, not hidden ones. */
static int counts(const char *path, const char *dir) { return inside(path, dir) && *name_of(path) != '.' && strcmp(name_of(path), "check.md"); }
static double weigh(const char *root, const char *path, double size) { /* tokens in a file */
    if (picture_name(path)) return 760;
    if (!document(path)) return tokens(size);
    char *full = project_path(root, path, 0), *t = full ? file_text(full, NULL) : NULL;
    double w = t ? tokens((double)strlen(t)) : 0;
    free(full); free(t);
    return w;
}

/* Who checks: a person if the text begins with one, a command if it names one, else Fred. */
static int names_person(const char *s, size_t n) {
    static const char *const WHO[] = { "person", "you ", "human", "someone", "somebody", "owner", "reader", "editor", "reviewer" };
    char *t = xstrndup(s, utf8_cut(s, n));
    int hit = 0;
    for (size_t i = 0; i < sizeof WHO / sizeof *WHO; i++) hit |= strcasestr(t, WHO[i]) != NULL;
    free(t);
    return hit;
}
static void checker(const char *root, const char *dir, Json *e, const char *check) {
    static const char RUN[] = " python python3 node npm npx pnpm yarn bun deno pytest make cmake ctest sh bash cargo go ruby perl php mvn gradle dotnet swift zig just tox ";
    static const struct { const char *end, *with; } SCRIPT[] = { { ".py", "python3" }, { ".sh", "sh" }, { ".js", "node" }, { ".mjs", "node" } };
    char *words = plain(check, strlen(check));
    int fred = !strncasecmp(words, "fred ", 5), person = !*words || (!fred && names_person(words, 24));
    Buf cmd = { 0 };
    for (const char *s = check, *t; !person && !cmd.n && (s = strchr(s, '`')) && (t = strchr(s + 1, '`')); s = t + 1) {
        char *c = xstrndup(s + 1, (size_t)(t - s - 1)), word[24];
        const char *dot = strrchr(c, '.');
        size_t n = strcspn(c, " ");
        snprintf(word, sizeof word, " %.*s ", (int)(n > 20 ? 20 : n), c);
        if (!strncmp(c, "python ", 7)) buf_fmt(&cmd, "python3%s", c + 6); /* many systems have no plain python any more */
        else if (*c && (strstr(RUN, word) || !strncmp(c, "./", 2))) buf_str(&cmd, c);
        else if (dot && !strchr(c, ' ')) for (size_t i = 0; i < sizeof SCRIPT / sizeof *SCRIPT; i++) if (!strcmp(dot, SCRIPT[i].end)) {
            struct stat st;
            int found;
            char *where = locate(root, dir, c, &st, &found);
            buf_fmt(&cmd, "%s %s", SCRIPT[i].with, found ? where : c);
            free(where);
        }
        free(c);
    }
    json_set_str(e, "check", words);
    json_set_str(e, "by", cmd.n ? "command" : person || (!fred && names_person(words, 60)) ? "person" : "fred");
    if (cmd.n) json_set_str(e, "command", cmd.s);
    free(words); buf_free(&cmd);
}

static Json *expert_from(const char *root, const char *dir, const FileInfo *f, int n) {
    Buf p = { 0 }, check = { 0 };
    buf_fmt(&p, "%s/" CONTRACT, dir);
    char *full = project_path(root, p.s, 0), *text = full ? file_text(full, NULL) : NULL, *title = NULL, *job = NULL;
    buf_free(&p); free(full);
    if (!text) return NULL;
    Json *e = json_obj(), *reads = json_arr(), *writes = json_arr(), *needs = json_arr(), *late = json_arr(), *made = json_arr();
    double load = tokens((double)strlen(text));
    long long newest = 0, *when = NULL;
    int at = OTHER, seen = 0, nreads = 0, checked = -1;
    Lines l = { .at = body(text) };
    for (const char *s; (s = next_line(&l));) {
        size_t level = strspn(s, "#"), stars = strspn(s, "*");
        if (level == 1 && !title) title = plain(s + 1, strlen(s + 1));
        else if (level) { at = section_of(s + level); seen |= 1 << at; }
        else if (!strncasecmp(s + stars, "one job:", 8) && !job) job = plain(s + stars + 8, strlen(s + stars + 8));
        else if (at == READS && is_item(s) && !strcasestr(s, "not load")) {
            const char *kind = strcasestr(s, "optional") || strcasestr(s, "example") ? "optional" : strcasestr(s, "reference") || strcasestr(s, "every run") ? "reference" : "working";
            for (char *t; (t = next_path(&s)); free(t)) {
                struct stat st;
                int found;
                char *where = locate(root, dir, t, &st, &found);
                if (!where) continue;
                Json *r = json_obj();
                if (!found && strchr(t, ' ')) { free(where); continue; } /* words with a stroke or a dot, not a path */
                long long changed = found ? st.st_mtime : 0;
                double w = 0;
                if (found && S_ISDIR(st.st_mode)) {
                    int some = 0;
                    changed = 0;
                    for (int i = 0; i < n; i++) if (counts(f[i].path, where)) { some = 1; w += weigh(root, f[i].path, (double)f[i].size); if (f[i].changed > changed) changed = f[i].changed; }
                    if (!some && !strcmp(kind, "working")) found = 0; /* nothing in there yet */
                } else if (found) w = weigh(root, where, (double)st.st_size);
                json_set_str(r, "path", where); json_set_str(r, "kind", kind);
                json_set(r, "found", json_parse(found ? "true" : "false")); json_set_num(r, "tokens", w);
                if (!found && strcmp(kind, "optional")) json_push(needs, json_new_str(where));
                load += w;
                when = xrealloc(when, sizeof *when * (size_t)(nreads + 1));
                when[nreads++] = found && !strcmp(kind, "working") ? changed : 0;
                json_push(reads, r);
                free(where);
            }
        } else if (at == WRITES && is_item(s)) {
            for (char *t; (t = next_path(&s)); free(t)) {
                const char *name = !strncmp(t, "output/", 7) ? t + 7 : t;
                if (*name && name[strlen(name) - 1] != '/') json_push(writes, json_new_str(name));
            }
        } else if (at == CHECKS && *s) buf_fmt(&check, "%s%s", check.n ? " " : "", s);
    }
    free(l.line);
    if (!(seen & 1 << DOES) && !(seen & 1 << WRITES)) { /* only a description of the folder */
        json_free(e); json_free(reads); json_free(writes); json_free(needs); json_free(late); json_free(made);
        buf_free(&check); free(text); free(title); free(job); free(when);
        return NULL;
    }
    if (!job || !*job) { /* the title says it too: "01_plan - decide what to change" */
        const char *d = title ? strstr(title, " - ") : NULL, *w = title ? strstr(title, " \xe2\x80\x94 ") : NULL;
        free(job);
        job = d ? xstrdup(d + 3) : w ? xstrdup(w + 5) : about(text);
    }
    json_set_str(e, "path", dir); json_set_str(e, "title", title && *title ? title : name_of(dir)); json_set_str(e, "job", job);
    checker(root, dir, e, check.s ? check.s : "");
    const char *back = check.s ? strcasestr(check.s, "back to ") : NULL;
    if (back) { /* who puts a failure right, if not the expert itself */
        Buf b = { 0 };
        char *row = folder_of(dir);
        struct stat st;
        size_t k = 0;
        for (back += 8 + strspn(back + 8, "`./"); isalnum((unsigned char)back[k]) || (back[k] && strchr("_-", back[k])); k++);
        buf_fmt(&b, "%s%s%.*s", row, *row ? "/" : "", (int)k, back);
        size_t n = b.n;
        buf_str(&b, "/" CONTRACT);
        if (k && there(root, b.s, &st)) { b.s[n] = 0; if (strcmp(b.s, dir)) json_set_str(e, "back", b.s); }
        free(row); buf_free(&b);
    }

    /* How far it is, from the files in its output folder. */
    Buf out = { 0 }, bad = { 0 };
    buf_fmt(&out, "%s/output", dir);
    for (int i = 0; i < n; i++) {
        if (!inside(f[i].path, out.s)) continue;
        if (!strcmp(f[i].path + out.n + 1, "check.md")) checked = i;
        if (!counts(f[i].path, out.s)) continue;
        Json *m = json_obj();
        json_set_str(m, "path", f[i].path); json_set_num(m, "size", (double)f[i].size); json_set_num(m, "changed", (double)f[i].changed);
        json_push(made, m);
        if (f[i].changed > newest) newest = f[i].changed;
    }
    const char *state = made->child ? "made" : "none";
    if (made->child && checked >= 0) {
        full = project_path(root, f[checked].path, 0);
        char *t = full ? file_text(full, NULL) : NULL;
        const char *w = t ? t + strspn(t, " \t\r\n*`#") : "";
        if (!strncasecmp(w, "pass", 4)) state = "pass";
        else if (!strncasecmp(w, "fail", 4)) { state = "fail"; w += 4 + strspn(w + 4, "* `:.-"); buf_add(&bad, w, strcspn(w, "\r\n")); }
        free(t); free(full);
    }
    if (newest) { int i = 0; for (Json *r = reads->child; r; r = r->next, i++) if (when[i] > newest + LATE) json_push(late, json_new_str(json_str(r, "path", ""))); }
    json_set_str(e, "state", state); json_set_str(e, "why", bad.s ? bad.s : "");
    json_set(e, "reads", reads); json_set(e, "needs", needs); json_set(e, "writes", writes); json_set(e, "made", made); json_set(e, "late", late);
    json_set_num(e, "load", load);
    json_set(e, "whole", json_parse((seen & 1 << READS) && (seen & 1 << DOES) && (seen & 1 << WRITES) && check.n ? "true" : "false"));
    buf_free(&out); buf_free(&bad); buf_free(&check);
    free(text); free(title); free(job); free(when);
    return e;
}
Json *expert_load(const char *root, const char *dir) {
    int n = 0;
    char *p = join("", dir);
    Json *e = NULL;
    if (p && *p && !strcmp(p, dir)) { /* one name for each folder */
        FileInfo *f = project_files(root, &n);
        e = expert_from(root, dir, f, n);
        files_free(f, n);
    }
    free(p);
    return e;
}
static Json *experts_in(const char *root, const FileInfo *f, int n) {
    Json *a = json_arr();
    for (int i = 0; i < n; i++) {
        if (strcmp(name_of(f[i].path), CONTRACT) || !strchr(f[i].path, '/') || files_old(f[i].path) || !strncmp(f[i].path, "_templates/", 11)) continue;
        char *dir = folder_of(f[i].path);
        Json *e = expert_from(root, dir, f, n);
        if (e) json_push(a, e);
        free(dir);
    }
    return a;
}
static int same_row(const char *a, const char *b) { /* numbered folders side by side */
    char *x = folder_of(a), *y = folder_of(b);
    int same = !strcmp(x, y) && isdigit((unsigned char)*name_of(a)) && isdigit((unsigned char)*name_of(b));
    free(x); free(y);
    return same;
}
char *expert_next(const char *root, const char *dir) {
    int n = 0;
    FileInfo *f = project_files(root, &n);
    Json *all = experts_in(root, f, n);
    char *next = NULL;
    for (const Json *e = all->child; e; e = e->next) {
        const char *p = json_str(e, "path", "");
        int k = atoi(name_of(p));
        if (!same_row(p, dir) || k <= atoi(name_of(dir)) || (next && k >= atoi(name_of(next)))) continue;
        if (strcmp(json_str(e, "state", ""), "pass") || json_get(e, "late")->child) { free(next); next = xstrdup(p); }
    }
    json_free(all); files_free(f, n);
    return next;
}

/* ---- the whole project ---- */
static void problem(Json *list, int *count, const char *path, const char *text, const char *what) { /* what goes in place of | */
    if (++*count > PROBLEMS) return;
    Json *o = json_obj();
    Buf b = { 0 };
    size_t cut = strcspn(text, "|");
    buf_fmt(&b, "%.*s%s", (int)cut, text, text[cut] ? what : "");
    if (text[cut]) buf_str(&b, text + cut + 1);
    json_set_str(o, "path", path); json_set_str(o, "text", b.s);
    json_push(list, o);
    buf_free(&b);
}
static void broken_links(const char *root, const char *path, const char *text, Json *list, int *count) {
    char *dir = folder_of(path);
    Lines l = { .at = body(text) };
    for (const char *s; (s = next_line(&l));) for (; *s; s++) {
        if (*s == '`') { /* an example, not a link */
            char tick[8];
            size_t k = strspn(s, "`");
            if (k > 7) k = 7;
            memcpy(tick, s, k); tick[k] = 0;
            const char *e = strstr(s + k, tick);
            s = e ? e + k - 1 : s + k - 1;
            continue;
        }
        const char *e = *s == ']' && s[1] == '(' ? strchr(s + 2, ')') : NULL;
        if (!e) continue;
        char *t = link_target(s + 2, (size_t)(e - s - 2));
        t[strcspn(t, "#?")] = 0;
        s = e;
        size_t scheme = strspn(t, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ+.-");
        struct stat st;
        char *to = *t && *t != '/' && !(scheme && t[scheme] == ':') && !strpbrk(t, "{}$<>") ? join(dir, t) : NULL;
        char *made = to ? strstr(to, "output/") : NULL; /* a result may be yet to come */
        if (made && (made == to || made[-1] == '/')) made[6] = 0;
        if (to && !there(root, to, &st)) problem(list, count, path, "links to |, which is not there", t); /* a path that leaves the project cannot be checked */
        free(to); free(t);
    }
    free(l.line); free(dir);
}
Json *experts_map(const char *root) {
    int n = 0, count = 0, told = 0;
    FileInfo *f = project_files(root, &n);
    Json *o = json_obj(), *all = experts_in(root, f, n), *folders = json_arr(), *bad = json_arr();
    for (const Json *e = all->child; e; e = e->next) {
        Buf c = { 0 };
        const char *p = json_str(e, "path", "");
        buf_fmt(&c, "%s/" CONTRACT, p);
        if (!json_true(e, "whole")) problem(bad, &count, c.s, "does not say all of these: Inputs, Process, Outputs, Check", "");
        for (const Json *r = json_get(e, "reads")->child; r; r = r->next) {
            const char *in = json_str(r, "path", ""), *kind = json_str(r, "kind", "");
            struct stat st;
            char *d = folder_of(in);
            if (!json_true(r, "found") && strcmp(kind, "optional") && (!strcmp(kind, "reference") || !there(root, d, &st))) problem(bad, &count, c.s, "reads |, which is not there", in);
            free(d);
        }
        if (json_num(e, "load", 0) > MANY) { char t[32]; snprintf(t, sizeof t, "%d,%03d", (int)json_num(e, "load", 0) / 1000, (int)json_num(e, "load", 0) % 1000); problem(bad, &count, c.s, "makes this expert read about | tokens. Up to 8,000 works best: split the job, or shorten what it reads", t); }
        buf_free(&c);
    }
    size_t scanned = 0; /* text looked through so far */
    for (int i = 0; i < n; i++) {
        const char *p = f[i].path, *name = name_of(p), *dot = strrchr(name, '.');
        if (!dot || strcasecmp(dot, ".md") || files_old(p) || !strncmp(p, "_templates/", 11) || f[i].size > (1 << 20) || (scanned += (size_t)f[i].size) > SCAN) continue;
        char *full = project_path(root, p, 0), *text = full ? file_text(full, NULL) : NULL;
        free(full);
        if (!text) continue;
        broken_links(root, p, text, bad, &count);
        int top = !strchr(p, '/'), entry = !strcmp(p, "AGENTS.md"), readme = !strcasecmp(name, "README.md"), context = !strcmp(name, CONTRACT);
        if (entry) {
            int lines = 0;
            for (const char *s = text; *s; s++) lines += *s == '\n';
            json_set_str(o, "entry", p);
            if (all->child && lines > 80) { char t[16]; snprintf(t, sizeof t, "%d", lines); problem(bad, &count, p, "has | lines. Every new chat in Code mode begins with it, so 60 are better", t); }
        }
        if ((top ? readme || (entry && !json_get(o, "about")) : (readme || context) && told < 300)) {
            char *w = about(text), *dir = folder_of(p);
            int known = 0;
            for (const Json *e = all->child; e; e = e->next) known |= !strcmp(json_str(e, "path", ""), dir);
            if (top && *w) json_set_str(o, "about", w);
            else if (*w && !known) { Json *x = json_obj(); json_set_str(x, "path", dir); json_set_str(x, "about", w); json_push(folders, x); told++; }
            free(w); free(dir);
        }
        free(text);
    }
    json_set(o, "experts", all); json_set(o, "folders", folders); json_set(o, "problems", bad);
    json_set_num(o, "more", count > PROBLEMS ? count - PROBLEMS : 0);
    files_free(f, n);
    return o;
}

/* ---- what an expert is told ---- */
/* A file, or the files of a folder, word for word as far as they fit. */
static void give(const char *root, const char *path, Buf *out, Json *sources, size_t *left) {
    struct stat st;
    char *full = project_path(root, path, 0), *text;
    const char *why;
    if (!full || stat(full, &st)) { free(full); return; }
    if (S_ISDIR(st.st_mode)) {
        int n = 0;
        FileInfo *f = project_files(root, &n);
        for (int i = 0; i < n; i++) if (counts(f[i].path, path)) give(root, f[i].path, out, sources, left);
        files_free(f, n);
    } else if (picture_name(path)) { buf_fmt(out, "\n[%s is a picture. Open it with read_file.]\n", path); if (sources) json_push(sources, json_new_str(path)); }
    else if (!(text = file_text(full, &why))) buf_fmt(out, "\n[%s cannot be read: %s.]\n", path, why);
    else {
        size_t cut = utf8_cut(text, EACH < *left ? EACH : *left), whole = cut;
        int line = 1;
        if (text[cut]) while (whole && text[whole - 1] != '\n') whole--; /* the end of a line, if there is one */
        if (whole) cut = whole;
        for (size_t i = 0; i < cut; i++) line += text[i] == '\n';
        if (text[cut]) buf_fmt(out, "\n[%s, the beginning. read_file with start=%d shows the rest.]\n", path, line); else buf_fmt(out, "\n[%s]\n", path);
        buf_add(out, text, cut);
        if (cut && text[cut - 1] != '\n') buf_str(out, "\n");
        *left -= cut;
        if (sources) json_push(sources, json_new_str(path));
        free(text);
    }
    free(full);
}
/* The contract, with the paths in it as the tools take them. */
static void contract_text(const char *root, const Json *expert, const char *text, Buf *out) {
    const char *dir = json_str(expert, "path", "");
    for (const char *p = text; *p;) {
        const char *e = *p == '`' ? strchr(p + 1, '`') : NULL;
        if (!e || memchr(p, '\n', (size_t)(e - p))) { buf_add(out, p++, 1); continue; }
        char *t = xstrndup(p + 1, (size_t)(e - p - 1)), *to = NULL;
        struct stat st;
        for (const Json *w = json_get(expert, "writes")->child; w && !to; w = w->next) if (!strcmp(w->str, t)) { Buf b = { 0 }; buf_fmt(&b, "output/%s", t); to = join(dir, b.s); buf_free(&b); }
        if (!to && path_like(t)) {
            to = join(dir, t);
            if (to && strncmp(t, "output/", 7) && strncmp(t, "../", 3) && strncmp(t, "./", 2) && !there(root, to, &st)) { free(to); to = NULL; }
        }
        if (to) buf_fmt(out, "`%s%s`", to, e[-1] == '/' ? "/" : ""); else buf_add(out, p, (size_t)(e - p) + 1);
        free(t); free(to);
        p = e + 1;
    }
}
void expert_brief(const char *root, const Json *e, Buf *out, Json *sources) {
    const char *dir = json_str(e, "path", "");
    Buf p = { 0 };
    size_t left = ALL;
    buf_fmt(&p, "%s/" CONTRACT, dir);
    char *full = project_path(root, p.s, 0), *text = full ? file_text(full, NULL) : NULL;
    buf_fmt(out, "Your contract, from %s:\n\n", p.s);
    if (text) contract_text(root, e, text, out);
    json_push(sources, json_new_str(p.s));
    buf_fmt(out, "\nYour output folder is %s/output/. All paths start at the project folder.\n\nWhat the contract tells you to read:\n", dir);
    size_t was = out->n;
    for (const Json *r = json_get(e, "reads")->child; r; r = r->next) if (json_true(r, "found")) give(root, json_str(r, "path", ""), out, sources, &left);
    if (out->n == was) buf_str(out, "\nNo files.\n");
    buf_free(&p); free(full); free(text);
}
void expert_results(const char *root, const Json *e, Buf *out) {
    size_t left = 20000;
    buf_fmt(out, "The job: %s\n\nThe check: %s\n\nWhat the expert made:\n", json_str(e, "job", ""), json_str(e, "check", ""));
    const char *diff = NULL;
    for (const Json *m = json_get(e, "made")->child; m; m = m->next) {
        const char *p = json_str(m, "path", "");
        if (strcmp(name_of(p), DIFF)) give(root, p, out, NULL, &left); else diff = p;
    }
    left = 10000;
    if (diff) { buf_str(out, "\nWhat changed in the project while it worked. The computer wrote this down, not the expert:\n"); give(root, diff, out, NULL, &left); }
    left = 10000;
    buf_str(out, "\nWhat it was given:\n");
    size_t was = out->n;
    for (const Json *r = json_get(e, "reads")->child; r; r = r->next) if (json_true(r, "found") && !strcmp(json_str(r, "kind", ""), "working")) give(root, json_str(r, "path", ""), out, NULL, &left);
    if (out->n == was) buf_str(out, "\nNo files.\n");
}

/* ---- changes ---- */
#define KEEP (256u << 10) /* of a longer file it is only known that it changed */
struct Before { FileInfo *f; char **text; int n; };
static char *lines_of(const char *root, const char *path) { /* NULL if it is no text or too long */
    size_t n = 0;
    char *full = file_document(path) ? NULL : project_path(root, path, 0), *t = full ? file_read(full, KEEP, &n) : NULL;
    free(full);
    if (t && memchr(t, 0, n)) { free(t); t = NULL; }
    return t;
}
Before *expert_before(const char *root, const char *dir) {
    Before *b = xmalloc(sizeof *b);
    Buf own = { 0 };
    size_t all = 0;
    int n = 0;
    buf_fmt(&own, "%s/output", dir);
    b->f = project_files(root, &b->n); b->text = xmalloc((size_t)(b->n + 1) * sizeof *b->text);
    for (int i = 0; i < b->n; i++) { /* without its results and those of earlier runs */
        if (inside(b->f[i].path, own.s) || files_old(b->f[i].path)) { free(b->f[i].path); continue; }
        b->f[n] = b->f[i]; b->text[n] = all < 32u << 20 ? lines_of(root, b->f[n].path) : NULL;
        if (b->text[n]) all += strlen(b->text[n]);
        n++;
    }
    b->n = n;
    buf_free(&own);
    return b;
}
static void before_free(Before *b) { for (int i = 0; i < b->n; i++) free(b->text[i]); files_free(b->f, b->n); free(b->text); free(b); }
int expert_changed(const char *root, const char *dir, Before *b, Json *was) {
    Before *a = expert_before(root, dir);
    size_t all = 0;
    int some = 0;
    for (const Json *w = was->child; w; w = w->next) if (w->str) all += strlen(w->str);
    for (int i = 0, k = 0; i < b->n || k < a->n;) { /* both are in order */
        int c = i == b->n ? 1 : k == a->n ? -1 : strcmp(b->f[i].path, a->f[k].path);
        const char *path = c > 0 ? a->f[k].path : b->f[i].path, *old = c > 0 ? NULL : b->text[i], *now = c < 0 ? NULL : a->text[k];
        if (c || (old && now ? strcmp(old, now) : b->f[i].size != a->f[k].size || b->f[i].changed != a->f[k].changed)) {
            some = 1;
            if (!json_get(was, path)) {
                int keep = old && all + strlen(old) < 4u << 20; /* it goes into the file of the chat */
                if (keep) all += strlen(old);
                json_set(was, path, keep ? json_new_str(old) : json_parse(c > 0 ? "null" : "true"));
            }
        }
        i += c <= 0; k += c >= 0;
    }
    before_free(a); before_free(b);
    return some;
}
void expert_diff(const char *root, const char *dir, const Json *was) {
    Buf all = { 0 }, p = { 0 };
    int more = 0;
    for (const Json *w = was->child; w; w = w->next) {
        char old[] = "/tmp/fred-XXXXXX", *full = project_path(root, w->key, 0), *now = lines_of(root, w->key);
        Buf a = { 0 }, b = { 0 }, out = { 0 };
        struct stat st;
        int before = w->type != J_NULL, after = full && !stat(full, &st);
        if (!before && !after) { /* made and removed again */ }
        else if (w->type == J_BOOL || (after && !now)) buf_fmt(&out, "%s %s. Its lines are not shown.\n", w->key, !after ? "is gone" : before ? "has changed" : "is new");
        else {
            int fd = mkstemp(old);
            if (before) buf_fmt(&a, "a/%s", w->key); else buf_str(&a, "/dev/null");
            if (after) buf_fmt(&b, "b/%s", w->key); else buf_str(&b, "/dev/null");
            char *argv[] = { "diff", "-U2", "--label", a.s, "--label", b.s, before ? old : "/dev/null", after ? full : "/dev/null", NULL };
            if (fd < 0 || (before && !file_write(old, w->str, strlen(w->str))) || run_capture(argv, NULL, 0, 10000, 1u << 20, NULL, &out) != 1) out.n = 0;
            if (fd >= 0) { close(fd); unlink(old); }
        }
        if (out.n) {
            size_t cut = utf8_cut(out.s, 6000);
            if (all.n + cut > 16000) more++;
            else { buf_add(&all, out.s, cut); if (out.s[cut]) buf_fmt(&all, "\n... the rest of %s is left out ...\n", w->key); }
        }
        free(full); free(now); buf_free(&a); buf_free(&b); buf_free(&out);
    }
    if (more) buf_fmt(&all, "... and %d more file%s ...\n", more, more == 1 ? "" : "s");
    buf_fmt(&p, "%s/output/" DIFF, dir);
    char *full = project_path(root, p.s, 1);
    if (full && all.n) file_write(full, all.s, all.n); else if (full) unlink(full); /* one from an earlier run would be wrong */
    free(full); buf_free(&all); buf_free(&p);
}
int expert_checked(const char *root, const char *dir, int pass, const char *why, const char *notes) {
    Buf p = { 0 }, b = { 0 };
    buf_fmt(&p, "%s/output/check.md", dir);
    char *full = project_path(root, p.s, 1), *line = xstrndup(why, strcspn(why, "\r\n"));
    int ok = full != NULL;
    if (ok && pass < 0) unlink(full); /* the results have changed: not checked any more */
    else if (ok) {
        if (pass) buf_str(&b, "pass\n"); else buf_fmt(&b, "fail: %s\n", line);
        if (*notes) buf_fmt(&b, "\n%s\n", notes);
        ok = file_write(full, b.s, b.n);
    }
    free(full); free(line); buf_free(&p); buf_free(&b);
    return ok;
}
static int put_new(const char *root, const char *path, const char *text, size_t n) { /* 1 also if it is there already */
    struct stat st;
    char *full = project_path(root, path, 1);
    int ok = full && (!lstat(full, &st) || file_write(full, text, n));
    free(full);
    return ok;
}
int experts_make(const char *root, const char *set, const char **why) {
    const char *text = NULL;
    int n = 0;
    for (size_t i = 0; i < sizeof SETS / sizeof *SETS; i++) if (!strcmp(SETS[i].name, set)) text = SETS[i].text;
    if (!text) { *why = "There is no such set of experts."; return 0; }
    FileInfo *f = project_files(root, &n);
    Json *have = experts_in(root, f, n);
    int some = have->child != NULL;
    json_free(have); files_free(f, n);
    if (some) { *why = "This project already has experts."; return 0; }
    while ((text = strstr(text, "@@ "))) { /* each file begins with its name */
        size_t name = strcspn(text += 3, "\n");
        const char *from = text + name + (text[name] == '\n'), *end = strncmp(from, "@@ ", 3) ? strstr(from, "\n@@ ") : from - 1;
        char *path = xstrndup(text, name);
        size_t len = end ? (size_t)(end + 1 - from) : strlen(from);
        int ok = put_new(root, path, from, len);
        free(path);
        if (!ok) { *why = strerror(errno); return 0; }
        text = from + len;
    }
    return 1;
}
char *expert_new(const char *root, const char *name, const char *job, const char **why) {
    int n = 0, most = 0;
    char slug[33];
    size_t k = 0;
    for (const char *s = name; *s && k < 32; s++) if (isalnum((unsigned char)*s)) slug[k++] = (char)tolower((unsigned char)*s); else if (k && slug[k - 1] != '-') slug[k++] = '-';
    while (k && slug[k - 1] == '-') k--;
    slug[k] = 0;
    char *does = plain(job, strcspn(job, "\r\n"));
    size_t j = strlen(does);
    while (j && strchr(". ", does[j - 1])) does[--j] = 0;
    if (!k || !j) { free(does); *why = !k ? "Give the expert a short name." : "Say what its one job is."; return NULL; }
    FileInfo *f = project_files(root, &n);
    Json *all = experts_in(root, f, n);
    const Json *last = NULL;
    for (const Json *e = all->child; e; e = e->next) { int x = atoi(name_of(json_str(e, "path", ""))); if (x >= most && isdigit((unsigned char)*name_of(json_str(e, "path", "")))) { most = x; last = e; } }
    char *row = last ? folder_of(json_str(last, "path", "")) : xstrdup("stages");
    Buf dir = { 0 }, b = { 0 }, p = { 0 };
    struct stat st;
    buf_fmt(&dir, "%s%s%02d_%s", row, *row ? "/" : "", most + 1, slug);
    buf_fmt(&b, "# %02d_%s - %s\n\nOne job: %s.\n\n## Inputs\n", most + 1, slug, does, does);
    const Json *w = last ? json_get(last, "writes")->child : NULL;
    if (!w) buf_str(&b, "- Working (this run): the task, at the end of the message\n");
    for (; w; w = w->next) buf_fmt(&b, "- Working (this run): `../%s/output/%s`\n", name_of(json_str(last, "path", "")), w->str);
    if (there(root, "_shared/rules.md", &st)) { buf_str(&b, "- Reference (every run): `"); for (const char *s = dir.s; s; s = strchr(s + 1, '/')) buf_str(&b, "../"); buf_str(&b, "_shared/rules.md`\n"); }
    buf_fmt(&b, "\nDo NOT load: files the job does not need.\n\n## Process\n1. If something above is missing, stop and say what.\n2. Do the job.\n3. Write the result to `%s.md`.\n\n## Outputs\n- `%s.md` -> `output/`\n\n## Check\nA person reads the result and agrees with it.\n", slug, slug);
    buf_fmt(&p, "%s/" CONTRACT, dir.s);
    int ok = put_new(root, p.s, b.s, b.n);
    p.n = 0;
    buf_fmt(&p, "%s/output/.gitkeep", dir.s);
    ok = ok && put_new(root, p.s, "", 0);
    if (!ok) *why = "The expert could not be saved here.";
    free(does); free(row); json_free(all); files_free(f, n); buf_free(&b); buf_free(&p);
    if (!ok) { buf_free(&dir); return NULL; }
    return buf_take(&dir);
}
int experts_fresh(const char *root, Buf *where, const char **why) {
    int n = 0, moved = 0, ok = 1;
    char day[40];
    time_t now = time(NULL);
    struct tm tm;
    strftime(day, sizeof day, "_archive/%Y-%m-%d_%H%M%S", localtime_r(&now, &tm));
    FileInfo *f = project_files(root, &n);
    Json *all = experts_in(root, f, n);
    for (const Json *e = all->child; e && ok; e = e->next) {
        if (!json_get(e, "made")->child) continue;
        Buf a = { 0 }, b = { 0 };
        buf_fmt(&a, "%s/output", json_str(e, "path", ""));
        buf_fmt(&b, "%s/%s", day, json_str(e, "path", ""));
        char *from = project_path(root, a.s, 0), *to = project_path(root, b.s, 1);
        ok = from && to && !rename(from, to);
        if (!ok) *why = strerror(errno);
        buf_str(&a, "/.gitkeep");
        if (ok) { put_new(root, a.s, "", 0); moved++; }
        free(from); free(to); buf_free(&a); buf_free(&b);
    }
    json_free(all); files_free(f, n);
    if (ok && !moved) { *why = "There are no results yet."; return 0; }
    buf_str(where, day);
    return ok;
}
