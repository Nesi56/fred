/* fred: the local web interface, chats and projects. Everything stays on this
 * machine. It connects to the engine beside it, and to the internet only when
 * the user switched that on for a message or uses the GitHub window. */
#include "agent.h"
#include "experts.h"
#include "files.h"
#include "github.h"
#include "page.h"
#include "util.h"
#include "voice.h"
#include "web.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_BODY (64u << 20)
#define MAX_CLIENTS 48
#define MIN_CTX 8192

extern const char ui_html_start[], ui_html_end[], ui_css_start[], ui_css_end[], ui_js_start[], ui_js_end[], ui_import_start[], ui_import_end[], ui_arch_start[], ui_arch_end[], ui_visual_start[], ui_visual_end[], set_guide_start[];

static struct {
    char *data, *host, *port, *token; /* token is NULL when only this machine can connect */
    EngineConfig engine;
} cfg;
static int clients;

static pthread_mutex_t file_lock = PTHREAD_MUTEX_INITIALIZER;

static void random_hex(char *out, size_t bytes) {
    unsigned char r[32];
    if (bytes > sizeof r) bytes = sizeof r;
    if (getrandom(r, bytes, 0) != (ssize_t)bytes) { perror("getrandom"); exit(1); }
    for (size_t i = 0; i < bytes; i++) sprintf(out + i * 2, "%02x", r[i]);
}

/* ---- HTTP ---- */
typedef struct { int fd; char method[8], path[256]; char *query, *body; size_t body_n; char host[256]; char cookie[512]; int ours; } Req;

static int put(int fd, const void *d, size_t n) {
    const char *p = d;
    while (n) { ssize_t w = send(fd, p, n, MSG_NOSIGNAL); if (w < 0 && errno == EINTR) continue; if (w <= 0) return 0; p += w; n -= (size_t)w; }
    return 1;
}
static const char SAFE[] =
    "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nCache-Control: no-store\r\n"
    "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; frame-src 'self'; media-src blob:; img-src 'self' data: blob:; form-action 'none'; frame-ancestors 'none'; base-uri 'none'\r\n";
/* A page show_visual made, which is the one thing here that is framed and is not Fred's own
 * code. No X-Frame-Options, because the chat has to be able to frame it, and frame-ancestors
 * keeps that to Fred. sandbox puts it in an origin that is nobody's, so its script reaches
 * neither Fred nor the chats; default-src 'none' keeps it off the network; and it is allowed
 * the inline script and style it is wholly made of. */
static const char SAFE_VISUAL[] =
    "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nCache-Control: no-store\r\n"
    "Content-Security-Policy: sandbox allow-scripts; default-src 'none'; script-src 'unsafe-inline' 'unsafe-eval'; "
    "style-src 'unsafe-inline'; img-src data: blob:; font-src data:; frame-ancestors 'self'; form-action 'none'; base-uri 'none'\r\n";
static void reply_head(int fd, int code, const char *type, const void *body, size_t n, const char *safe, const char *extra) {
    Buf h = { 0 };
    const char *w = code == 200 ? "OK" : code == 302 ? "Found" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : code == 409 ? "Conflict" : code == 413 ? "Too Large" : "Error";
    buf_fmt(&h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n%s%s\r\n", code, w, type, n, safe, extra ? extra : "");
    if (put(fd, h.s, h.n)) put(fd, body, n);
    buf_free(&h);
}
static void reply(int fd, int code, const char *type, const void *body, size_t n, const char *extra) { reply_head(fd, code, type, body, n, SAFE, extra); }
static void reply_json(int fd, int code, const Json *j) { Buf b = { 0 }; json_write(&b, j); reply(fd, code, "application/json", b.s, b.n, NULL); buf_free(&b); }
static void fail(int fd, int code, const char *msg) { Json *j = json_obj(); json_set_str(j, "error", msg); reply_json(fd, code, j); json_free(j); }
static void done(int fd) { reply(fd, 200, "application/json", "{\"ok\":true}", 11, NULL); }

static char *url_decode(const char *s, size_t n) {
    char *o = xmalloc(n + 1); size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) { char h[3] = { s[i + 1], s[i + 2], 0 }; o[k++] = (char)strtol(h, NULL, 16); i += 2; }
        else o[k++] = s[i] == '+' ? ' ' : s[i];
    }
    o[k] = 0;
    return o;
}
static char *param(const Req *r, const char *name) { /* never NULL */
    size_t nl = strlen(name);
    for (const char *p = r->query ? r->query : ""; *p;) {
        size_t n = strcspn(p, "&");
        if (n > nl && !strncmp(p, name, nl) && p[nl] == '=') return url_decode(p + nl + 1, n - nl - 1);
        p += n; if (*p) p++;
    }
    return xstrdup("");
}

static int read_request(Req *r) { /* 1 ok, 0 closed, else a status code */
    Buf b = { 0 };
    char t[8192], *end = NULL;
    while (!end) {
        ssize_t n = recv(r->fd, t, sizeof t, 0);
        if (n <= 0) { buf_free(&b); return 0; }
        buf_add(&b, t, (size_t)n);
        end = memmem(b.s, b.n, "\r\n\r\n", 4);
        if (!end && b.n > 32768) { buf_free(&b); return 413; }
    }
    size_t head = (size_t)(end - b.s) + 4, len = 0;
    *end = 0;
    char *save = NULL, *line = strtok_r(b.s, "\r\n", &save), target[2048];
    if (!line || sscanf(line, "%7s %2047s", r->method, target) != 2 || target[0] != '/') { buf_free(&b); return 400; }
    char *q = strchr(target, '?');
    if (q) { *q = 0; r->query = xstrdup(q + 1); }
    char *path = url_decode(target, strlen(target));
    snprintf(r->path, sizeof r->path, "%s", path);
    free(path);
    int bad = 0;
    while ((line = strtok_r(NULL, "\r\n", &save))) {
        char *v = strchr(line, ':');
        if (!v) continue;
        *v++ = 0;
        while (*v == ' ') v++;
        if (!strcasecmp(line, "content-length")) { char *e; errno = 0; unsigned long long x = strtoull(v, &e, 10); if (errno || !isdigit((unsigned char)*v) || *e) bad = 400; else if (x > MAX_BODY) bad = 413; else len = (size_t)x; }
        else if (!strcasecmp(line, "transfer-encoding")) bad = 400;
        else if (!strcasecmp(line, "host")) snprintf(r->host, sizeof r->host, "%s", v);
        else if (!strcasecmp(line, "cookie")) snprintf(r->cookie, sizeof r->cookie, "%s", v);
        else if (!strcasecmp(line, "x-fred")) r->ours = 1;
        else if (!strcasecmp(line, "expect")) put(r->fd, "HTTP/1.1 100 Continue\r\n\r\n", 25);
    }
    if (bad) { buf_free(&b); return bad; }
    r->body = xmalloc(len + 1);
    size_t have = b.n - head;
    if (have > len) have = len;
    memcpy(r->body, b.s + head, have);
    buf_free(&b);
    while (have < len) { ssize_t n = recv(r->fd, r->body + have, len - have, 0); if (n <= 0) return 0; have += (size_t)n; }
    r->body[len] = 0; r->body_n = len;
    return 1;
}

/* A web page elsewhere must not be able to drive Fred through the browser. */
static int host_ok(const Req *r) {
    if (cfg.token) return 1; /* the cookie decides */
    char h[256];
    snprintf(h, sizeof h, "%s", r->host);
    char *c = strrchr(h, ':');
    if (c && !strchr(c, ']')) *c = 0;
    return !strcasecmp(h, "localhost") || !strcmp(h, "127.0.0.1") || !strcmp(h, "[::1]");
}
static int same(const char *a, const char *b, size_t n) { unsigned d = 0; for (size_t i = 0; i < n; i++) d |= (unsigned char)a[i] ^ (unsigned char)b[i]; return !d; }
static int token_ok(const char *t) { return strlen(t) == strlen(cfg.token) && same(t, cfg.token, strlen(cfg.token)); }
static int signed_in(const Req *r) {
    if (!cfg.token) return 1;
    const char *c = strstr(r->cookie, "fred=");
    if (!c || (c > r->cookie && c[-1] != ' ' && c[-1] != ';')) return 0;
    char *v = xstrndup(c + 5, strcspn(c + 5, "; "));
    int ok = token_ok(v);
    free(v);
    return ok;
}

/* ---- projects and chats on disk ---- */
static int name_ok(const char *n) {
    size_t l = strlen(n);
    if (!l || l > 48 || n[0] == ' ' || n[l - 1] == ' ') return 0;
    for (; *n; n++) if (!isalnum((unsigned char)*n) && !strchr(" _-", *n)) return 0;
    return 1;
}
static int id_ok(const char *s) { return strlen(s) == 16 && strspn(s, "0123456789abcdef") == 16; }
static char *project_root(const char *name) { /* NULL if there is no such project */
    if (!name_ok(name)) return NULL;
    Buf b = { 0 };
    struct stat st;
    buf_fmt(&b, "%s/projects/%s", cfg.data, name);
    if (stat(b.s, &st) || !S_ISDIR(st.st_mode)) { buf_free(&b); return NULL; }
    return buf_take(&b);
}
static char *chat_file(const char *id) { Buf b = { 0 }; buf_fmt(&b, "%s/chats/%s.json", cfg.data, id); return buf_take(&b); }
/* A chat's own files are beside it: what the user gave him there, and what he showed or made there. */
static char *chat_folder(const char *id) { Buf b = { 0 }; buf_fmt(&b, "%s/chats/%s", cfg.data, id); return buf_take(&b); }
static Json *chat_load(const char *id) {
    if (!id_ok(id)) return NULL;
    char *f = chat_file(id), *s;
    pthread_mutex_lock(&file_lock);
    s = file_read(f, 256u << 20, NULL);
    pthread_mutex_unlock(&file_lock);
    Json *j = s ? json_parse(s) : NULL;
    free(s); free(f);
    return j;
}
static int chat_save(Json *c, long long when) {
    char w[32];
    snprintf(w, sizeof w, "%lld", when);
    json_set_str(c, "updated", w);
    Buf b = { 0 };
    json_write(&b, c);
    char *f = chat_file(json_str(c, "id", "0"));
    pthread_mutex_lock(&file_lock);
    int ok = file_write(f, b.s, b.n);
    pthread_mutex_unlock(&file_lock);
    free(f); buf_free(&b);
    return ok;
}

static int name_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static char **dir_names(const char *dir, int *n) {
    char **v = NULL; int k = 0;
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) if (e->d_name[0] != '.') { v = xrealloc(v, (size_t)(k + 1) * sizeof *v); v[k++] = xstrdup(e->d_name); }
    if (d) closedir(d);
    if (k) qsort(v, (size_t)k, sizeof *v, name_cmp);
    *n = k;
    return v;
}

