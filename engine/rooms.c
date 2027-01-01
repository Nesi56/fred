#include "rooms.h"
#include "../src/util.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

Room *rooms;
int rooms_n;
static int most_tokens;
static char *home, boot[40];

typedef struct { char magic[8], boot[40], name[64]; int tokens, parts, stops, clean, at[STOPS], pics; long long used_at; } Page;

int rooms_most(void) { return most_tokens; }
static char *path_of(const Room *r, const char *what, int at) { Buf b = { 0 }; buf_fmt(&b, "%s/%d/%s", home, r->id, what); if (at >= 0) buf_fmt(&b, "-%d", at); return buf_take(&b); }
static void gone(const Room *r, const char *what, int at) { char *p = path_of(r, what, at); unlink(p); free(p); }
static int put(const char *path, const void *a, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    const char *p = a;
    while (n) { ssize_t w = write(fd, p, n); if (w < 0 && errno == EINTR) continue; if (w <= 0) break; p += w; n -= (size_t)w; }
    return close(fd) || n ? -1 : 0;
}
static int take(const char *path, void *a, size_t n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    char *p = a;
    while (n) { ssize_t k = read(fd, p, n); if (k < 0 && errno == EINTR) continue; if (k <= 0) break; p += k; n -= (size_t)k; }
    close(fd);
    return n ? -1 : 0;
}
static uint8_t *a_state(void) { uint8_t *p = aligned_alloc(64, (state_bytes + 63) & ~(size_t)63); if (!p) abort(); return p; }

static void note(Room *r, int clean) {
    if (!home) return;
    Page g = { .clean = clean, .tokens = r->t.n, .parts = r->parts, .stops = r->stops, .pics = r->pics, .used_at = r->used_at };
    memcpy(g.magic, "FREDCHT2", 8); memcpy(g.boot, boot, sizeof boot); memcpy(g.name, r->name, sizeof g.name);
    for (int i = 0; i < r->stops; i++) g.at[i] = r->stop[i].state ? -1 : r->stop[i].at; /* only those that are on disk */
    Buf b = { 0 };
    buf_add(&b, &g, sizeof g); buf_add(&b, r->t.t, sizeof(int) * (size_t)r->t.n); buf_add(&b, r->part, sizeof(Part) * (size_t)r->parts);
    for (int i = 0; i < r->pics; i++) { Pic q = r->pic[i]; q.vec = NULL; buf_add(&b, &q, sizeof q); }
    char *p = path_of(r, "chat", -1);
    file_write(p, b.s, b.n);
    free(p); buf_free(&b);
}
void room_note(Room *r) { note(r, 0); }
static void drop_stop(Room *r, int i) {
    if (r->stop[i].state) free(r->stop[i].state); else if (home) gone(r, "state", r->stop[i].at);
    memmove(r->stop + i, r->stop + i + 1, sizeof(Stop) * (size_t)(--r->stops - i));
}
static void to_disk(Room *r, int i) {
    if (!home || !r->stop[i].state) return;
    char *p = path_of(r, "state", r->stop[i].at);
    if (!put(p, r->stop[i].state, state_bytes)) { free(r->stop[i].state); r->stop[i].state = NULL; } else unlink(p);
    free(p);
}
static void pics_cut(Room *r, int upto) { /* the pictures from this token on are no longer part of the chat */
    while (r->pics && r->pic[r->pics - 1].at >= upto) {
        free(r->pic[r->pics - 1].vec);
        if (home) gone(r, "pic", r->pic[r->pics - 1].at);
        r->pics--;
    }
}
static void room_picture_keep(Room *r, Pic p) { /* one that is already written down */
    if (r->pics == r->pics_room) r->pic = xrealloc(r->pic, sizeof(Pic) * (size_t)(r->pics_room = r->pics_room * 2 + 4));
    p.vec = NULL;
    r->pic[r->pics++] = p;
}
void room_picture(Room *r, int at, int rows, int wide, int high, float *vec) {
    room_picture_keep(r, (Pic){ at, rows, wide, high, NULL });
    r->pic[r->pics - 1].vec = vec;
    if (!home) return;
    char *p = path_of(r, "pic", at);
    if (put(p, vec, (size_t)rows * DIM * sizeof *vec)) unlink(p); /* no room for it: it stays in memory alone */
    free(p);
}
Pic *room_picture_at(Room *r, int token) {
    for (int i = 0; i < r->pics; i++) if (token >= r->pic[i].at && token < r->pic[i].at + r->pic[i].rows) return &r->pic[i];
    return NULL;
}
const float *room_picture_rows(Room *r, Pic *p) {
    if (p->vec || !home) return p->vec;
    float *v = malloc((size_t)p->rows * DIM * sizeof *v);
    char *path = path_of(r, "pic", p->at);
    if (v && take(path, v, (size_t)p->rows * DIM * sizeof *v)) { free(v); v = NULL; }
    free(path);
    return p->vec = v;
}
static void empty(Room *r) { /* forget it, but keep its place */
    while (r->stops) drop_stop(r, 0);
    if (r->awake) { chat_free(&r->c); r->awake = 0; }
    pics_cut(r, 0);
    r->t.n = r->parts = 0; r->name[0] = 0; r->used_at = 0;
    if (home) { gone(r, "chat", -1); gone(r, "past", -1); }
}
/* Everything kept of every chat is thrown away. Needed when the model itself changes under
 * them: what a chat has on disk was worked out by the old model and would be read back as if
 * the new one had written it. A chat being answered right now is left alone. */
