/* fred: the local web interface, chats and projects. Everything stays on this
 * machine. It connects to the engine beside it, and to the internet only when
 * the user switched that on for a message or uses the GitHub window. */
#include "agent.h"
#include "files.h"
#include "github.h"
#include "util.h"
#include "voice.h"
#include "web.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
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

extern const char ui_html_start[], ui_html_end[], ui_css_start[], ui_css_end[], ui_js_start[], ui_js_end[], ui_import_start[], ui_import_end[];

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
    "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; media-src blob:; img-src 'self' data: blob:; form-action 'none'; frame-ancestors 'none'; base-uri 'none'\r\n";
static void reply(int fd, int code, const char *type, const void *body, size_t n, const char *extra) {
    Buf h = { 0 };
    const char *w = code == 200 ? "OK" : code == 302 ? "Found" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : code == 409 ? "Conflict" : code == 413 ? "Too Large" : "Error";
    buf_fmt(&h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n%s%s\r\n", code, w, type, n, SAFE, extra ? extra : "");
    if (put(fd, h.s, h.n)) put(fd, body, n);
    buf_free(&h);
}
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
typedef struct { Json *j; long long t; } Item;
static int newest(const void *a, const void *b) { long long x = ((const Item *)a)->t, y = ((const Item *)b)->t; return x < y ? 1 : x > y ? -1 : 0; }
static void handle_file(Req *r) {
    char *pn = param(r, "project"), *path = param(r, "path"), *root = project_root(pn), *full = NULL;
    int is_put = !strcmp(r->method, "PUT");
    if (!root) { fail(r->fd, 404, "No such project."); goto end; }
    full = project_path(root, path, is_put);
    struct stat st;
    if (!full || !strcmp(full, root)) fail(r->fd, 400, "That path is not allowed.");
    else if (is_put) {
        if (!stat(full, &st) && !S_ISREG(st.st_mode)) fail(r->fd, 400, "A folder with that name exists.");
        else if (file_write(full, r->body, r->body_n)) done(r->fd);
        else fail(r->fd, 500, strerror(errno));
    } else if (!strcmp(r->method, "DELETE")) {
        if (lstat(full, &st) || S_ISDIR(st.st_mode)) fail(r->fd, 404, "No such file.");
        else if (unlink(full)) fail(r->fd, 500, strerror(errno));
        else done(r->fd);
    } else if (!strcmp(r->method, "GET")) {
        const char *why, *type;
        size_t n = 0;
        char *t = picture_name(path) ? file_read(full, MAX_BODY, &n) : NULL;
        if (t && (type = picture_type(t, n))) { reply(r->fd, 200, type, t, n, NULL); free(t); goto end; }
        free(t);
        t = file_text(full, &why);
        /* the text of a document is not the document, so the browser must not save it back */
        if (t) reply(r->fd, 200, "text/plain; charset=utf-8", t, strlen(t), file_document(path) ? NULL : "X-Plain: 1\r\n"); else fail(r->fd, 400, why);
        free(t);
    } else fail(r->fd, 400, "Unknown request.");
end:
    free(pn); free(path); free(root); free(full);
}

static void get_files(Req *r) {
    char *pn = param(r, "project"), *root = project_root(pn);
    if (!root) fail(r->fd, 404, "No such project.");
    else {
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
    free(pn); free(root);
}

/* ---- tasks: replies in the making. Each runs in the background, so the
 * browser can look at other chats and come back, or close and open again ---- */
typedef struct Run {
    char id[17], chat_id[17];
    char *title, *root, *before;  /* before: the chat as it was, for a browser that shows the rest from log */
    Buf log;                      /* every event so far */
    Json *in, *chat;
    Flag stop;
    int quick, waiting, done, readers;
    double tokens;                /* length of the chat */
    char ask_id[33];              /* a question for the user is open */
    int ask_answer;               /* 0 waiting, 1 allow, 2 refuse */
    struct Run *next;
} Run;
static Run *runs;                 /* oldest first */
static Run *holder;               /* the engine writes one reply at a time: whose it is now */
static pthread_mutex_t run_lock = PTHREAD_MUTEX_INITIALIZER; /* for all of the above */
static pthread_cond_t run_cond = PTHREAD_COND_INITIALIZER;
static pthread_attr_t thread_attr;
#define KEEP_RUNS 4               /* finished ones, for a browser that is just catching up */
#define SHARE_BELOW 50000         /* tokens; a longer chat keeps the engine, because reading it again takes long */

static void run_free(Run *r) { free(r->title); free(r->root); free(r->before); buf_free(&r->log); json_free(r->in); json_free(r->chat); free(r); }
static Run *run_of_chat(const char *chat) { for (Run *r = runs; r; r = r->next) if (!r->done && !strcmp(r->chat_id, chat)) return r; return NULL; }
/* Starts a task's place in the list, or NULL if this chat has one already. */
static Run *run_new(const char *chat) {
    Run *r = xmalloc(sizeof *r);
    memset(r, 0, sizeof *r);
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
static int on_event(void *user, const char *type, const Json *data) {
    Run *r = user;
    pthread_mutex_lock(&run_lock);
    run_log(r, type, data);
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
    while (!r->ask_answer && !r->stop) pthread_cond_wait(&run_cond, &run_lock);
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

static void *run_thread(void *arg) {
    Run *r = arg;
    const char *effort = json_str(r->in, "think", "");
    int think = !strcmp(effort, "long") ? 2 : !strcmp(effort, "short") ? 1 : 0;
    Turn t = { .engine = &cfg.engine, .root = r->root, .code = !r->quick, .online = json_true(r->in, "online"), .think = think, .auto_edit = json_true(r->in, "auto_edit"),
               .stop = &r->stop, .user = r, .step = on_step, .event = on_event, .approve = on_approve };
    turn_run(&t, json_get(r->chat, "messages"), json_str(r->in, "text", ""), json_get(r->in, "pictures"));
    Json *o = json_obj();
    if (!chat_save(r->chat, time(NULL))) { json_set_str(o, "text", "This chat could not be saved. Is the disk full?"); on_event(r, "error", o); }
    json_set_str(o, "id", r->chat_id);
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
        pthread_mutex_lock(&run_lock);
        while (ok && at == r->log.n && !r->done) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec++;
            if (pthread_cond_timedwait(&run_cond, &run_lock, &ts)) ok = !gone(fd);
        }
        size_t n = r->log.n - at;
        char *part = n ? xmalloc(n) : NULL;
        if (n) memcpy(part, r->log.s + at, n);
        pthread_mutex_unlock(&run_lock);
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

static void handle_send(Req *r) {
    Json *in = json_parse(r->body), *chat = NULL;
    const char *text = json_str(in, "text", ""), *id = json_str(in, "chat", "");
    char *root = NULL;
    Run *run = NULL;
    if (!text[strspn(text, " \t\r\n")]) { fail(r->fd, 400, "Type a message first."); goto end; }
    if (*id && !id_ok(id)) { fail(r->fd, 404, "That chat no longer exists."); goto end; }
    if (!(run = run_new(id))) { fail(r->fd, 409, "Fred is still busy in this chat."); goto end; }
    if (*id && !(chat = chat_load(id))) { fail(r->fd, 404, "That chat no longer exists."); goto end; }
    root = project_root(chat ? json_str(chat, "project", "") : json_str(in, "project", ""));
    if (!root) { fail(r->fd, 404, "That project no longer exists."); goto end; }
    int fresh = !chat;
    if (fresh) {
        chat = json_obj();
        json_set_str(chat, "id", run->chat_id);
        size_t n = strcspn(text, "\n");
        char *title = xstrndup(text, n);
        title[utf8_cut(title, 60)] = 0;
        json_set_str(chat, "title", *title ? title : "Untitled");
        free(title);
        json_set_str(chat, "project", json_str(in, "project", ""));
        json_set(chat, "messages", json_arr());
    }
    Json *msgs = json_get(chat, "messages");
    if (!msgs || msgs->type != J_ARR) json_set(chat, "messages", json_arr());
    if (fresh) chat_save(chat, time(NULL)); /* in the list from the start */
    Buf before = { 0 };
    json_write(&before, chat);
    Json *o = json_obj(), *u = json_obj(), *p = json_get(in, "pictures");
    json_set_str(o, "id", run->chat_id); json_set_str(o, "run", run->id); json_set_str(o, "title", json_str(chat, "title", ""));
    json_set_str(u, "text", text); json_set(u, "pictures", p && p->type == J_ARR ? json_copy(p) : json_arr());
    pthread_mutex_lock(&run_lock);
    run->title = xstrdup(json_str(chat, "title", ""));
    run->before = buf_take(&before);
    run->quick = strcmp(json_str(in, "mode", "chat"), "code") != 0;
    run->root = root; root = NULL;
    run->in = in; in = NULL;
    run->chat = chat; chat = NULL;
    run_log(run, "chat", o); run_log(run, "user", u);
    pthread_mutex_unlock(&run_lock);
    json_free(o); json_free(u);
    pthread_t t;
    if (pthread_create(&t, &thread_attr, run_thread, run)) { fail(r->fd, 500, "Too much is going on. Try again in a moment."); goto end; }
    run_stream(r->fd, run, 0);
    return;
end:
    if (run) {
        run_done(run);
        pthread_mutex_lock(&run_lock); run->readers--; pthread_mutex_unlock(&run_lock);
    }
    json_free(in); json_free(chat); free(root);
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
            if (*run) json_set_str(c, "run", run);
            reply_json(r->fd, 200, c);
        } else fail(r->fd, 404, "No such chat.");
        json_free(c);
    } else if (!strcmp(r->method, "DELETE") && id_ok(id)) {
        char *f = chat_file(id);
        if (x) fail(r->fd, 409, "Fred is busy in that chat. Stop him first.");
        else if (unlink(f)) fail(r->fd, 404, "No such chat."); else done(r->fd);
        free(f);
    } else fail(r->fd, 400, "Unknown request.");
    free(before); free(id);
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
            json_set_str(facts, "project", json_str(c, "project", ""));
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
    const char *id = json_str(in, "id", ""), *project = json_str(in, "project", "");
    char *root = project_root(project), *file = NULL;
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
    if (!root) fail(r->fd, 404, "No such project.");
    else if (!id_ok(id) || !asked) fail(r->fd, 400, "There is no conversation in that.");
    else if (!access(file = chat_file(id), F_OK)) fail(r->fd, 409, "That chat is already here.");
    else {
        Json *c = json_obj();
        const char *t = json_str(in, "title", "");
        char *title = xstrndup(t, utf8_cut(t, 120));
        json_set_str(c, "id", id);
        json_set_str(c, "title", *title ? title : "Untitled");
        json_set_str(c, "project", project);
        json_set_str(c, "source", json_str(in, "source", "another assistant"));
        json_set(c, "messages", msgs); msgs = NULL;
        free(title);
        double when = json_num(in, "updated", 0), now = (double)time(NULL);
        if (chat_save(c, (long long)(when > 0 && when < now ? when : now))) done(r->fd);
        else fail(r->fd, 500, "This chat could not be saved. Is the disk full?");
        json_free(c);
    }
    free(file); free(root); json_free(msgs); json_free(in);
}

/* ---- settings that can be changed in the browser ---- */
static char *settings_file(void) { Buf b = { 0 }; buf_fmt(&b, "%s/settings.json", cfg.data); return buf_take(&b); }
static int as_context(double n) { return n <= 0 ? 0 : n < MIN_CTX ? MIN_CTX : n > 1 << 30 ? 1 << 30 : (int)n; }
static void settings_load(void) {
    char *f = settings_file(), *s = file_read(f, 65536, NULL);
    Json *j = s ? json_parse(s) : NULL;
    cfg.engine.want = as_context(json_num(j, "context", 0));
    json_free(j); free(s); free(f);
}
static void handle_settings(Req *r) {
    Json *in = json_parse(r->body), *n = json_get(in, "context");
    if (!n || n->type != J_NUM) fail(r->fd, 400, "The context must be a number of tokens.");
    else {
        Json *o = json_obj();
        Buf b = { 0 };
        char *f = settings_file();
        int want = as_context(n->num);
        json_set_num(o, "context", want);
        json_write(&b, o);
        pthread_mutex_lock(&file_lock);
        int ok = file_write(f, b.s, b.n);
        pthread_mutex_unlock(&file_lock);
        cfg.engine.want = want; /* from the next message on */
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
        json_set_num(o, "compact_at", compact_at(ctx, cfg.engine.max_tokens));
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
    } else if (get && !strcmp(p, "/api/files")) get_files(r);
    else if (!strcmp(p, "/api/file")) handle_file(r);
    else if (get && !strcmp(p, "/api/chats")) get_chats(r->fd);
    else if (!strcmp(p, "/api/chat")) handle_chat(r);
    else if (post && !strcmp(p, "/api/send")) handle_send(r);
    else if (post && !strcmp(p, "/api/import")) handle_import(r);
    else if (post && !strcmp(p, "/api/settings")) handle_settings(r);
    else if (!strcmp(p, "/api/search-key")) handle_search_key(r);
    else if (!strcmp(p, "/api/github")) handle_github(r);
    else if (get && !strcmp(p, "/api/github/repos")) get_repos(r);
    else if (post && !strcmp(p, "/api/github/open")) handle_open_repo(r);
    else if (get && (!strcmp(p, "/api/git") || !strcmp(p, "/api/git/diff"))) handle_git(r);
    else if (post && (!strcmp(p, "/api/git/save") || !strcmp(p, "/api/git/update"))) handle_git(r);
    else if (get && !strcmp(p, "/api/run")) handle_run(r);
    else if (post && !strcmp(p, "/api/stop")) handle_stop(r);
    else if (post && !strcmp(p, "/api/approve")) handle_approve(r);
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

int main(int argc, char **argv) {
    Buf d = { 0 };
    buf_fmt(&d, "%s/fred-data", getenv("HOME") ? getenv("HOME") : ".");
    cfg.data = env("FRED_DATA", d.s);
    buf_free(&d);
    cfg.host = env("FRED_HOST", "127.0.0.1");
    cfg.port = env("FRED_PORT", "8484");
    cfg.engine.engine_host = env("FRED_ENGINE_HOST", "127.0.0.1");
    cfg.engine.engine_port = env("FRED_ENGINE_PORT", "8080");
    cfg.engine.engine_key = env("FRED_ENGINE_KEY", "");
    char *n = env("FRED_CTX", "0");
    cfg.engine.ctx = atoi(n) <= 0 ? 0 : atoi(n) < 4096 ? 4096 : atoi(n); free(n);
    n = env("FRED_MAX_TOKENS", "4096");
    cfg.engine.max_tokens = atoi(n) < 256 ? 256 : atoi(n); free(n);
    for (int i = 1; i < argc; i++) {
        char **dst = !strcmp(argv[i], "--host") ? &cfg.host : !strcmp(argv[i], "--port") ? &cfg.port : !strcmp(argv[i], "--data") ? &cfg.data : NULL;
        if (!dst || i + 1 >= argc) {
            int help = !strcmp(argv[i], "--help") || !strcmp(argv[i], "-h");
            fputs("fred [--host ADDRESS] [--port 8484] [--data FOLDER]\n"
                  "Listens on this machine only, unless --host is given (0.0.0.0 for your network).\n"
                  "Settings can also come from FRED_HOST, FRED_PORT, FRED_DATA, FRED_ENGINE_HOST,\n"
                  "FRED_ENGINE_PORT, FRED_CTX and FRED_MAX_TOKENS.\n", help ? stdout : stderr);
            return help ? 0 : 2;
        }
        free(*dst); *dst = xstrdup(argv[++i]);
    }
    signal(SIGPIPE, SIG_IGN);
    static const char *const DIRS[] = { "projects/Home", "chats", "cache" };
    for (int i = 0; i < 3; i++) {
        Buf b = { 0 };
        buf_fmt(&b, "%s/%s", cfg.data, DIRS[i]);
        if (!make_dirs(b.s)) { perror(b.s); return 1; }
        if (i == 2) { files_cache_dir(b.s); web_init(b.s); }
        buf_free(&b);
    }
    chmod(cfg.data, 0700);
    settings_load();
    github_init(cfg.data);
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