#define LEAVING ".gone-" /* how the folder of a deleted project is called until it is empty */
static void get_projects(int fd) {
    Buf d = { 0 }; int n;
    buf_fmt(&d, "%s/projects", cfg.data);
    char **v = dir_names(d.s, &n);
    Json *a = json_arr();
    for (int i = 0; i < n; i++) { char *r = project_root(v[i]); if (r) json_push(a, json_new_str(v[i])); free(r); free(v[i]); }
    free(v); buf_free(&d);
    reply_json(fd, 200, a);
    json_free(a);
}
/* There is always a project to work in. starting: a deletion that was cut short, by a power failure say, is finished. */
static void some_project(int starting) {
    Buf d = { 0 }, x = { 0 };
    buf_fmt(&d, "%s/projects", cfg.data);
    int some = 0;
    DIR *dir = opendir(d.s);
    struct dirent *e;
    while (dir && (e = readdir(dir))) {
        char *root = project_root(e->d_name);
        some |= root != NULL;
        free(root);
        if (!starting || strncmp(e->d_name, LEAVING, strlen(LEAVING))) continue;
        x.n = 0; buf_fmt(&x, "%s/%s", d.s, e->d_name);
        folder_remove(x.s);
    }
    if (dir) closedir(dir);
    x.n = 0; buf_fmt(&x, "%s/Home", d.s);
    if (!some) make_dirs(x.s);
    buf_free(&d); buf_free(&x);
}
typedef struct { Json *j; long long t; } Item;
static int newest(const void *a, const void *b) { long long x = ((const Item *)a)->t, y = ((const Item *)b)->t; return x < y ? 1 : x > y ? -1 : 0; }
/* The folder a request is about: that of a chat, or of a project. NULL, and it has been answered, if there is none. */
static char *folder_of(Req *r) {
    char *id = param(r, "chat"), *pn = param(r, "project"), *dir = NULL, *f;
    if (*id) {
        if (id_ok(id) && !access(f = chat_file(id), F_OK)) { dir = chat_folder(id); free(f); } else fail(r->fd, 404, "No such chat.");
        if (dir) make_dirs(dir);
    } else if (!(dir = project_root(pn))) fail(r->fd, 404, "No such project.");
    free(id); free(pn);
    return dir;
}
static void handle_file(Req *r) {
    char *path = param(r, "path"), *beside = param(r, "new"), *save = param(r, "save"), *root = folder_of(r), *full = NULL;
    int is_put = !strcmp(r->method, "PUT");
    if (!root) goto end;
    if (is_put && *beside && *path) { char *p = file_unused(root, path); free(path); path = p; } /* what is there already stays */
    full = project_path(root, path, is_put);
    struct stat st;
    if (!full || !strcmp(full, root)) fail(r->fd, 400, "That path is not allowed.");
    else if (is_put) {
        if (!stat(full, &st) && !S_ISREG(st.st_mode)) fail(r->fd, 400, "A folder with that name exists.");
        else if (file_write(full, r->body, r->body_n)) { Json *o = json_obj(); json_set_str(o, "path", path); reply_json(r->fd, 200, o); json_free(o); }
        else fail(r->fd, 500, strerror(errno));
    } else if (!strcmp(r->method, "DELETE")) {
        if (lstat(full, &st) || S_ISDIR(st.st_mode)) fail(r->fd, 404, "No such file.");
        else if (unlink(full)) fail(r->fd, 500, strerror(errno));
        else done(r->fd);
    } else if (!strcmp(r->method, "GET")) {
        const char *why, *type;
        size_t n = 0;
        if (*save) { /* the file itself, to keep somewhere else. The page gives it its name */
            char *all = file_read(full, 512u << 20, &n);
            if (all) reply(r->fd, 200, "application/octet-stream", all, n, "Content-Disposition: attachment\r\n"); else fail(r->fd, 404, "No such file.");
            free(all);
            goto end;
        }
        char *t = picture_name(path) ? file_read(full, MAX_BODY, &n) : NULL;
        if (t && (type = picture_type(t, n))) { reply(r->fd, 200, type, t, n, NULL); free(t); goto end; }
        free(t);
        t = file_text(full, &why);
        /* the text of a document is not the document, so the browser must not save it back */
        if (t) reply(r->fd, 200, "text/plain; charset=utf-8", t, strlen(t), file_document(path) ? NULL : "X-Plain: 1\r\n");
        /* It is named as a picture and is not one the browser can draw, which is worth saying:
         * the chat would otherwise tell the user it is gone, and it is not. */
        else if (picture_name(path) && strcmp(why, "no such file")) fail(r->fd, 415, "That is not a PNG, JPEG, GIF, BMP or WebP picture.");
        else fail(r->fd, 400, why);
        free(t);
    } else fail(r->fd, 400, "Unknown request.");
end:
    free(path); free(beside); free(save); free(root); free(full);
}

/* A working thing show_visual made. It is served as HTML so the browser runs it, and the
 * header puts it in a sandbox of its own: an origin that is nobody's, so its script cannot
 * touch Fred or the user's chats, and default-src 'none' means it cannot reach the network.
 * That holds however it is opened, not only inside the frame in the chat. */
static int fixed_colors(const char *s) { /* very dark or nearly white ones, which are lost on paper of the other kind */
    static const char *const NAMES[] = { "white", "black", "whitesmoke", "snow", "ivory", "aliceblue", "ghostwhite", "lightgray", "lightgrey", "gainsboro", "navy", "midnightblue", "darkblue", "darkslategray", "darkslategrey" };
    for (const char *from = s; *s; s++) {
        double v[3]; /* red, green and blue, or for hsl() the hue, how full and how light it is */
        char *end;
        if (*s == '#' && isxdigit((unsigned char)s[1]) && (s == from || s[-1] != '&')) { /* &#8901; is a character */
            unsigned long x = strtoul(s + 1, &end, 16);
            long n = end - s - 1;
            if (isalnum((unsigned char)*end) || (n != 3 && n != 4 && n != 6 && n != 8)) continue;
            if (n == 4 || n == 8) x >>= n; /* how clear it is */
            int each = n < 5 ? 4 : 8;
            for (int i = 2; i >= 0; i--, x >>= each) v[i] = (double)(x & ((1u << each) - 1)) * (each == 4 ? 17 : 1);
        }
        else if (!strncasecmp(s, "rgb", 3) || !strncasecmp(s, "hsl", 3)) {
            const char *p = s + 3;
            int i = 0;
            if (*p == 'a') p++;
            if (*p++ != '(') continue;
            for (; i < 3; i++, p = end) { p += strspn(p, " ,%deg"); v[i] = strtod(p, &end); if (end == p) break; }
            if (i < 3) continue;
            if (*s == 'h' || *s == 'H') { if (v[2] < 25 || v[2] > 85) return 1; continue; }
        }
        else {
            if (s > from && (isalnum((unsigned char)s[-1]) || strchr("-_", s[-1]))) continue;
            for (size_t i = 0; i < sizeof NAMES / sizeof *NAMES; i++) {
                size_t n = strlen(NAMES[i]);
                if (!strncasecmp(s, NAMES[i], n) && !isalnum((unsigned char)s[n]) && (!s[n] || !strchr("-_", s[n]))) return 1; /* not white-space */
            }
            continue;
        }
        double seen = (.2126 * v[0] * v[0] + .7152 * v[1] * v[1] + .0722 * v[2] * v[2]) / 65025, most = fmax(v[0], fmax(v[1], v[2])), least = fmin(v[0], fmin(v[1], v[2]));
        if (seen < .15 || (seen > .55 && most - least < 90)) return 1; /* a bright yellow is a mark, a pale one is paper */
    }
    return 0;
}
static void handle_visual(Req *r) {
    static const char GONE[] = "<p>The file of this one is gone.</p>";
    char *path = param(r, "path"), *root = folder_of(r), *full = NULL;
    size_t n = strlen(path);
    if (!root) goto end;
    if (strncmp(path, "visuals/", 8) || n < 13 || strcmp(path + n - 5, ".html")) { fail(r->fd, 400, "Not a visual."); goto end; }
    full = project_path(root, path, 0);
    char *t = full ? file_read(full, MAX_BODY, &n) : NULL;
    int there = t != NULL;
    if (!there) { t = xstrdup(GONE); n = sizeof GONE - 1; }
    /* Fred's look goes in front of its own styles, and now, not when it is made: so older ones get it as well. */
    Buf page = { 0 };
    size_t at = page_head(t);
    if (strncasecmp(t + strspn(t, " \t\r\n"), "<!doctype", 9)) buf_str(&page, "<!DOCTYPE html>\n"); /* without it a browser lays pages out as in the nineties */
    buf_add(&page, t, at);
    const char *mark = strstr(t, READY_MARK) ? READY_MARK : strstr(t, READY_CHANGED) ? READY_CHANGED : fixed_colors(t) ? "<meta name=\"fred\" content=\"fixed\">" : NULL;
    const char *start = strstr(t, "<meta name=\"start\" content=\""), *stop = start ? strchr(start, '>') : NULL;
    if (mark) buf_fmt(&page, "\n%s\n", mark);
    if (stop) buf_add(&page, start, (size_t)(stop + 1 - start)); /* before the parts, which read it */
    buf_add(&page, ui_visual_start, (size_t)(ui_visual_end - ui_visual_start));
    if (strstr(t, READY_MARK)) buf_add(&page, t + at, n - at); else page_guarded(t + at, n - at, &page); /* those that came with Fred have been tried */
    reply_head(r->fd, there ? 200 : 404, "text/html; charset=utf-8", page.s, page.n, SAFE_VISUAL, NULL);
    buf_free(&page); free(t);
end:
    free(path); free(root); free(full);
}

static void get_files(Req *r) {
    char *root = folder_of(r);
    if (root) {
        int n;
        FileInfo *f = project_files(root, &n);
        Json *a = json_arr(), **tail = &a->child;
        for (int i = 0; i < n; i++) {
            Json *o = json_obj();
            char sz[32];
            json_set_str(o, "path", f[i].path);
            snprintf(sz, sizeof sz, "%lld", f[i].size);
            json_set_str(o, "size", sz);
            *tail = o; tail = &o->next;
        }
        files_free(f, n);
        reply_json(r->fd, 200, a);
        json_free(a);
    }
    free(root);
}

/* ---- how the work went: a line for each task, kept on this machine ---- */
#define LOG_MAX (1u << 20) /* bytes; the older half goes when it is full */
static char *log_file(void) { Buf b = { 0 }; buf_fmt(&b, "%s/runs.jsonl", cfg.data); return buf_take(&b); }
static void log_add(const Json *o) {
    Buf b = { 0 };
    json_write(&b, o); buf_str(&b, "\n");
    char *f = log_file(), *s;
    struct stat st = { 0 };
    pthread_mutex_lock(&file_lock);
    int fd = open(f, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd >= 0) { if (write(fd, b.s, b.n) < 0 || fstat(fd, &st)) st.st_size = 0; close(fd); }
    if (st.st_size > LOG_MAX && (s = file_read(f, LOG_MAX * 2u, NULL))) {
        char *half = strchr(s + st.st_size / 2, '\n');
        if (half) file_write(f, half + 1, strlen(half + 1));
        free(s);
    }
    pthread_mutex_unlock(&file_lock);
    free(f); buf_free(&b);
}
static void log_forget(const char *project) { /* a new project of that name is to start with none */
    char *f = log_file();
    Buf keep = { 0 };
    buf_add(&keep, "", 0);
    pthread_mutex_lock(&file_lock);
    char *s = file_read(f, LOG_MAX * 2u, NULL);
    for (char *l = s, *next; l && *l; l = next) {
        next = l + strcspn(l, "\n");
        if (*next) *next++ = 0;
        Json *o = json_parse(l);
        if (strcmp(json_str(o, "project", ""), project)) buf_fmt(&keep, "%s\n", l);
        json_free(o);
    }
    if (s) file_write(f, keep.s, keep.n);
    pthread_mutex_unlock(&file_lock);
    free(s); free(f); buf_free(&keep);
}
static Json *log_read(const char *project, int most) { /* the newest ones, oldest first; NULL: of all projects */
    char *f = log_file();
    pthread_mutex_lock(&file_lock);
    char *s = file_read(f, LOG_MAX * 2u, NULL);
    pthread_mutex_unlock(&file_lock);
    Json *a = json_arr(), *line;
    for (size_t n = s ? strlen(s) : 0; n && most;) { /* from the end */
        s[--n] = 0;
        while (n && s[n - 1] != '\n') n--;
        if (!(line = json_parse(s + n))) continue;
        if (project && strcmp(json_str(line, "project", ""), project)) { json_free(line); continue; }
        line->next = a->child; a->child = line; most--;
    }
    free(s); free(f);
    return a;
}

/* ---- chats from before each had its own files ----
 * They kept them in their project. What was put on a message, fetched or made for a chat moves in with it. Anything else
 * it used or showed is the user's, so the chat gets a copy and the project keeps its own. */