int rooms_forget(void) {
    int busy = 0;
    for (int i = 0; i < rooms_n; i++) {
        if (rooms[i].busy) { busy++; continue; }
        empty(&rooms[i]);
    }
    return busy;
}
void room_part(Room *r, int kind, uint64_t mark) {
    if (r->parts == r->room_for) r->part = xrealloc(r->part, sizeof(Part) * (size_t)(r->room_for = r->room_for * 2 + 32));
    r->part[r->parts++] = (Part){ r->t.n, kind, mark };
}
int room_kind(const Room *r, int kind, uint64_t *mark) {
    for (int i = r->parts - 1; i >= 0; i--) if (r->part[i].kind == kind) { *mark = r->part[i].mark; return 1; }
    return 0;
}
static int open_past(Room *r) { /* its chat, still empty */
    int fd = -1;
    if (home) {
        char *p = path_of(r, "past", -1);
        fd = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        free(p);
        if (fd < 0) return -1;
    }
    if (chat_new(&r->c, most_tokens, fd)) { if (fd >= 0) close(fd); return -1; }
    r->awake = 1;
    return 0;
}
static int go_to(Room *r, int i) { /* back to a moment */
    uint8_t *s = r->stop[i].state;
    int ok = 1;
    if (!s) { char *p = path_of(r, "state", r->stop[i].at); s = a_state(); ok = !take(p, s, state_bytes); free(p); }
    if (ok) chat_load(&r->c, s);
    if (!r->stop[i].state) free(s);
    return ok && r->c.n == r->stop[i].at ? 0 : -1;
}
int room_wake(Room *r) {
    if (r->awake) return 0;
    if (open_past(r)) return -1;
    for (int i = r->stops - 1; i >= 0; i--) { if (!go_to(r, i)) return 0; drop_stop(r, i); }
    chat_clear(&r->c);
    return 0;
}
void room_stop(Room *r) {
    int n = r->stops;
    if (n && r->stop[n - 1].at == r->c.n) return;
    /* The first one, after the rules, is kept for new chats. Of the others the newest matter most. */
    if (n == STOPS) { drop_stop(r, 1); n--; }
    r->stop[n] = (Stop){ r->c.n, a_state() };
    chat_save(&r->c, r->stop[n].state);
    r->stops++;
    if (n == 0) to_disk(r, 0);
    for (int i = 1; i < n; i++) if (r->stop[i].state) { drop_stop(r, i); i--; n--; } /* in memory only the last: the steps of one answer come fast */
    room_note(r);
}
void room_rest(Room *r) {
    if (!r->awake || r->busy) return;
    if (home) {
        int have = r->stops && r->stop[r->stops - 1].at == r->c.n;
        if (!have && r->c.n) { if (r->stops > 1 && r->stops == STOPS) drop_stop(r, 1); r->stop[r->stops] = (Stop){ r->c.n, a_state() }; chat_save(&r->c, r->stop[r->stops++].state); }
        /* All of it has to be there before the note that says so: then it is still good after the power went away. */
        int whole = !fdatasync(r->c.past_file);
        for (int i = 0; i < r->stops; i++) {
            to_disk(r, i);
            char *p = path_of(r, "state", r->stop[i].at);
            int fd = open(p, O_RDONLY | O_CLOEXEC);
            whole &= fd >= 0 && !fsync(fd);
            if (fd >= 0) close(fd);
            free(p);
        }
        note(r, whole);
    }
}
void rooms_tidy(const Room *now) { /* each open one takes 66 MB, which the experts can use better */
    for (;;) {
        Room *o = NULL;
        int open_ = 0;
        for (int i = 0; i < rooms_n; i++) { Room *r = &rooms[i]; if (r == now || r->busy || !r->awake) continue; open_++; if (!o || r->used_at < o->used_at) o = r; }
        if (!home || open_ < 2) return;
        room_rest(o);
        chat_free(&o->c); o->awake = 0;
    }
}
static int copy_past(Room *to, const Room *from, int n) {
    Chat a;
    int fd = -1;
    if (home) { char *p = path_of(from, "past", -1); fd = open(p, O_RDWR | O_CLOEXEC); free(p); if (fd < 0) return -1; }
    const uint8_t *src = from->c.past;
    if (!from->awake) { if (chat_new(&a, most_tokens, fd)) { if (fd >= 0) close(fd); return -1; } src = a.past; }
    int bad = chat_room(&to->c, n);
    if (!bad) memcpy(to->c.past, src, (size_t)((n + PIECE_TOKENS - 1) / PIECE_TOKENS) * piece_bytes);
    if (!from->awake) chat_free(&a); else if (fd >= 0) close(fd);
    return bad;
}
/* How much of the room is of use for these messages: the tokens it would not have to read again. *upto: the tokens that
 * agree, *stop: the moment to go back to, or -1 if it can simply go on, *known: messages that agree. */