static int for_chat(const char *name, int on_message) { /* whether Fred gave it that name */
    const char *dash = strrchr(name, '-');
    if (!strncmp(name, "sent/", 5) || !strncmp(name, "visuals/made-", 13) || !strncmp(name, "pictures/web-", 13)) return 1;
    return on_message && !strncmp(name, "pictures/", 9) && dash && strspn(dash + 1, "0123456789abcdefghijklmnopqrstuvwxyz") == 9 && dash[10] == '.'; /* the time, in base 36 */
}
static void move_in(const char *root, const char *own, const char *name, int mine, Json *done) {
    char *rel = xstrdup(name), *colon = strrchr(rel, ':'), *from = project_path(root, rel, 0), *to = NULL;
    struct stat st;
    if ((!from || lstat(from, &st)) && colon && colon[1] && !colon[1 + strspn(colon + 1, "0123456789")]) { /* a passage, with its line */
        *colon = 0;
        free(from); from = project_path(root, rel, 0);
    }
    if (from && !lstat(from, &st) && S_ISREG(st.st_mode) && make_dirs(own) && (to = project_path(own, rel, 1)))
        if ((!lstat(to, &st) || (mine && !link(from, to)) || file_copy(from, to)) && mine) json_push(done, json_new_str(from));
    free(rel); free(from); free(to);
}
static void settle_chats(void) {
    Buf d = { 0 };
    int n, moved = 0;
    buf_fmt(&d, "%s/chats", cfg.data);
    char **v = dir_names(d.s, &n);
    Json *lines = NULL, *done = json_arr();
    for (int i = 0; i < n; i++) {
        char *dot = strchr(v[i], '.'), *f = NULL, *s = NULL;
        if (dot && !strcmp(dot, ".json")) { *dot = 0; if (id_ok(v[i])) s = file_read(f = chat_file(v[i]), 256u << 20, NULL); }
        Json *c = s && !strstr(s, "\"mode\":\"") ? json_parse(s) : NULL; /* the rest have moved already. In what was said, these quotes have a backslash */
        free(s); free(f);
        if (c) {
            if (!lines) lines = log_read(NULL, INT_MAX);
            const char *kind = NULL;
            for (const Json *l = lines->child; l; l = l->next) { /* what its last task was */
                const char *k = json_str(l, "kind", "");
                if (!strcmp(json_str(l, "chat", ""), v[i]) && strcmp(k, "verdict")) kind = strcmp(k, "chat") ? "code" : "chat";
            }
            if (*json_str(c, "expert", "")) kind = "code";
            Json *ms = json_get(c, "messages"), *mine = json_arr();
            for (const Json *m = ms ? ms->child : NULL; m && !kind; m = m->next)
                for (const Json *t = json_get(m, "tool_calls") ? json_get(m, "tool_calls")->child : NULL; t; t = t->next) {
                    const char *name = json_str(json_get(t, "function"), "name", "");
                    if (!strcmp(name, "write_file") || !strcmp(name, "edit_file") || !strcmp(name, "run_command") || !strcmp(name, "save_to_github")) kind = "code";
                }
            if (!kind) kind = "chat";
            char *root = project_root(json_str(c, "project", "")), *own = chat_folder(v[i]);
            for (const Json *m = root && ms ? ms->child : NULL; m; m = m->next) {
                int asked = !strcmp(json_str(m, "role", ""), "user");
                static const char *const LISTS[] = { "images", "visuals", "sources" };
                for (int k = 0; k < 3; k++) for (const Json *p = json_get(m, LISTS[k]) ? json_get(m, LISTS[k])->child : NULL; p; p = p->next) {
                    int his = p->str && for_chat(p->str, asked && !k);
                    if (!p->str || (!his && !(k ? !strcmp(kind, "chat") : asked || json_true(m, "shown")))) continue; /* in Code mode he still has the project's own */
                    move_in(root, own, p->str, his, mine);
                }
            }
            json_set_str(c, "mode", kind);
            if (!strcmp(kind, "chat")) json_drop(c, "project");
            if (chat_save(c, atoll(json_str(c, "updated", "0")))) while (mine->child) { Json *p = mine->child; mine->child = p->next; p->next = NULL; json_push(done, p); }
            json_free(mine); json_free(c); free(root); free(own);
        }
        free(v[i]);
    }
    for (const Json *p = done->child; p; p = p->next) { /* every chat that has it in it is done by now */
        moved += !unlink(p->str);
        char *dir = xstrndup(p->str, (size_t)(strrchr(p->str, '/') - p->str));
        rmdir(dir); /* only if nothing is left in it */
        free(dir);
    }
    if (moved) printf("Every chat now keeps its own files. %d moved out of the projects.\n", moved);
    json_free(done); json_free(lines); free(v); buf_free(&d);
}

/* ---- tasks: replies in the making. Each runs in the background, so the
 * browser can look at other chats and come back, or close and open again ---- */
typedef struct Run {
    char id[17], chat_id[17];
    char *title, *before;         /* before: the chat as it was, for a browser that shows the rest from log */
    char *root, *own;             /* the folder he works in, and the chat's own. They are the same, but for a project in Code mode */
    char *project, *expert;       /* expert: whose job it is, "" in an ordinary chat */
    Buf log;                      /* every event so far */
    Json *in, *chat;
    Flag stop;
    int quick, waiting, done, readers;
    double tokens;                /* length of the chat */
    long long began, idle;        /* milliseconds; idle: spent waiting for its turn or for the user */
    double read, read_ms, wrote, write_ms; /* tokens, and how long they took */
    int steps;
    const char *stage;            /* the kind of its last event, and the tool it is using */
    Json *tool;
    char ask_id[33];              /* a question for the user is open */
    int ask_answer;               /* 0 waiting, 1 allow, 2 refuse */
    char try_id[33], *tried, *says; /* a browser is to try a page, and what it says is wrong, "" if nothing is, and the numbers on it */
    struct Run *next;
} Run;
static Run *runs;                 /* oldest first */
static Run *holder;               /* the engine writes one reply at a time: whose it is now */
static pthread_mutex_t run_lock = PTHREAD_MUTEX_INITIALIZER; /* for all of the above */
static pthread_cond_t run_cond = PTHREAD_COND_INITIALIZER;
static pthread_attr_t thread_attr;
#define KEEP_RUNS 4               /* finished ones, for a browser that is just catching up */
#define SHARE_BELOW 50000         /* tokens; a longer chat keeps the engine, because reading it again takes long */

static void run_free(Run *r) { free(r->title); free(r->root); free(r->own); free(r->before); free(r->project); free(r->expert); free(r->tried); free(r->says); buf_free(&r->log); json_free(r->in); json_free(r->chat); json_free(r->tool); free(r); }
static Run *run_of_chat(const char *chat) { for (Run *r = runs; r; r = r->next) if (!r->done && !strcmp(r->chat_id, chat)) return r; return NULL; }
/* Starts a task's place in the list, or NULL if this chat has one already. */
static Run *run_new(const char *chat) {
    Run *r = xmalloc(sizeof *r);
    memset(r, 0, sizeof *r);
    r->began = now_ms(); r->stage = "";
    random_hex(r->id, 8);
    if (*chat) snprintf(r->chat_id, sizeof r->chat_id, "%s", chat); else random_hex(r->chat_id, 8);
    pthread_mutex_lock(&run_lock);
    if (run_of_chat(r->chat_id)) { free(r); r = NULL; }
    else {
        int old = 0;
        for (Run *x = runs; x; x = x->next) old += x->done;
        Run **p = &runs;
        while (*p) {
            Run *x = *p;
            if (x->done && !x->readers && old > KEEP_RUNS) { *p = x->next; run_free(x); old--; } else p = &x->next;
        }
        r->readers = 1; /* the caller */
        *p = r;
    }
    pthread_mutex_unlock(&run_lock);
    return r;
}
static void run_log(Run *r, const char *type, const Json *data) { /* with run_lock held */
    buf_str(&r->log, "data: {\"type\":");
    json_quote(&r->log, type);
    buf_str(&r->log, ",\"data\":");
    json_write(&r->log, data);
    buf_str(&r->log, "}\n\n");
    pthread_cond_broadcast(&run_cond);
}
static void run_done(Run *r) {
    pthread_mutex_lock(&run_lock);
    if (holder == r) holder = NULL;
    r->done = 1;
    pthread_cond_broadcast(&run_cond);
    pthread_mutex_unlock(&run_lock);
}
/* What it is doing at the moment, for the architecture page. */
static void run_stage(Run *r, const char *type, const Json *data) {
    static const char *const STAGES[] = { "reading", "thinking", "writing", "text", "checking" };
    if (r->stage == STAGES[4]) return; /* the last thing that happens; the model reads and writes for that, too */
    for (int i = 0; i < 5; i++) if (!strcmp(type, STAGES[i])) r->stage = i == 3 ? "writing" : STAGES[i];
    if (!strcmp(type, "tool")) {
        Json *a = json_parse(json_str(data, "arguments", ""));
        json_free(r->tool); r->tool = json_obj();
        for (Json *x = a ? a->child : NULL; x; x = x->next) if (x->type != J_STR || strlen(x->str) < 200) json_set(r->tool, x->key, json_copy(x)); /* no whole files */
        json_set_str(r->tool, "name", json_str(data, "name", ""));
        json_free(a);
    } else if (!strcmp(type, "result")) r->stage = "reading"; /* what the tool gave, so the tool still says it best */
    else if (r->tool && strcmp(r->stage, "reading")) { json_free(r->tool); r->tool = NULL; }
}
static int on_event(void *user, const char *type, const Json *data) {
    Run *r = user;
    pthread_mutex_lock(&run_lock);
    run_log(r, type, data);
    run_stage(r, type, data);
    if (!strcmp(type, "speed")) {
        r->read += json_num(data, "prompt_n", 0); r->read_ms += json_num(data, "prompt_ms", 0);
        r->wrote += json_num(data, "predicted_n", 0); r->write_ms += json_num(data, "predicted_ms", 0);
        r->steps++;
    }
    pthread_mutex_unlock(&run_lock);
    return !r->stop;
}

/* Whether r is next. A question in a chat goes before the steps of long tasks. */
static int my_turn(const Run *r) {
    if (holder) return 0;
    for (const Run *x = runs; x; x = x->next) if (x != r && x->waiting && (x->quick > r->quick)) return 0;
    for (const Run *x = runs; x != r; x = x->next) if (x->waiting && x->quick == r->quick) return 0;
    return 1;
}
static int on_step(void *user, double tokens) {
    Run *r = user;
    if (tokens > 0) chat_save(r->chat, time(NULL)); /* so little is lost if the power goes */
    pthread_mutex_lock(&run_lock);
    r->tokens = tokens;
    if (holder == r && !r->quick && tokens < SHARE_BELOW) for (Run *x = runs; x; x = x->next) if (x->waiting && x->quick) holder = NULL;
    if (holder != r) {
        long long since = now_ms();
        r->waiting = 1;
        pthread_cond_broadcast(&run_cond);
        int told = 0;
        while (!r->stop && !my_turn(r)) {
            if (holder && !told) {
                Json *o = json_obj();
                json_set_str(o, "title", holder->title); json_set_str(o, "chat", holder->chat_id);
                run_log(r, "queued", o);
                json_free(o);
                told = 1;
            }
            pthread_cond_wait(&run_cond, &run_lock);
        }
        r->waiting = 0;
        r->idle += now_ms() - since;
        if (!r->stop) {
            holder = r;
            if (told) { Json *o = json_obj(); run_log(r, "go", o); json_free(o); }
        }
        pthread_cond_broadcast(&run_cond);
    }
    pthread_mutex_unlock(&run_lock);
    return !r->stop;
}
static int on_approve(void *user, const char *tool, const Json *args, const char *preview) {
    Run *r = user;
    Json *o = json_obj();
    char id[33];
    random_hex(id, 16);
    json_set_str(o, "id", id);
    json_set_str(o, "tool", tool);
    json_set(o, "args", json_copy(args));
    if (preview) json_set_str(o, "before", preview);
    pthread_mutex_lock(&run_lock);
    strcpy(r->ask_id, id); r->ask_answer = 0;
    if (holder == r && r->tokens < SHARE_BELOW) holder = NULL; /* others may go on meanwhile */
    run_log(r, "approve", o);
    long long since = now_ms();
    while (!r->ask_answer && !r->stop) pthread_cond_wait(&run_cond, &run_lock);
    r->idle += now_ms() - since;
    int allow = r->ask_answer == 1;
    r->ask_id[0] = 0;
    json_free(o);
    o = json_obj();
    json_set_str(o, "id", id);
    run_log(r, "answered", o);
    pthread_mutex_unlock(&run_lock);
    json_free(o);
    return allow;
}