static int match(const Room *r, uint64_t rules, const uint64_t *marks, int n, int *upto, int *stop, int *known) {
    int k = 0, i = 0;
    *upto = 0; *stop = -1; *known = 0;
    if (!r->parts) return 0;
    for (; k < r->parts; k++) {
        if (r->part[k].kind != MESSAGE) continue;
        if (i < n && r->part[k].mark == marks[i]) i++; else break;
    }
    if (!i && (r->part[0].kind != RULES || r->part[0].mark != rules)) return 0;
    *known = i;
    while (k < r->parts && k > 0 && r->part[k - 1].kind != MESSAGE && i) k--; /* what the engine put before a message goes with it */
    if (!i) for (k = 1; k < r->parts && r->part[k].kind == EFFORT; k++);
    *upto = k < r->parts ? r->part[k].from : r->t.n;
    int have = r->awake ? r->c.n : r->stops ? r->stop[r->stops - 1].at : 0;
    if (have <= *upto) return have;
    for (int j = r->stops - 1; j >= 0; j--) if (r->stop[j].at <= *upto) { *stop = j; return r->stop[j].at; }
    *stop = -2; /* from the start */
    return 0;
}
static double free_space(void) { struct statvfs s; return home && !statvfs(home, &s) ? (double)s.f_bavail * (double)s.f_frsize : 1e18; }
double rooms_bytes(void) {
    double b = 0;
    for (int i = 0; home && i < rooms_n; i++) { struct stat s; char *p = path_of(&rooms[i], "past", -1); if (!stat(p, &s)) b += (double)s.st_blocks * 512; free(p); b += rooms[i].stops * (double)state_bytes; }
    return b;
}
static Room *oldest(const Room *not, int only_used) {
    Room *o = NULL;
    for (int i = 0; i < rooms_n; i++) { Room *r = &rooms[i]; if (r == not || r->busy || (only_used && !r->parts)) continue; if (!o || r->used_at < o->used_at) o = r; }
    return o;
}
static Room *pick(const char *name, uint64_t rules, const uint64_t *marks, int n, int *known, int *have, int *upto, int *stop, Room **own) {
    Room *best = NULL;
    *known = *have = *upto = 0; *stop = -1; *own = NULL;
    for (int i = 0; i < rooms_n; i++) {
        Room *r = &rooms[i];
        int u, s, k, g = match(r, rules, marks, n, &u, &s, &k);
        if (*name && !strcmp(r->name, name)) *own = r;
        if (g > *have || (g == *have && g && r == *own)) { best = r; *have = g; *upto = u; *stop = s; *known = k; }
    }
    return best;
}
const Room *room_best(const char *name, uint64_t rules, const uint64_t *marks, int n, int *known, int *have, int *upto) {
    int stop;
    Room *own;
    return pick(name, rules, marks, n, known, have, upto, &stop, &own);
}
Room *room_for(const char *name, uint64_t rules, const uint64_t *marks, int n, int *known) {
    int have, upto, stop;
    Room *own, *best = pick(name, rules, marks, n, known, &have, &upto, &stop, &own);
    if (own && own->busy) return NULL;
    /* Another chat's room is copied, not taken: only its beginning is the same. */
    if (best && best != own && (*name || best->busy || !*known)) {
        Room *to = own ? own : oldest(best, 0);
        int at = stop >= 0 ? stop : -1;
        if (at < 0) for (int j = best->stops - 1; j >= 0; j--) if (best->stop[j].at <= upto) { at = j; break; }
        if (to && at >= 0) {
            int cut = best->stop[at].at, ok;
            empty(to);
            ok = !open_past(to) && !copy_past(to, best, cut);
            if (ok) {
                uint8_t *s = a_state();
                char *p = home ? path_of(best, "state", cut) : NULL;
                if (best->stop[at].state) memcpy(s, best->stop[at].state, state_bytes); else ok = !take(p, s, state_bytes);
                free(p);
                if (ok) { chat_load(&to->c, s); to->stop[0] = (Stop){ cut, s }; to->stops = 1; to_disk(to, 0); } else free(s);
            }
            if (ok) {
                for (int i = 0; i < cut; i++) token_add(&to->t, best->t.t[i]);
                *known = 0;
                for (int i = 0; i < best->parts && best->part[i].from < cut; i++) { int from = to->t.n; to->t.n = best->part[i].from; room_part(to, best->part[i].kind, best->part[i].mark); to->t.n = from; *known += best->part[i].kind == MESSAGE; }
                for (int i = 0; i < best->pics; i++) if (best->pic[i].at + best->pic[i].rows <= cut) {
                    const float *v = room_picture_rows(best, &best->pic[i]);
                    float *copy = v ? malloc((size_t)best->pic[i].rows * DIM * sizeof *copy) : NULL;
                    if (copy) { memcpy(copy, v, (size_t)best->pic[i].rows * DIM * sizeof *copy); room_picture(to, best->pic[i].at, best->pic[i].rows, best->pic[i].wide, best->pic[i].high, copy); }
                }
                snprintf(to->name, sizeof to->name, "%s", name);
                room_note(to);
                return to;
            }
            empty(to);
        }
        best = NULL; *known = 0;
    }
    if (best) {
        if (room_wake(best)) return NULL;
        if (stop >= 0 && go_to(best, stop)) stop = -2;
        if (stop == -2) chat_clear(&best->c);
        while (best->stops && best->stop[best->stops - 1].at > best->c.n) drop_stop(best, best->stops - 1);
        if (upto < best->t.n) best->t.n = upto;
        while (best->parts && best->part[best->parts - 1].from >= upto) best->parts--;
        pics_cut(best, best->t.n);
        if (best->c.n > best->t.n) { chat_clear(&best->c); best->t.n = best->parts = 0; *known = 0; pics_cut(best, 0); }
        if (*name) snprintf(best->name, sizeof best->name, "%s", name);
        room_note(best); /* before anything else is written into its past */
        return best;
    }
    if (!own) own = oldest(NULL, 0);
    for (Room *o; own && free_space() < 3e9 && (o = oldest(own, 1)); ) empty(o);
    if (!own) return NULL;
    empty(own);
    if (open_past(own)) return NULL;
    snprintf(own->name, sizeof own->name, "%s", name);
    return own;
}