static char *on_try(void *user, const char *path, char **says) {
    Run *r = user;
    Json *o = json_obj();
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 12;
    pthread_mutex_lock(&run_lock);
    if (r->readers) {
        random_hex(r->try_id, 16);
        json_set_str(o, "id", r->try_id);
        json_set_str(o, "path", path);
        run_log(r, "try", o);
        while (!r->tried && !r->stop && !pthread_cond_timedwait(&run_cond, &run_lock, &ts)) { }
        r->try_id[0] = 0;
    }
    char *wrong = r->tried;
    *says = r->says;
    r->tried = r->says = NULL;
    pthread_mutex_unlock(&run_lock);
    json_free(o);
    if (wrong && !*wrong) { free(wrong); wrong = NULL; }
    if (*says && !**says) { free(*says); *says = NULL; }
    return wrong;
}

/* ---- experts at work (experts.h) ---- */
static Run *run_begin(Json *in, int *code, Buf *why);
static void run_leave(Run *r) { pthread_mutex_lock(&run_lock); r->readers--; pthread_mutex_unlock(&run_lock); }
/* Whether an expert is at work; "": any in the project. With r, that takes the job unless another has it. */
static int expert_busy(const char *project, const char *dir, Run *r) {
    int busy = 0;
    pthread_mutex_lock(&run_lock);
    for (Run *x = runs; x; x = x->next) busy |= x != r && !x->done && x->expert && *x->expert && !strcmp(*dir ? x->expert : "", dir) && !strcmp(x->project, project);
    if (r && !(busy && *dir)) { r->project = xstrdup(project); r->expert = xstrdup(dir); busy = 0; }
    pthread_mutex_unlock(&run_lock);
    return busy;
}
/* When a whole row is to work, the chat remembers what was asked of it. Starts
 * the next one that has something to do: {expert, chat}, {error}, or NULL. */
static Json *next_expert(const Json *chat, const char *root) {
    const Json *row = json_get(chat, "row");
    char *next = row ? expert_next(root, json_str(chat, "expert", "")) : NULL;
    if (!next) return NULL;
    Json *in = json_copy(row), *o = json_obj();
    Buf why = { 0 };
    int code;
    json_set_str(in, "project", json_str(chat, "project", "")); json_set_str(in, "expert", next);
    json_set(in, "row", json_parse("true"));
    Run *n = run_begin(in, &code, &why);
    if (n) { json_set_str(o, "expert", next); json_set_str(o, "chat", n->chat_id); run_leave(n); } else json_set_str(o, "error", why.s);
    buf_free(&why); free(next);
    return o;
}
/* What an expert's folder of results looks like, to see whether a turn changed it. */
static char *results(const char *root, const char *dir) {
    Json *e = expert_load(root, dir);
    Buf b = { 0 };
    json_write(&b, json_get(e, "made"));
    json_free(e);
    return buf_take(&b);
}
static Json *last_message(Json *chat) { Json *m = json_get(chat, "messages"); m = m ? m->child : NULL; while (m && m->next) m = m->next; return m; }
/* An expert has had its say. New results are checked, and after a pass the next one starts. */
static const char *expert_done(Run *r, Turn *t, const char *before, int changed) {
    char *after = results(r->root, r->expert);
    int none = !strcmp(after, "[]"), same = !strcmp(before, after) && !t->own->child && !changed;
    free(after);
    if (none || same) return none ? "nothing" : "talk";
    expert_diff(r->root, r->expert, json_get(r->chat, "was"));
    Json *e = expert_load(r->root, r->expert), *c = json_obj();
    Buf why = { 0 }, notes = { 0 };
    expert_checked(r->root, r->expert, -1, "", ""); /* what was said of the old results no longer holds */
    int v = turn_check(t, e, &why, &notes);
    if (v >= 0) expert_checked(r->root, r->expert, v, why.s ? why.s : "", notes.s ? notes.s : "");
    const char *result = v < 0 ? "person" : v ? "pass" : "fail";
    json_set_str(c, "result", result); json_set_str(c, "by", v < 0 ? "person" : json_str(e, "by", ""));
    json_set_str(c, "check", json_str(e, "check", "")); json_set_str(c, "why", why.s ? why.s : ""); json_set_str(c, "notes", notes.s ? notes.s : "");
    json_set(c, "made", json_copy(json_get(e, "made")));
    if (json_get(e, "back")) json_set_str(c, "back", json_str(e, "back", ""));
    Json *m = last_message(r->chat);
    if (m) json_set(m, "check", json_copy(c));
    on_event(r, "check", c);
    json_free(e); json_free(c); buf_free(&why); buf_free(&notes);
    return result;
}

static void *run_thread(void *arg) {
    Run *r = arg;
    const char *effort = json_str(r->in, "think", ""), *result;
    int think = !strcmp(effort, "long") ? 2 : !strcmp(effort, "short") ? 1 : 0;
    Json *expert = *r->expert ? expert_load(r->root, r->expert) : NULL;
    char *before = expert ? results(r->root, r->expert) : NULL;
    long long since = 0;
    Json *lines = expert ? log_read(r->project, 400) : NULL;
    for (const Json *l = lines ? lines->child : NULL; l; l = l->next) if (!strcmp(json_str(l, "kind", ""), "expert") && !strcmp(json_str(l, "expert", ""), r->expert)) since = (long long)json_num(l, "t", 0);
    json_free(lines);
    Before *files = expert ? expert_before(r->root, r->expert) : NULL;
    Turn t = { .engine = &cfg.engine, .root = r->root, .kept = r->own, .data = cfg.data, .chat_id = r->chat_id, .code = !r->quick, .online = json_true(r->in, "online"), .expert = expert, .since = since, .extra = json_true(r->in, "guide") ? set_guide_start : NULL, .files = json_get(r->in, "files"), .think = think, .auto_edit = json_true(r->in, "auto_edit"),
               .stop = &r->stop, .user = r, .step = on_step, .event = on_event, .approve = on_approve, .try = on_try };
    int ok = turn_run(&t, json_get(r->chat, "messages"), json_str(r->in, "text", ""), json_get(r->in, "pictures"));
    free(t.page); free(t.made); free(t.best); free(t.lacks); free(t.called); free(t.opened);
    if (expert && !json_get(r->chat, "was")) json_set(r->chat, "was", json_obj()); /* what it changed in all of this chat */
    int changed = expert && expert_changed(r->root, r->expert, files, json_get(r->chat, "was"));
    result = r->stop ? "stopped" : !ok ? "error" : expert ? expert_done(r, &t, before, changed) : "ok";
    Json *o = json_obj();
    if (!chat_save(r->chat, time(NULL))) { json_set_str(o, "text", "This chat could not be saved. Is the disk full?"); on_event(r, "error", o); }

    Json *l = json_obj();
    json_set_num(l, "t", (double)now_s()); json_set_str(l, "project", r->project); json_set_str(l, "chat", r->chat_id);
    json_set_str(l, "kind", expert ? "expert" : r->quick ? "chat" : "code");
    if (expert) json_set_str(l, "expert", r->expert);
    json_set_num(l, "ms", (double)(now_ms() - r->began - r->idle)); json_set_num(l, "steps", r->steps);
    json_set_num(l, "read", r->read); json_set_num(l, "read_ms", r->read_ms);
    json_set_num(l, "wrote", r->wrote); json_set_num(l, "write_ms", r->write_ms);
    json_set_str(l, "result", result);
    log_add(l);
    json_free(l);

    Json *next = !strcmp(result, "pass") ? next_expert(r->chat, r->root) : NULL;
    if (next) on_event(r, "next", next);
    json_free(next); json_free(expert); json_free(t.own); json_free(t.copies); free(before);
    json_set_str(o, "id", r->chat_id);
    pthread_mutex_lock(&run_lock);
    json_set_num(o, "ms", (double)(now_ms() - r->began - r->idle)); json_set_num(o, "steps", r->steps);
    json_set_num(o, "read", r->read); json_set_num(o, "read_ms", r->read_ms);
    json_set_num(o, "wrote", r->wrote); json_set_num(o, "write_ms", r->write_ms);
    pthread_mutex_unlock(&run_lock);
    on_event(r, "done", o);
    json_free(o);
    json_free(r->chat); r->chat = NULL;
    run_done(r);
    return NULL;
}

/* Sends a task's events, from the first one, until it is done or the browser
 * looks at something else. The task goes on either way. */
static int gone(int fd) {
    char c;
    ssize_t n = recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
    return n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
}
static void run_stream(int fd, Run *r, int late) { /* the caller has counted itself in readers */
    Buf h = { 0 };
    size_t at = 0;
    buf_fmt(&h, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n%s\r\n", SAFE);
    int ok = put(fd, h.s, h.n);
    buf_free(&h);
    while (ok) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 2;
        int quiet = 0;
        pthread_mutex_lock(&run_lock);
        while (!quiet && at == r->log.n && !r->done) quiet = pthread_cond_timedwait(&run_cond, &run_lock, &ts) != 0;
        size_t n = r->log.n - at;
        char *part = n ? xmalloc(n) : NULL;
        if (n) memcpy(part, r->log.s + at, n);
        pthread_mutex_unlock(&run_lock);
        if (quiet && !n) { ok = !gone(fd) && put(fd, ":\n\n", 3); continue; } /* a sign of life. Firefox closes what stays silent for 5 seconds after a network came or went, as when Docker starts something */
        if (!n) break;
        ok = ok && put(fd, part, n);
        free(part);
        at += n;
        if (late) { static const char LIVE[] = "data: {\"type\":\"live\",\"data\":{}}\n\n"; ok = ok && put(fd, LIVE, sizeof LIVE - 1); late = 0; } /* what follows happens now */
    }
    pthread_mutex_lock(&run_lock);
    r->readers--;
    pthread_mutex_unlock(&run_lock);
}

/* Starts a task for a message. in is what the browser sent, and is taken over;
 * the caller counts as a reader. NULL, a status and the reason if it cannot start. */
static Run *run_begin(Json *in, int *code, Buf *why) {
    const char *text = json_str(in, "text", ""), *id = json_str(in, "chat", ""), *dir = json_str(in, "expert", ""), *project = json_str(in, "project", "");
    Json *chat = NULL, *expert = NULL;
    char *root = NULL, *own = NULL;
    Run *run = NULL;
    int empty = !text[strspn(text, " \t\r\n")];
    #define NO(status, words) do { *code = status; if (!why->n) buf_str(why, words); goto no; } while (0)
    if (empty && (*id || !*dir)) NO(400, "Type a message first.");
    if (*id && !id_ok(id)) NO(404, "That chat no longer exists.");
    if (!(run = run_new(id))) NO(409, "Fred is still busy in this chat.");
    if (*id && !(chat = chat_load(id))) NO(404, "That chat no longer exists.");
    if (chat) { if (*json_str(chat, "project", "")) project = json_str(chat, "project", ""); dir = json_str(chat, "expert", ""); }
    int quick = !*dir && strcmp(json_str(in, "mode", "chat"), "code") != 0; /* a project is for code. Anything else has its chat and the files in that */
    own = chat_folder(run->chat_id);
    if (quick) project = "";
    if (!(root = quick ? xstrdup(own) : project_root(project))) NO(404, "That project no longer exists.");
    if (*dir && !(expert = expert_load(root, dir))) { if (!chat) NO(404, "That expert is no longer there."); dir = ""; } /* its chat goes on as any other */
    const char *name = strrchr(dir, '/') ? strrchr(dir, '/') + 1 : dir;
    if (expert && !chat && json_get(expert, "needs")->child) { buf_fmt(why, "%s cannot start yet. It needs %s, which is not there.", name, json_get(expert, "needs")->child->str); NO(409, ""); }
    if (expert_busy(project, dir, run)) { buf_fmt(why, "%s is already at work.", name); NO(409, ""); }
    int fresh = !chat;
    if (fresh) { chat = json_obj(); json_set_str(chat, "id", run->chat_id); }
    Json *said = json_get(chat, "messages");
    if (!said || !said->child) { /* one that was only made to put files in is named by its first message, too */
        Buf t = { 0 };
        text += strspn(text, " \t\r\n");
        buf_fmt(&t, "%s%s%.*s", name, *name && !empty ? ": " : "", (int)strcspn(text, "\n"), text);
        t.s[utf8_cut(t.s, 60)] = 0;
        json_set_str(chat, "title", *t.s ? t.s : "Untitled");
        buf_free(&t);
    }
    json_set_str(chat, "mode", quick ? "chat" : "code"); /* it opens again the way it was left */
    if (!quick) { char *p = xstrdup(project); json_set_str(chat, "project", p); free(p); project = json_str(chat, "project", ""); } /* project may be the very string that is replaced */
    if (fresh) {
        if (*dir) json_set_str(chat, "expert", dir);
        if (*dir && json_true(in, "row")) { /* the same goes for those that follow */
            Json *row = json_obj();
            static const char *const KEEP[] = { "text", "think", "online", "auto_edit" };
            for (int i = 0; i < 4; i++) if (json_get(in, KEEP[i])) json_set(row, KEEP[i], json_copy(json_get(in, KEEP[i])));
            json_set(chat, "row", row);
        }
        json_set(chat, "messages", json_arr());
    }
    Json *msgs = json_get(chat, "messages");
    if (!msgs || msgs->type != J_ARR) json_set(chat, "messages", json_arr());
    if (!msgs || !msgs->child) chat_save(chat, time(NULL)); /* in the list from the start, by its name */
    make_dirs(own);
    Buf before = { 0 }, shown = { 0 };
    json_write(&before, chat);
    if (empty) buf_fmt(&shown, "Run %s", name); else buf_str(&shown, json_str(in, "text", ""));
    Json *o = json_obj(), *u = json_obj(), *p = json_get(in, "pictures");
    json_set_str(o, "id", run->chat_id); json_set_str(o, "run", run->id); json_set_str(o, "title", json_str(chat, "title", "")); json_set_str(o, "expert", dir);
    json_set_str(u, "text", shown.s); json_set(u, "pictures", p && p->type == J_ARR ? json_copy(p) : json_arr());
    pthread_mutex_lock(&run_lock);
    run->title = xstrdup(json_str(chat, "title", ""));
    run->before = buf_take(&before);
    run->quick = quick;
    run->root = root; root = NULL;
    run->own = own; own = NULL;
    run->in = in; in = NULL;
    run->chat = chat; chat = NULL;
    run_log(run, "chat", o); run_log(run, "user", u);
    pthread_mutex_unlock(&run_lock);
    json_free(o); json_free(u); json_free(expert); buf_free(&shown);
    expert = NULL;
    pthread_t t;
    if (pthread_create(&t, &thread_attr, run_thread, run)) NO(500, "Too much is going on. Try again in a moment.");
    return run;
    #undef NO
no:
    if (run) { run_done(run); run_leave(run); }
    json_free(in); json_free(chat); json_free(expert); free(root); free(own);
    return NULL;
}
static void handle_send(Req *r) {
    Buf why = { 0 };
    int code = 400;
    Run *run = run_begin(json_parse(r->body), &code, &why);
    if (run) run_stream(r->fd, run, 0); else fail(r->fd, code, why.s);
    buf_free(&why);
}
static void handle_run(Req *r) { /* joins a task that is under way */
    char *id = param(r, "id");
    pthread_mutex_lock(&run_lock);
    Run *x = runs;
    while (x && strcmp(x->id, id)) x = x->next;
    if (x && !x->log.n) x = NULL;
    if (x) x->readers++;
    pthread_mutex_unlock(&run_lock);
    free(id);
    if (x) run_stream(r->fd, x, 1); else fail(r->fd, 404, "That is no longer running.");
}
static void handle_stop(Req *r) { /* one task, or all if none is named */
    Json *in = json_parse(r->body);
    const char *id = json_str(in, "run", "");
    pthread_mutex_lock(&run_lock);
    for (Run *x = runs; x; x = x->next) if (!*id || !strcmp(x->id, id)) x->stop = 1;
    pthread_cond_broadcast(&run_cond);
    pthread_mutex_unlock(&run_lock);
    json_free(in);
    done(r->fd);
}
static void handle_tried(Req *r) { /* what a browser says of a page it was to try */
    Json *in = json_parse(r->body);
    const char *id = json_str(in, "id", "");
    pthread_mutex_lock(&run_lock);
    for (Run *x = runs; x; x = x->next) if (*id && !strcmp(x->try_id, id) && !x->tried) { x->tried = xstrdup(json_str(in, "wrong", "")); free(x->says); x->says = xstrdup(json_str(in, "says", "")); }
    pthread_cond_broadcast(&run_cond);
    pthread_mutex_unlock(&run_lock);
    done(r->fd);
    json_free(in);
}
static void handle_approve(Req *r) {
    Json *in = json_parse(r->body);
    const char *id = json_str(in, "id", "");
    int match = 0;
    pthread_mutex_lock(&run_lock);
    for (Run *x = runs; x; x = x->next) if (*id && !strcmp(x->ask_id, id) && !x->ask_answer) { x->ask_answer = json_true(in, "allow") ? 1 : 2; match = 1; }
    pthread_cond_broadcast(&run_cond);
    pthread_mutex_unlock(&run_lock);
    if (match) done(r->fd); else fail(r->fd, 409, "That request is no longer waiting.");
    json_free(in);
}
static void handle_chat(Req *r) {
    char *id = param(r, "id"), *before = NULL, run[17] = "";
    int get = !strcmp(r->method, "GET");
    pthread_mutex_lock(&run_lock);
    Run *x = run_of_chat(id);
    if (x && x->before) { before = xstrdup(x->before); strcpy(run, x->id); }
    pthread_mutex_unlock(&run_lock);
    if (get) {
        Json *c = before ? json_parse(before) : chat_load(id);
        if (c) {
            json_set_num(c, "used", chat_tokens(json_get(c, "messages")));
            json_set(c, "was", json_parse("null")); /* only for the diff, and it may be long */
            if (*run) json_set_str(c, "run", run);
            reply_json(r->fd, 200, c);
        } else fail(r->fd, 404, "No such chat.");
        json_free(c);
    } else if (!strcmp(r->method, "DELETE") && id_ok(id)) {
        char *f = chat_file(id), *dir = chat_folder(id);
        if (x) fail(r->fd, 409, "Fred is busy in that chat. Stop him first.");
        else if (unlink(f)) fail(r->fd, 404, "No such chat."); else { folder_remove(dir); done(r->fd); } /* its files are its own, so they go with it */
        free(f); free(dir);
    } else fail(r->fd, 400, "Unknown request.");
    free(before); free(id);
}
/* Deletes a project: its files and, with chats=1, the chats about it. Otherwise those go on as ordinary ones, each with the
 * files that are its own. It is out of the way at once, as a whole, and then taken apart. */
static void handle_project(Req *r) {
    char *pn = param(r, "project"), *all = param(r, "chats"), *root = project_root(pn);
    Buf gone = { 0 }, d = { 0 };
    buf_fmt(&gone, "%s/projects/" LEAVING "XXXXXX", cfg.data);
    int busy = 0, why = 0;
    if (!root) { fail(r->fd, 404, "No such project."); goto end; }
    pthread_mutex_lock(&run_lock); /* so that nothing begins in it meanwhile. One without a folder is just beginning */
    for (Run *x = runs; x; x = x->next) busy |= !x->done && (!x->root || !strcmp(x->root, root));
    if (!busy && (!mkdtemp(gone.s) || rename(root, gone.s))) { why = errno; rmdir(gone.s); }
    pthread_mutex_unlock(&run_lock);
    if (busy || why) { fail(r->fd, busy ? 409 : 500, busy ? "Fred is at work in that project. Wait for him, or stop him first." : strerror(why)); goto end; }
    int n;
    buf_fmt(&d, "%s/chats", cfg.data);
    char **v = dir_names(d.s, &n);
    for (int i = 0; i < n; i++) {
        char *dot = strstr(v[i], ".json");
        if (dot && !dot[5]) *dot = 0;
        Json *c = dot ? chat_load(v[i]) : NULL;
        pthread_mutex_lock(&run_lock);
        int now = run_of_chat(v[i]) != NULL; /* it went on in Chat mode, and he is answering there */
        pthread_mutex_unlock(&run_lock);
        if (c && !now && !strcmp(json_str(c, "project", ""), pn)) {
            char *f = chat_file(v[i]), *own = chat_folder(v[i]);
            if (*all && !strcmp(json_str(c, "mode", ""), "code")) { unlink(f); folder_remove(own); }
            else { json_drop(c, "project"); json_drop(c, "expert"); json_drop(c, "row"); json_set_str(c, "mode", "chat"); chat_save(c, atoll(json_str(c, "updated", "0"))); }
            free(f); free(own);
        }
        json_free(c); free(v[i]);
    }
    free(v);
    log_forget(pn);
    some_project(0);
    Json *o = json_obj();
    if (!folder_remove(gone.s)) json_set_str(o, "left", gone.s); /* files of another user, say */
    reply_json(r->fd, 200, o);
    json_free(o);
end:
    free(pn); free(all); free(root); buf_free(&gone); buf_free(&d);
}
/* A picture he showed whose file is gone: fetched once more from the address he had it from. */
static void handle_again(Req *r) {
    Json *in = json_parse(r->body), *c = NULL, *args = NULL;
    const char *id = json_str(in, "chat", ""), *path = json_str(in, "path", ""), *from = "", *why = NULL;
    Buf got = { 0 };
    if (id_ok(id)) c = chat_load(id);
    const Json *call = NULL;
    for (const Json *m = c ? json_get(c, "messages")->child : NULL; m && !args; m = m->next) {
        if (json_get(m, "tool_calls")) call = json_get(m, "tool_calls")->child;
        const Json *p = json_true(m, "shown") && json_get(m, "images") ? json_get(m, "images")->child : NULL;
        if (!p || !p->str || strcmp(p->str, path)) continue;
        const Json *k = call;
        while (k && strcmp(json_str(k, "id", ""), json_str(m, "tool_call_id", ""))) k = k->next;
        args = json_parse(json_str(m, "args", json_str(json_get(k, "function"), "arguments", "{}")));
    }
    from = json_str(args, "path", "");
    char *own = chat_folder(id), *full = NULL;
    if (strncmp(from, "http://", 7) && strncmp(from, "https://", 8)) fail(r->fd, 404, "It did not come from the web.");
    else if (web_get(from, NULL, 24u << 20, NULL, &got, &why) != 200) fail(r->fd, 400, why ? why : "It is no longer there.");
    else if (!picture_type(got.s, got.n)) fail(r->fd, 400, "What is there now is not a picture.");
    else if (!make_dirs(own) || !(full = project_path(own, path, 1)) || !file_write(full, got.s, got.n)) fail(r->fd, 500, "It could not be saved. Is the disk full?");
    else done(r->fd);
    free(own); free(full); buf_free(&got); json_free(args); json_free(c); json_free(in);
}
/* A chat with nothing said in it yet, so that files have one to go into. */
static void handle_new_chat(Req *r) {
    Json *in = json_parse(r->body), *c = json_obj(), *o = json_obj();
    const char *t = json_str(in, "title", ""), *project = json_str(in, "project", "");
    char id[17], *title, *root = project_root(project);
    int code = !strcmp(json_str(in, "mode", "chat"), "code");
    t += strspn(t, " \t\r\n");
    title = xstrndup(t, strcspn(t, "\n"));
    title[utf8_cut(title, 60)] = 0;
    random_hex(id, 8);
    json_set_str(c, "id", id); json_set_str(c, "title", *title ? title : "Untitled"); json_set_str(c, "mode", code ? "code" : "chat");
    if (code && root) json_set_str(c, "project", project);
    json_set(c, "messages", json_arr());
    json_set_str(o, "id", id);
    if (code && !root) fail(r->fd, 404, "No such project.");
    else if (chat_save(c, time(NULL))) reply_json(r->fd, 200, o);
    else fail(r->fd, 500, "This chat could not be saved. Is the disk full?");
    free(title); free(root); json_free(in); json_free(c); json_free(o);
}