int rooms_open(const char *folder, int most, int count) {
    most_tokens = most;
    rooms = calloc((size_t)count, sizeof *rooms);
    rooms_n = count;
    for (int i = 0; i < count; i++) rooms[i].id = i;
    if (!folder) return 0;
    char *b = file_read("/proc/sys/kernel/random/boot_id", 64, NULL);
    snprintf(boot, sizeof boot, "%.36s", b ? b : "");
    free(b);
    home = xstrdup(folder);
    for (int i = 0; i < count; i++) {
        Room *r = &rooms[i];
        size_t n = 0;
        char *dir = path_of(r, "", -1), *p = path_of(r, "chat", -1), *a = NULL;
        if (!make_dirs(dir)) { free(dir); free(p); return -1; }
        a = file_read(p, 1u << 28, &n);
        const Page *g = (const Page *)a;
        int good = a && n >= sizeof *g && !memcmp(g->magic, "FREDCHT2", 8) && (g->clean || !strcmp(g->boot, boot)) && g->stops >= 0 && g->stops <= STOPS && g->tokens >= 0 && g->parts >= 0 && g->pics >= 0 && n == sizeof *g + sizeof(int) * (size_t)g->tokens + sizeof(Part) * (size_t)g->parts + sizeof(Pic) * (size_t)g->pics;
        if (good) { /* every picture it used must still be there, or its tokens would mean nothing */
            const Pic *pics = (const Pic *)(a + sizeof *g + sizeof(int) * (size_t)g->tokens + sizeof(Part) * (size_t)g->parts);
            for (int j = 0; j < g->pics && good; j++) {
                char *s2 = path_of(r, "pic", pics[j].at);
                struct stat x;
                good = pics[j].at >= 0 && pics[j].rows > 0 && pics[j].at + pics[j].rows <= g->tokens
                    && !stat(s2, &x) && (size_t)x.st_size == (size_t)pics[j].rows * DIM * sizeof(float);
                free(s2);
            }
        }
        if (good) {
            const int *t = (const int *)(a + sizeof *g);
            for (int j = 0; j < g->tokens; j++) token_add(&r->t, t[j]);
            r->part = xmalloc(sizeof(Part) * (size_t)(r->room_for = g->parts + 32));
            memcpy(r->part, a + sizeof *g + sizeof(int) * (size_t)g->tokens, sizeof(Part) * (size_t)g->parts);
            r->parts = g->parts; r->used_at = g->used_at;
            memcpy(r->name, g->name, sizeof r->name); r->name[sizeof r->name - 1] = 0;
            const Pic *mine = (const Pic *)(a + sizeof *g + sizeof(int) * (size_t)g->tokens + sizeof(Part) * (size_t)g->parts);
            for (int j = 0; j < g->pics; j++) room_picture_keep(r, mine[j]);
            for (int j = 0; j < g->stops; j++) { char *s = path_of(r, "state", g->at[j]); struct stat x; if (g->at[j] > 0 && !stat(s, &x) && (size_t)x.st_size == state_bytes) r->stop[r->stops++] = (Stop){ g->at[j], NULL }; free(s); }
        }
        if (!r->stops) { r->t.n = r->parts = 0; pics_cut(r, 0); }
        /* what is left of others */
        DIR *d = opendir(dir);
        for (struct dirent *e; d && (e = readdir(d)); ) {
            int at, mine = !strcmp(e->d_name, "chat") || !strcmp(e->d_name, "past");
            if (sscanf(e->d_name, "state-%d", &at) == 1) for (int j = 0; j < r->stops; j++) mine |= r->stop[j].at == at;
            if (sscanf(e->d_name, "pic-%d", &at) == 1) for (int j = 0; j < r->pics; j++) mine |= r->pic[j].at == at;
            if (e->d_name[0] != '.' && (!mine || !r->stops)) { Buf f = { 0 }; buf_fmt(&f, "%s%s", dir, e->d_name); unlink(f.s); buf_free(&f); }
        }
        if (d) closedir(d);
        free(dir); free(p); free(a);
    }
    return 0;
}