/* The ready-made visuals: the list of them, or one of them put into a chat, as if the user had asked and Fred had shown it. */
static void handle_ready(Req *r) {
    if (!strcmp(r->method, "GET")) {
        int n;
        const Ready *v = ready_all(&n);
        Json *all = json_arr();
        for (int i = 0; i < n; i++) {
            Json *o = json_obj();
            json_set_str(o, "name", v[i].name); json_set_str(o, "title", v[i].title); json_set_str(o, "group", v[i].group); json_set_str(o, "about", v[i].about); json_set_str(o, "also", v[i].also);
            json_push(all, o);
        }
        reply_json(r->fd, 200, all);
        json_free(all);
        return;
    }
    Json *in = json_parse(r->body);
    const char *id = json_str(in, "chat", "");
    const Ready *v = ready_named(json_str(in, "name", ""));
    Run *run = id_ok(id) ? run_new(id) : NULL; /* so that nothing else writes to this chat meanwhile */
    Json *c = run ? chat_load(id) : NULL;
    char *own = chat_folder(id), *name = NULL;
    if (!v) fail(r->fd, 404, "There is no such visual.");
    else if (id_ok(id) && !run) fail(r->fd, 409, "Fred is still busy in this chat.");
    else if (!c) fail(r->fd, 404, "That chat no longer exists.");
    else if (!make_dirs(own) || !(name = ready_put(v, NULL, own))) fail(r->fd, 500, "It could not be saved. Is the disk full?");
    else {
        Json *m = json_get(c, "messages"), *ask = json_obj(), *call = ready_call(v, NULL), *shown = json_obj(), *paths = json_arr(), *titles = json_arr(), *say = json_obj(), *o = json_obj();
        if (!m || m->type != J_ARR) { m = json_arr(); json_set(c, "messages", m); }
        Buf b = { 0 };
        buf_fmt(&b, "Show me: %s", v->title);
        json_set_str(ask, "role", "user"); json_set_str(ask, "content", b.s);
        json_set_str(o, "asked", b.s);
        b.n = 0;
        buf_fmt(&b, "It is in the chat now, as %s, for the user to take hold of: %s.", name, v->title);
        json_set_str(shown, "role", "tool"); json_set_str(shown, "tool_call_id", json_str(json_get(call, "tool_calls")->child, "id", "")); json_set_str(shown, "content", b.s);
        json_push(paths, json_new_str(name)); json_push(titles, json_new_str(v->title));
        json_set(shown, "visuals", paths); json_set(shown, "titles", titles);
        json_set_str(say, "role", "assistant"); json_set_str(say, "content", v->about);
        json_push(m, ask); json_push(m, call); json_push(m, shown); json_push(m, say);
        json_set_str(o, "path", name); json_set_str(o, "title", v->title); json_set_str(o, "text", v->about);
        if (chat_save(c, time(NULL))) reply_json(r->fd, 200, o); else fail(r->fd, 500, "This chat could not be saved. Is the disk full?");
        json_free(o); buf_free(&b);
    }
    if (run) { run_done(run); run_leave(run); }
    free(own); free(name); json_free(c); json_free(in);
}

/* The list needs three facts from each chat. They are remembered, because
 * there may be hundreds of chats and some are large. */
typedef struct { char id[17]; struct timespec changed; off_t size; Json *facts; } Known;
static void get_chats(int fd) {
    static Known *known;
    static int nknown;
    static pthread_mutex_t list_lock = PTHREAD_MUTEX_INITIALIZER;
    Buf d = { 0 }; int n, k = 0, old = 0;
    buf_fmt(&d, "%s/chats", cfg.data);
    char **v = dir_names(d.s, &n);
    Item *it = xmalloc((size_t)(n + 1) * sizeof *it);
    Known *now = xmalloc((size_t)(n + 1) * sizeof *now);
    pthread_mutex_lock(&list_lock);
    for (int i = 0; i < n; i++) { /* both lists are in order of id */
        struct stat st;
        v[i][strcspn(v[i], ".")] = 0;
        if (!id_ok(v[i]) || (k && !strcmp(now[k - 1].id, v[i]))) { free(v[i]); continue; }
        char *f = chat_file(v[i]);
        int there = !stat(f, &st);
        free(f);
        while (old < nknown && strcmp(known[old].id, v[i]) < 0) json_free(known[old++].facts);
        Json *facts = NULL;
        if (old < nknown && !strcmp(known[old].id, v[i])) {
            Known *w = &known[old++];
            if (there && w->size == st.st_size && w->changed.tv_sec == st.st_mtim.tv_sec && w->changed.tv_nsec == st.st_mtim.tv_nsec) facts = w->facts;
            else json_free(w->facts);
        }
        Json *c = there && !facts ? chat_load(v[i]) : NULL;
        if (c) {
            facts = json_obj();
            json_set_str(facts, "id", v[i]);
            json_set_str(facts, "title", json_str(c, "title", "Untitled"));
            if (!strcmp(json_str(c, "mode", ""), "code")) json_set_str(facts, "project", json_str(c, "project", ""));
            facts->num = (double)atoll(json_str(c, "updated", "0"));
            json_free(c);
        }
        if (facts) {
            strcpy(now[k].id, v[i]); now[k].changed = st.st_mtim; now[k].size = st.st_size; now[k].facts = facts;
            it[k].t = (long long)facts->num; it[k++].j = json_copy(facts);
        }
        free(v[i]);
    }
    while (old < nknown) json_free(known[old++].facts);
    free(known); known = now; nknown = k;
    pthread_mutex_unlock(&list_lock);
    if (k) qsort(it, (size_t)k, sizeof *it, newest);
    pthread_mutex_lock(&run_lock); /* what Fred is doing in them */
    for (Run *x = runs; x; x = x->next) if (!x->done) for (int i = 0; i < k; i++) if (!strcmp(json_str(it[i].j, "id", ""), x->chat_id)) {
        json_set_str(it[i].j, "state", x->ask_id[0] ? "asking" : x->waiting ? "waiting" : "working"); json_set_str(it[i].j, "run", x->id);
    }
    pthread_mutex_unlock(&run_lock);
    Json *a = json_arr(), **tail = &a->child;
    for (int i = 0; i < k; i++) { *tail = it[i].j; tail = &it[i].j->next; }
    reply_json(fd, 200, a);
    json_free(a); free(it); free(v); buf_free(&d);
}

/* A chat from another assistant, already read by the browser (ui/import.js). */
static void handle_import(Req *r) {
    Json *in = json_parse(r->body), *msgs = json_arr(), **tail = &msgs->child, *list = json_get(in, "messages");
    const char *id = json_str(in, "id", "");
    char *file = NULL;
    int asked = 0;
    for (const Json *m = list && list->type == J_ARR ? list->child : NULL; m; m = m->next) {
        const char *role = json_str(m, "role", ""), *text = json_str(m, "content", "");
        int user = !strcmp(role, "user");
        if ((!user && strcmp(role, "assistant")) || !*text) continue;
        Json *o = json_obj();
        json_set_str(o, "role", role);
        json_set_str(o, "content", text);
        const char *show = json_str(m, "display", ""), *think = json_str(m, "thinking", "");
        if (user && *show) json_set_str(o, "display", show);
        if (!user && *think) json_set_str(o, "thinking", think);
        asked += user;
        *tail = o; tail = &o->next;
    }
    if (!id_ok(id) || !asked) fail(r->fd, 400, "There is no conversation in that.");
    else if (!access(file = chat_file(id), F_OK)) fail(r->fd, 409, "That chat is already here.");
    else {
        Json *c = json_obj();
        const char *t = json_str(in, "title", "");
        char *title = xstrndup(t, utf8_cut(t, 120));
        json_set_str(c, "id", id);
        json_set_str(c, "title", *title ? title : "Untitled");
        json_set_str(c, "mode", "chat");
        json_set_str(c, "source", json_str(in, "source", "another assistant"));
        json_set(c, "messages", msgs); msgs = NULL;
        free(title);
        double when = json_num(in, "updated", 0), now = (double)time(NULL);
        if (chat_save(c, (long long)(when > 0 && when < now ? when : now))) done(r->fd);
        else fail(r->fd, 500, "This chat could not be saved. Is the disk full?");
        json_free(c);
    }
    free(file); json_free(msgs); json_free(in);
}

/* ---- the architecture page ---- */
static void get_map(Req *r) { /* how the project is built, how its experts are doing, and how they did before */
    char *pn = param(r, "project"), *only = param(r, "live"), *root = project_root(pn); /* live: only what they are doing now */
    if (!root) fail(r->fd, 404, "No such project.");
    else {
        Json *m, *live = json_arr();
        pthread_mutex_lock(&run_lock); /* first: one that ends meanwhile is in both lists then, not in neither */
        for (Run *x = runs; x; x = x->next) if (!x->done && x->expert && *x->expert && !strcmp(x->project, pn)) {
            Json *o = json_obj();
            json_set_str(o, "expert", x->expert); json_set_str(o, "chat", x->chat_id); json_set_str(o, "run", x->id);
            json_set_str(o, "state", x->ask_id[0] ? "asking" : x->waiting ? "waiting" : "working");
            json_set_num(o, "ms", (double)(now_ms() - x->began - x->idle)); json_set_str(o, "stage", x->stage);
            if (x->tool) json_set(o, "tool", json_copy(x->tool));
            json_push(live, o);
        }
        pthread_mutex_unlock(&run_lock);
        m = *only ? json_obj() : experts_map(root);
        json_set(m, "live", live);
        if (!*only) {
            Json *lines = log_read(pn, 400);
            for (Json **at = &lines->child; *at; ) { /* a project is for code. Before that was so, chats were counted here too */
                Json *l = *at;
                if (strcmp(json_str(l, "kind", ""), "chat")) { at = &l->next; continue; }
                *at = l->next; l->next = NULL; json_free(l);
            }
            for (Json *l = lines->child; l; l = l->next) {
                char *f = chat_file(json_str(l, "chat", ""));
                if (access(f, F_OK)) json_set(l, "gone", json_parse("true")); /* its chat was deleted */
                free(f);
            }
            json_set(m, "runs", lines);
        }
        reply_json(r->fd, 200, m);
        json_free(m);
    }
    free(pn); free(only); free(root);
}
/* The older engine answers elsewhere and with other names. Both become the one shape the page reads. */
static Json *old_state(void) {
    char *a = engine_get(&cfg.engine, "/tarkh/telemetry");
    Json *x = a ? json_parse(a) : NULL;
    free(a);
    if (!x) return NULL;
    Json *o = json_obj();
    json_set_num(o, "writes_per_second", json_num(x, "last_tg_tps", 0));
    json_set_num(o, "reads_per_second", json_num(x, "last_pp_tps", 0));
    json_set_num(o, "memory_bytes", json_num(x, "rss_mib", 0) * 1048576.0);
    json_set_num(o, "memory_all", json_num(x, "mem_total_mib", 0) * 1048576.0);
    json_set_num(o, "context", json_num(x, "max_ctx", 0));
    json_set_num(o, "chat_tokens", json_num(x, "kv_used", 0));
    json_set_num(o, "heat", json_num(x, "temp_c", 0));
    json_set_num(o, "threads", json_num(x, "threads", 0));
    json_set_num(o, "guessed", json_num(x, "spec_drafted", 0)); json_set_num(o, "guessed_right", json_num(x, "spec_accepted", 0));
    if (json_true(x, "thermal_throttled")) json_set(o, "too_hot", json_parse("true"));
    json_set_str(o, "engine", "Tarkh");
    json_free(x);
    return o;
}
static void get_model(int fd) { /* what the engine says about itself, and how it did so far */
    char *a = engine_get(&cfg.engine, "/state"), *b = engine_get(&cfg.engine, "/experts");
    Json *o = json_obj(), *x = a ? json_parse(a) : NULL, *y = b ? json_parse(b) : NULL;
    if (x && !*json_str(x, "engine", "")) { json_free(x); x = NULL; } /* some other engine answered /state */
    if (!x) { x = old_state(); if (!y) { free(b); b = engine_get(&cfg.engine, "/tarkh/experts"); y = b ? json_parse(b) : NULL; } }
    json_set(o, "engine", x ? x : json_parse("null")); json_set(o, "experts", y ? y : json_parse("null"));
    json_set(o, "runs", log_read(NULL, 400));
    pthread_mutex_lock(&run_lock);
    json_set(o, "busy", json_parse(holder ? "true" : "false"));
    pthread_mutex_unlock(&run_lock);
    reply_json(fd, 200, o);
    json_free(o); free(a); free(b);
}
static void handle_experts(Req *r) { /* makes some, adds one, or clears the table for a new start */
    Json *in = json_parse(r->body), *o = json_obj();
    char *root = project_root(json_str(in, "project", "")), *dir = NULL;
    const char *set = json_str(in, "set", ""), *why = "";
    Buf where = { 0 };
    int ok = 0;
    if (!root) why = "No such project.";
    else if (json_true(in, "fresh")) {
        if (expert_busy(json_str(in, "project", ""), "", NULL)) why = "An expert is at work. Wait for it, or stop it first."; else ok = experts_fresh(root, &where, &why);
        json_set_str(o, "moved", where.s ? where.s : "");
    } else if (*set) ok = experts_make(root, set, &why);
    else if ((dir = expert_new(root, json_str(in, "name", ""), json_str(in, "job", ""), &why))) { ok = 1; json_set_str(o, "path", dir); }
    if (ok) reply_json(r->fd, 200, o); else fail(r->fd, 400, why);
    buf_free(&where); free(dir); free(root); json_free(in); json_free(o);
}
static void handle_check(Req *r) { /* the user has looked at an expert's results */
    Json *in = json_parse(r->body), *o = json_obj(), *next;
    const char *project = json_str(in, "project", ""), *dir = json_str(in, "expert", ""), *why = json_str(in, "why", ""), *id = json_str(in, "chat", "");
    char *root = project_root(project);
    Json *e = root && *dir ? expert_load(root, dir) : NULL, *chat = NULL;
    int pass = json_true(in, "pass");
    if (!e) fail(r->fd, 404, "That expert is no longer there.");
    else if (expert_busy(project, dir, NULL)) fail(r->fd, 409, "It is still at work.");
    else if (!json_get(e, "made")->child) fail(r->fd, 409, "There are no results to check yet.");
    else if (!expert_checked(root, dir, pass, *why ? why : "it is not what was wanted", "")) fail(r->fd, 500, "That could not be written down. Is the disk full?");
    else {
        Json *l = json_obj();
        json_set_num(l, "t", (double)time(NULL)); json_set_str(l, "project", project); json_set_str(l, "chat", id);
        json_set_str(l, "kind", "verdict"); json_set_str(l, "expert", dir); json_set_str(l, "result", pass ? "pass" : "fail");
        log_add(l);
        json_free(l);
        chat = chat_load(id);
        if (chat && strcmp(json_str(chat, "expert", ""), dir)) { json_free(chat); chat = NULL; }
        Json *c = NULL;
        for (Json *m = chat ? json_get(chat, "messages")->child : NULL; m; m = m->next) if (json_get(m, "check")) c = json_get(m, "check");
        if (c) {
            json_set_str(c, "result", pass ? "pass" : "fail"); json_set_str(c, "by", "person"); json_set_str(c, "why", pass ? "" : why);
            chat_save(chat, atoll(json_str(chat, "updated", "0")));
        }
        if (pass && chat && (next = next_expert(chat, root))) json_set(o, "next", next);
        reply_json(r->fd, 200, o);
    }
    json_free(in); json_free(o); json_free(e); json_free(chat); free(root);
}

/* ---- settings that can be changed in the browser ---- */
static char *settings_file(void) { Buf b = { 0 }; buf_fmt(&b, "%s/settings.json", cfg.data); return buf_take(&b); }
static int as_context(double n) { return n <= 0 ? 0 : n < MIN_CTX ? MIN_CTX : n > 1 << 30 ? 1 << 30 : (int)n; }
static void settings_load(void) {
    char *f = settings_file(), *s = file_read(f, 65536, NULL);
    Json *j = s ? json_parse(s) : NULL;
    cfg.engine.want = as_context(json_num(j, "context", 0));
    cfg.engine.whole = !strcmp(json_str(j, "long_chats", ""), "whole");
    json_free(j); free(s); free(f);
}
static Json *settings(void) {
    Json *o = json_obj();
    json_set_num(o, "context", cfg.engine.want);
    json_set_str(o, "long_chats", cfg.engine.whole ? "whole" : "short");
    return o;
}
static void handle_settings(Req *r) { /* changes those that are sent; they count from the next message on */
    Json *in = json_parse(r->body), *n = json_get(in, "context"), *l = json_get(in, "long_chats");
    const char *how = json_str(in, "long_chats", "");
    if (n && n->type != J_NUM) fail(r->fd, 400, "The context must be a number of tokens.");
    else if (l && strcmp(how, "whole") && strcmp(how, "short")) fail(r->fd, 400, "A long chat can be read whole or in a short version.");
    else if (!n && !l) fail(r->fd, 400, "There is no such setting.");
    else {
        Buf b = { 0 };
        char *f = settings_file();
        pthread_mutex_lock(&file_lock);
        if (n) cfg.engine.want = as_context(n->num);
        if (l) cfg.engine.whole = !strcmp(how, "whole");
        Json *o = settings();
        json_write(&b, o);
        int ok = file_write(f, b.s, b.n);
        pthread_mutex_unlock(&file_lock);
        if (ok) done(r->fd); else fail(r->fd, 500, "The setting could not be saved, so it lasts until Fred stops.");
        json_free(o); buf_free(&b); free(f);
    }
    json_free(in);
}

/* ---- the internet: a search key, and the user's GitHub projects ---- */
static void handle_search_key(Req *r) {
    Json *in = json_parse(r->body);
    const char *k = json_str(in, "key", "");
    Buf f = { 0 }, l = { 0 };
    buf_fmt(&f, "%s/search-key", cfg.data);
    if (!strcmp(r->method, "GET")) { Json *o = json_obj(); json_set(o, "key", json_parse(access(f.s, F_OK) ? "false" : "true")); reply_json(r->fd, 200, o); json_free(o); }
    else if (!*k) { unlink(f.s); done(r->fd); }
    else if (!web_key_ok(k)) fail(r->fd, 400, "That does not look like a search key.");
    else {
        buf_fmt(&l, "X-Subscription-Token: %s\n", k);
        unlink(f.s);
        mode_t old = umask(077);
        int fd = open(f.s, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        umask(old);
        if (fd < 0 || write(fd, l.s, l.n) != (ssize_t)l.n) fail(r->fd, 500, "The key could not be saved."); else done(r->fd);
        if (fd >= 0) close(fd);
    }
    buf_free(&f); buf_free(&l); json_free(in);
}
static void handle_github(Req *r) {
    Json *in = json_parse(r->body);
    const char *why = "";
    int ok = 1;
    if (!strcmp(r->method, "POST")) {
        if (json_true(in, "forget")) github_forget();
        else ok = json_true(in, "gh") ? github_borrow(&why) : github_connect(json_str(in, "token", ""), &why);
    }
    if (ok) { Json *o = github_state(); reply_json(r->fd, 200, o); json_free(o); } else fail(r->fd, 400, why);
    json_free(in);
}
static void get_repos(Req *r) {
    const char *why = "";
    Json *a = github_repos(&why);
    if (a) reply_json(r->fd, 200, a); else fail(r->fd, 400, why);
    json_free(a);
}
/* Makes a project of a repository, or finds the one there is. */
static void handle_open_repo(Req *r) {
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
    Json *in = json_parse(r->body);
    char *repo = github_name(json_str(in, "repo", "")), name[49] = "";
    Buf dir = { 0 }, half = { 0 }, why = { 0 };
    if (!repo) { fail(r->fd, 400, "Give the project as owner/name, or its address on GitHub."); goto end; }
    pthread_mutex_lock(&one);
    int found = 0, free_name = 0;
    for (int i = 0; i < 2 && !found && !free_name; i++) { /* its name, or with the owner if that is taken */
        const char *s = i ? repo : strchr(repo, '/') + 1;
        size_t n = 0;
        for (; *s && n < 48; s++) if (isalnum((unsigned char)*s) || *s == '-' || *s == '_') name[n++] = *s; else if (n) name[n++] = '-';
        name[n] = 0;
        if (!n) continue;
        char *root = project_root(name);
        if (!root) { free_name = 1; break; }
        Json *st = git_state(root);
        found = !strcasecmp(json_str(st, "repo", ""), repo);
        json_free(st); free(root);
    }
    if (!found && !free_name) fail(r->fd, 409, "There is a project with that name already.");
    else {
        int ok = found;
        if (!found) { /* beside its place, so that half a copy is never taken for a project */
            buf_fmt(&dir, "%s/projects/%s", cfg.data, name);
            buf_fmt(&half, "%s/projects/.new-XXXXXX", cfg.data);
            ok = mkdtemp(half.s) && !chmod(half.s, 0755) && github_clone(repo, half.s, &why);
            if (ok && rename(half.s, dir.s)) { ok = 0; buf_str(&why, strerror(errno)); }
            if (!ok) { char *rm[] = { "rm", "-rf", "--", half.s, NULL }; Buf o = { 0 }; run_capture(rm, NULL, 0, 120000, 1024, NULL, &o); buf_free(&o); }
        }
        if (ok) { Json *o = json_obj(); json_set_str(o, "project", name); reply_json(r->fd, 200, o); json_free(o); }
        else fail(r->fd, 400, why.n ? why.s : "The project could not be saved here.");
    }
    pthread_mutex_unlock(&one);
end:
    free(repo); buf_free(&dir); buf_free(&half); buf_free(&why); json_free(in);
}
static void handle_git(Req *r) {
    int get = !strcmp(r->method, "GET");
    Json *in = get ? NULL : json_parse(r->body);
    char *pn = get ? param(r, "project") : xstrdup(json_str(in, "project", "")), *root = project_root(pn);
    Buf o = { 0 };
    if (!root) fail(r->fd, 404, "No such project.");
    else if (get && !strcmp(r->path, "/api/git")) { Json *s = git_state(root); if (!s) s = json_obj(); reply_json(r->fd, 200, s); json_free(s); }
    else if (get) {
        char *path = param(r, "path");
        if (!git_diff(root, *path ? path : NULL, &o)) fail(r->fd, 404, "This project is not from GitHub.");
        else reply(r->fd, 200, "text/plain; charset=utf-8", o.s, o.n, NULL);
        free(path);
    } else {
        int ok = !strcmp(r->path, "/api/git/update") ? git_update(root, &o) : git_save(root, json_str(in, "branch", ""), json_str(in, "message", ""), json_get(in, "files"), NULL, &o);
        if (ok) { Json *j = json_obj(); json_set_str(j, "text", o.s); reply_json(r->fd, 200, j); json_free(j); } else fail(r->fd, 400, o.s ? o.s : "That did not work.");
    }
    buf_free(&o); free(pn); free(root); json_free(in);
}

static void handle_speak(Req *r) {
    Json *in = json_parse(r->body);
    VoiceParams v = voice_fred();
    v.wpm = json_num(in, "rate", v.wpm); v.pitch = json_num(in, "pitch", v.pitch);
    v.inflection = json_num(in, "inflection", v.inflection);
    char *full = voice_plain(json_str(in, "text", ""));
    size_t n = 0;
    if (full) full[utf8_cut(full, 6000)] = 0;
    unsigned char *wav = full ? voice_wav(full, &v, &n) : NULL;
    if (wav) reply(r->fd, 200, "audio/wav", wav, n, NULL); else fail(r->fd, 500, "Out of memory.");
    free(wav); free(full); json_free(in);
}

static void route(Req *r) {
    int get = !strcmp(r->method, "GET"), post = !strcmp(r->method, "POST");
    const char *p = r->path;
    if (!host_ok(r)) { fail(r->fd, 403, "Open Fred at http://localhost instead."); return; }
    if (cfg.token && get && !strcmp(p, "/")) { /* http://pi:8484/?key=... signs this browser in */
        char *k = param(r, "key");
        if (*k && token_ok(k)) {
            Buf h = { 0 };
            buf_fmt(&h, "Set-Cookie: fred=%s; HttpOnly; SameSite=Strict; Path=/; Max-Age=31536000\r\nLocation: /\r\n", cfg.token);
            reply(r->fd, 302, "text/plain", "", 0, h.s);
            buf_free(&h); free(k);
            return;
        }
        free(k);
    }
    if (!signed_in(r)) { fail(r->fd, 401, "Open the address with the key that Fred printed when it started."); return; }
    if (get && !strcmp(p, "/")) { reply(r->fd, 200, "text/html; charset=utf-8", ui_html_start, (size_t)(ui_html_end - ui_html_start), NULL); return; }
    if (get && !strcmp(p, "/style.css")) { reply(r->fd, 200, "text/css; charset=utf-8", ui_css_start, (size_t)(ui_css_end - ui_css_start), NULL); return; }
    if (get && !strcmp(p, "/app.js")) { reply(r->fd, 200, "text/javascript; charset=utf-8", ui_js_start, (size_t)(ui_js_end - ui_js_start), NULL); return; }
    if (get && !strcmp(p, "/import.js")) { reply(r->fd, 200, "text/javascript; charset=utf-8", ui_import_start, (size_t)(ui_import_end - ui_import_start), NULL); return; }
    if (get && !strcmp(p, "/arch.js")) { reply(r->fd, 200, "text/javascript; charset=utf-8", ui_arch_start, (size_t)(ui_arch_end - ui_arch_start), NULL); return; }
    if (!get && !r->ours) { fail(r->fd, 403, "Missing X-Fred header."); return; }

    if (get && !strcmp(p, "/api/status")) {
        char m[128];
        Json *o = json_obj();
        int vision, ctx, most;
        json_set(o, "engine", json_parse(engine_alive(&cfg.engine, m, sizeof m, &vision, &ctx, &most) ? "true" : "false"));
        json_set(o, "vision", json_parse(vision ? "true" : "false"));
        json_set_str(o, "model", m);
        json_set_num(o, "context", ctx);
        json_set_num(o, "context_most", most);
        json_set_num(o, "compact_at", compact_at(ctx));
        reply_json(r->fd, 200, o);
        json_free(o);
    } else if (get && !strcmp(p, "/api/projects")) get_projects(r->fd);
    else if (post && !strcmp(p, "/api/projects")) {
        Json *in = json_parse(r->body);
        const char *n = json_str(in, "name", "");
        Buf d = { 0 };
        buf_fmt(&d, "%s/projects/%s", cfg.data, n);
        if (!name_ok(n)) fail(r->fd, 400, "Use letters, numbers, spaces, - and _ (48 at most).");
        else if (mkdir(d.s, 0755)) fail(r->fd, errno == EEXIST ? 409 : 500, errno == EEXIST ? "That project already exists." : strerror(errno));
        else done(r->fd);
        buf_free(&d); json_free(in);
    } else if (!strcmp(p, "/api/project") && !strcmp(r->method, "DELETE")) handle_project(r);
    else if (get && !strcmp(p, "/api/files")) get_files(r);
    else if (!strcmp(p, "/api/file")) handle_file(r);
    else if (get && !strcmp(p, "/api/visual")) handle_visual(r);
    else if (!strcmp(p, "/api/ready")) handle_ready(r);
    else if (get && !strcmp(p, "/api/chats")) get_chats(r->fd);
    else if (post && !strcmp(p, "/api/chats")) handle_new_chat(r);
    else if (post && !strcmp(p, "/api/again")) handle_again(r);
    else if (!strcmp(p, "/api/chat")) handle_chat(r);
    else if (post && !strcmp(p, "/api/send")) handle_send(r);
    else if (get && !strcmp(p, "/api/map")) get_map(r);
    else if (get && !strcmp(p, "/api/model")) get_model(r->fd);
    else if (post && !strcmp(p, "/api/experts")) handle_experts(r);
    else if (post && !strcmp(p, "/api/check")) handle_check(r);
    else if (post && !strcmp(p, "/api/import")) handle_import(r);
    else if (post && !strcmp(p, "/api/settings")) handle_settings(r);
    else if (get && !strcmp(p, "/api/settings")) { Json *o = settings(); reply_json(r->fd, 200, o); json_free(o); }
    else if (!strcmp(p, "/api/search-key")) handle_search_key(r);
    else if (!strcmp(p, "/api/github")) handle_github(r);
    else if (get && !strcmp(p, "/api/github/repos")) get_repos(r);
    else if (post && !strcmp(p, "/api/github/open")) handle_open_repo(r);
    else if (get && (!strcmp(p, "/api/git") || !strcmp(p, "/api/git/diff"))) handle_git(r);
    else if (post && (!strcmp(p, "/api/git/save") || !strcmp(p, "/api/git/update"))) handle_git(r);
    else if (get && !strcmp(p, "/api/run")) handle_run(r);
    else if (post && !strcmp(p, "/api/stop")) handle_stop(r);
    else if (post && !strcmp(p, "/api/approve")) handle_approve(r);
    else if (post && !strcmp(p, "/api/tried")) handle_tried(r);
    else if (post && !strcmp(p, "/api/speak")) handle_speak(r);
    else fail(r->fd, 404, "Not found.");
}

static void *client(void *arg) {
    Req r = { .fd = (int)(intptr_t)arg };
    struct timeval tv = { 30, 0 };
    setsockopt(r.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(r.fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    int s = read_request(&r);
    if (s == 1) route(&r);
    else if (s) fail(r.fd, s, s == 413 ? "That is over 64 MB." : "Bad request.");
    shutdown(r.fd, SHUT_WR);
    char sink[4096];
    struct timeval quick = { 1, 0 };
    setsockopt(r.fd, SOL_SOCKET, SO_RCVTIMEO, &quick, sizeof quick);
    for (int i = 0; i < 64 && recv(r.fd, sink, sizeof sink, 0) > 0; i++) { }
    close(r.fd);
    free(r.query); free(r.body);
    __atomic_sub_fetch(&clients, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

/* ---- start ---- */
static char *env(const char *k, const char *fb) { const char *v = getenv(k); return xstrdup(v && *v ? v : fb); }
static char *load_token(void) {
    char *v = env("FRED_KEY", "");
    if (*v) return v;
    free(v);
    Buf f = { 0 };
    buf_fmt(&f, "%s/key", cfg.data);
    char *t = file_read(f.s, 256, NULL);
    if (t) t[strcspn(t, "\r\n")] = 0;
    if (!t || strlen(t) < 16) {
        char k[33];
        random_hex(k, 16);
        free(t); t = xstrdup(k);
        mode_t old = umask(077);
        FILE *o = fopen(f.s, "w");
        umask(old);
        if (!o || fprintf(o, "%s\n", k) < 0 || fclose(o)) { perror(f.s); exit(1); }
    }
    buf_free(&f);
    return t;
}

/* The folder the running program is in, so Fred's data can sit beside it instead of off in the
 * home folder: one folder holds the program and everything it keeps. NULL if it cannot be told. */
static char *own_folder(const char *argv0) {
    char path[4096];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n > 0) path[n] = 0;
    else if (!argv0 || !strchr(argv0, '/') || !realpath(argv0, path)) return NULL;
    char *slash = strrchr(path, '/');
    if (!slash || slash == path) return NULL;
    *slash = 0;
    return xstrdup(path);
}

/* Older versions kept everything in ~/fred-data. Move it in beside the program, once.
 * If it cannot be moved, nothing is lost: Fred goes on using the old folder. */
static char *bring_data_along(char *want) {
    const char *home = getenv("HOME");
    if (!home) return want;
    Buf old = { 0 };
    struct stat a, b;
    buf_fmt(&old, "%s/fred-data", home);
    if (stat(old.s, &a) || !S_ISDIR(a.st_mode) || !stat(want, &b)) { buf_free(&old); return want; }
    if (!rename(old.s, want)) { printf("Moved your chats and projects from %s into %s.\n", old.s, want); buf_free(&old); return want; }
    printf("Your chats are still in %s. Move that folder to %s when you can.\n", old.s, want);
    free(want);
    return buf_take(&old);
}

int main(int argc, char **argv) {
    Buf d = { 0 };
    char *beside = own_folder(argc ? argv[0] : NULL);
    if (beside) buf_fmt(&d, "%s/data", beside);
    else buf_fmt(&d, "%s/fred-data", getenv("HOME") ? getenv("HOME") : ".");
    cfg.data = env("FRED_DATA", d.s);
    char *wanted = beside && !strcmp(cfg.data, d.s) ? xstrdup(d.s) : NULL; /* the default: no FRED_DATA */
    free(beside);
    buf_free(&d);
    cfg.host = env("FRED_HOST", "127.0.0.1");
    cfg.port = env("FRED_PORT", "8484");
    cfg.engine.engine_host = env("FRED_ENGINE_HOST", "127.0.0.1");
    cfg.engine.engine_port = env("FRED_ENGINE_PORT", "8080");
    cfg.engine.engine_key = env("FRED_ENGINE_KEY", "");
    char *n = env("FRED_CTX", "0");
    cfg.engine.ctx = atoi(n) <= 0 ? 0 : atoi(n) < 4096 ? 4096 : atoi(n); free(n);
    n = env("FRED_MAX_TOKENS", "16384");
    cfg.engine.max_tokens = atoi(n) < 256 ? 256 : atoi(n); free(n);
    for (int i = 1; i < argc; i++) {
        char **dst = !strcmp(argv[i], "--host") ? &cfg.host : !strcmp(argv[i], "--port") ? &cfg.port : !strcmp(argv[i], "--data") ? &cfg.data : NULL;
        if (!dst || i + 1 >= argc) {
            int help = !strcmp(argv[i], "--help") || !strcmp(argv[i], "-h");
            fputs("fred [--host ADDRESS] [--port 8484] [--data FOLDER]\n"
                  "Listens on this machine only, unless --host is given (0.0.0.0 for your network).\n"
                  "Chats and projects are kept in the data folder beside this program.\n"
                  "Settings can also come from FRED_HOST, FRED_PORT, FRED_DATA, FRED_ENGINE_HOST,\n"
                  "FRED_ENGINE_PORT, FRED_CTX and FRED_MAX_TOKENS.\n", help ? stdout : stderr);
            return help ? 0 : 2;
        }
        free(*dst); *dst = xstrdup(argv[++i]);
    }
    if (wanted && !strcmp(cfg.data, wanted)) cfg.data = bring_data_along(cfg.data); /* --data was not given either */
    free(wanted);
    signal(SIGPIPE, SIG_IGN);
    static const char *const DIRS[] = { "projects", "chats", "cache" };
    for (int i = 0; i < 3; i++) {
        Buf b = { 0 };
        buf_fmt(&b, "%s/%s", cfg.data, DIRS[i]);
        if (!make_dirs(b.s)) { perror(b.s); return 1; }
        if (i == 2) { files_cache_dir(b.s); web_init(b.s); }
        buf_free(&b);
    }
    chmod(cfg.data, 0700);
    some_project(1);
    settings_load();
    github_init(cfg.data);
    settle_chats();
    if (strcmp(cfg.host, "127.0.0.1") && strcmp(cfg.host, "::1") && strcmp(cfg.host, "localhost")) cfg.token = load_token();

    struct addrinfo h = { 0 }, *a = NULL;
    h.ai_socktype = SOCK_STREAM; h.ai_flags = AI_PASSIVE;
    int e = getaddrinfo(cfg.host, cfg.port, &h, &a), one = 1;
    if (e) { fprintf(stderr, "fred: %s: %s\n", cfg.host, gai_strerror(e)); return 1; }
    int s = socket(a->ai_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (s < 0 || bind(s, a->ai_addr, a->ai_addrlen) || listen(s, 32)) { fprintf(stderr, "fred: port %s: %s\n", cfg.port, strerror(errno)); return 1; }
    freeaddrinfo(a);
    if (cfg.token) printf("Fred is ready. On another device, open http://<this machine>:%s/?key=%s\n", cfg.port, cfg.token);
    else printf("Fred is ready at http://localhost:%s\n", cfg.port);
    fflush(stdout);
    pthread_attr_init(&thread_attr);
    pthread_attr_setdetachstate(&thread_attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&thread_attr, 1u << 20);
    for (;;) {
        int c = accept4(s, NULL, NULL, SOCK_CLOEXEC);
        if (c < 0) { if (errno == EMFILE || errno == ENFILE) usleep(100000); continue; }
        pthread_t t;
        if (__atomic_add_fetch(&clients, 1, __ATOMIC_SEQ_CST) > MAX_CLIENTS || pthread_create(&t, &thread_attr, client, (void *)(intptr_t)c)) { __atomic_sub_fetch(&clients, 1, __ATOMIC_SEQ_CST); close(c); }
    }
}
