/* The ready-made things to take hold of. All of visuals/ is packed into one piece when Fred is
 * built: for each a byte 1, its file name, a new line and the page. Every page begins with a
 * comment that says what it is, in lines such as "title: Hohmann transfer". */
#include "ready.h"
#include "files.h"
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char visuals_start[], visuals_end[];
static Ready *all;
static int count;
static pthread_once_t once = PTHREAD_ONCE_INIT;

static char *said_in(const char *head, const char *what) { /* the rest of the line that begins with it */
    size_t n = strlen(what);
    for (const char *p = head; p && *p && strncmp(p, "-->", 3); p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (!strncmp(p, what, n)) return xstrndup(p + n, strcspn(p + n, "\r\n"));
    return xstrdup("");
}
static int rank(const char *group) {
    static const char *const GROUPS[] = { "Space", "Physics", "Electrical engineering", "Trigonometry", "Board design" };
    int i = 0;
    while (i < 5 && strcmp(GROUPS[i], group)) i++;
    return i;
}
static int in_order(const void *a, const void *b) {
    const Ready *x = a, *y = b;
    int d = rank(x->group) - rank(y->group);
    return d ? d : x->place != y->place ? x->place - y->place : strcmp(x->name, y->name);
}
static void unpack(void) {
    for (const char *p = visuals_start, *next; p < visuals_end; p = next) {
        next = memchr(p + 1, 1, (size_t)(visuals_end - p - 1));
        if (!next) next = visuals_end;
        const char *page = memchr(p, '\n', (size_t)(next - p));
        if (*p != 1 || !page || page - p < 7) continue;
        all = xrealloc(all, (size_t)(count + 1) * sizeof *all);
        Ready *v = &all[count++];
        v->name = xstrndup(p + 1, (size_t)(page - p) - 6); /* without .html */
        v->html = xstrndup(page + 1, (size_t)(next - page) - 1);
        v->title = said_in(v->html, "title: "); v->group = said_in(v->html, "group: "); v->about = said_in(v->html, "about: ");
        v->asked = said_in(v->html, "asked: "); v->everyday = said_in(v->html, "everyday: "); v->also = said_in(v->html, "also: ");
        v->controls = said_in(v->html, "controls: "); v->hint = said_in(v->html, "hint: "); v->fits = said_in(v->html, "fits: ");
        const char *goal = strstr(v->controls, "what is wanted: ");
        v->goal = goal ? xstrndup(goal + 16, strcspn(goal + 16, ",(") - (goal[16 + strcspn(goal + 16, ",(")] == '(')) : xstrdup("");
        char *last = strrchr(v->group, ' ');
        v->place = last ? atoi(last + 1) : 0;
        if (v->place) *last = 0;
    }
    qsort(all, (size_t)count, sizeof *all, in_order);
}
const Ready *ready_all(int *n) { pthread_once(&once, unpack); *n = count; return all; }

const Ready *ready_named(const char *name) {
    int n;
    const Ready *v = ready_all(&n);
    for (int i = 0; i < n; i++) if (!strcmp(v[i].name, name)) return &v[i];
    return NULL;
}
static int has_words(const Ready *v, const char *said) { /* all that say something, in its name, its title or what it may be asked for by */
    Buf b = { 0 };
    buf_fmt(&b, "%s %s %s %s %s", v->name, v->title, v->asked, v->everyday, v->also);
    int some = 0, yes = 1;
    for (size_t n; *said && yes; said += n + (said[n] == '-')) {
        n = strcspn(said, "-");
        if (n < 3 || (n == 3 && (!strncmp(said, "the", 3) || !strncmp(said, "and", 3)))) continue;
        char *word = xstrndup(said, n);
        some = 1; yes = strcasestr(b.s, word) != NULL;
        free(word);
    }
    buf_free(&b);
    return some && yes;
}
const Ready *ready_find(const char *said, Buf *near) {
    int n, hits = 0;
    const Ready *v = ready_all(&n), *found = NULL;
    if (!strncmp(said, "visuals/", 8)) said += 8;
    char *bare = xstrndup(said, strlen(said) > 5 && !strcmp(said + strlen(said) - 5, ".html") ? strlen(said) - 5 : strlen(said)), *name = file_named(bare);
    for (int i = 0; i < n && !found; i++) {
        char *title = file_named(v[i].title);
        if (!strcmp(v[i].name, name) || !strcmp(title, name)) found = &v[i];
        free(title);
    }
    if (!found) {
        const char **names = xmalloc((size_t)n * sizeof *names), **texts = xmalloc((size_t)n * sizeof *texts);
        int *order = xmalloc((size_t)n * sizeof *order);
        size_t *at = xmalloc((size_t)n * sizeof *at), *len = xmalloc((size_t)n * sizeof *len);
        Buf *b = xmalloc((size_t)n * sizeof *b);
        memset(b, 0, (size_t)n * sizeof *b);
        for (int i = 0; i < n; i++) { buf_fmt(&b[i], "%s. %s. %s. %s %s", v[i].title, v[i].asked, v[i].everyday, v[i].also, v[i].about); names[i] = v[i].name; texts[i] = b[i].s; }
        for (char *c = name; *c; c++) if (*c == '-') *c = ' ';
        hits = texts_best(names, texts, n, name, 400, order, at, len);
        for (char *c = name; *c; c++) if (*c == ' ') *c = '-';
        if (hits && has_words(&v[order[0]], name)) found = &v[order[0]];
        for (int i = 0; i < hits && i < 5 && !found && near; i++) buf_fmt(near, "%s%s", i ? ", " : "", v[order[i]].name);
        for (int i = 0; i < n; i++) buf_free(&b[i]);
        free(names); free(texts); free(order); free(at); free(len); free(b);
    }
    free(bare); free(name);
    return found;
}

/* ---- what a message asks for ---- */
typedef struct { char w[24][TLEN]; int n, show, picture, wire, more, text, file, play; } Words; /* those that say what it is about; more: a number, or too much to be a plain request */
static int among(const char *t, const char *list) {
    char k[TLEN + 2];
    snprintf(k, sizeof k, " %s ", t);
    return strstr(list, k) != NULL;
}
static const char EMPTY[] = " doe lik work want need let mak giv get som one someth thing exampl understand learn know think mean teach help now again too also her really actually quick quickly simpl basic nic cool good real happen going go try open fred hey hi hello ok okay thank concept idea principl explanation model graph plot don doesn isn didn ";
/* show: 3 for a word that asks for something to look at, 2 for "show", which may also mean a list or some code, and 1 for
 * one that often means something else altogether: "look at it and tell me", "see if that works". */
static void words_in(const char *s, size_t len, Words *a) { /* all without their endings, as next_term leaves them */
    static const char SHOW[] = " visual visually visualiz visualis visualization visualisation draw drawn diagram animat animation simulat simulation simulator demo demonstrat demonstration illustrat illustration interactiv interactively ";
    char *part = xstrndup(s, len), t[TLEN];
    memset(a, 0, sizeof *a);
    for (char *p = part; (p = strstr(p, "\xe2\x80\x99"));) { *p = '\''; memmove(p + 1, p + 3, strlen(p + 3) + 1); } /* the curly one of what's */
    for (const char *p = part; *p;) {
        size_t n = next_term(&p, t);
        if (!n || (n < 3 && (size_t)(p - part) > n && p[-(long)n - 1] == '\'')) continue; /* the s of what's, but not that of an s orbital */
        int show = among(t, SHOW) ? 3 : among(t, " show shown ") ? 2 : among(t, " see seen view look play display watch ");
        if (!strcmp(t, "look") && !strncasecmp(p + strspn(p, " "), "like", 4)) show = 3; /* what does it look like? */
        if (among(t, " graph plot plott chart curv sketch histogram pie bar slid slider calculator gam map timelin play display watch mov drag work explain understand learn teach ")) a->play = 1; /* may be met by a visual, too */
        if (show) { if (show > a->show) a->show = show; continue; }
        if (among(t, " fil csv json cod script python javascript java rust html css sql bash program regex list tabl chat text log command answer document paragraph error messag word nam ")) a->text = 1;
        if (among(t, " fil csv json chat conversation document js ts py md txt pdf docx xlsx xml yaml cpp ")) a->text = a->file = 1;
        if (among(t, " pictur photo photograph imag screenshot video gif wallpaper ")) a->picture = 1;
        if (among(t, " pin pinout pcb board breadboard circuit schematic layout wir connect solder amplifier chip ")) a->wire = 1;
        if (stop_word(t) || (among(t, EMPTY) && (strcmp(t, "cool") || strchr("lL", p[-1])))) continue; /* coffee cools, but a cool trick is only a trick */
        int board = !strcmp(t, "pcb"); /* a printed board, in one word */
        if (isdigit((unsigned char)*t) || a->n > 23 - board) { a->more = 1; if (a->n > 23 - board) continue; }
        strcpy(a->w[a->n++], board ? "print" : t);
        if (board) strcpy(a->w[a->n++], "board");
    }
    free(part);
}
static int has_all(const Words *a, const Words *of) { /* a has every word of the other */
    int yes = 1;
    for (int i = 0, k; i < of->n && yes; i++) { for (k = 0; k < a->n && strcmp(a->w[k], of->w[i]); k++) { } yes = k < a->n; }
    return yes;
}
static void sets(const Ready *v, const Words *a, Words *by, Buf *start) { /* what the words set, and which of them do. "earth => -": with this one it is not as simple */
    memset(by, 0, sizeof *by);
    for (const char *p = v->fits, *to, *next; *p; p = *next ? next + 3 : next) {
        next = strstr(p, " | ");
        if (!next) next = p + strlen(p);
        to = strstr(p, " => ");
        if (!to || to > next) break;
        Words w;
        words_in(p, (size_t)(to - p), &w);
        if (!w.n || !has_all(a, &w)) continue;
        if (to[4] == '-') break;
        for (int i = 0; i < w.n && by->n < 24; i++) strcpy(by->w[by->n++], w.w[i]);
        to += 4;
        char *what = xstrndup(to, strcspn(to, "=") + 1);
        if (!start->n || !strstr(start->s, what)) buf_fmt(start, "%s%.*s", start->n ? "; " : "", (int)(next - to), to); /* the first one that fits counts */
        free(what);
    }
}
static int to_see(const Words *a) { return a->show > 2 || (a->show == 2 && !a->text); }
int ready_asked(const char *said, const Ready **one, Buf *near, Buf *start) {
    Words a, b, by;
    int n, best = 0, same = 0, called = 0, at[4];
    const Ready *v = ready_all(&n), *found[4];
    *one = NULL;
    if (strlen(said) > 600) return 0;
    words_in(said, strlen(said), &a);
    if (a.picture) return 0;
    for (int i = 0; i < n; i++) {
        int most = 0, just = 0, first = 24;
        const char *const in[] = { v[i].name, v[i].title, v[i].asked, v[i].everyday };
        Buf set = { 0 };
        sets(&v[i], &a, &by, &set);
        for (int k = 0; k < 3 + to_see(&a); k++) for (const char *p = in[k]; *p;) {
            size_t len = k > 1 ? strcspn(p, ",") : strlen(p);
            int only = p[strspn(p, " ")] == '='; /* "=generator": not one for passwords */
            words_in(p, len, &b);
            p += len + (p[len] == ',');
            if (!b.n || !has_all(&a, &b) || (only && !has_all(&b, &a))) continue;
            if (b.n > most) { most = b.n; first = 24; }
            for (int j = 0; j < b.n && b.n == most; j++) for (int w = 0; w < first; w++) if (!strcmp(a.w[w], b.w[j])) first = w;
            for (int j = 0; j < by.n && b.n < 24; j++) strcpy(b.w[b.n++], by.w[j]);
            just |= has_all(&b, &a);
        }
        if (just && a.show && !a.more && !called++) { *one = &v[i]; start->n = 0; if (set.n) buf_str(start, set.s); }
        buf_free(&set);
        if (most < 1 + !to_see(&a) || most < best) continue; /* one word says little, unless it is to be shown */
        if (most > best) { best = most; same = 0; }
        int to = same < 4 ? same++ : 4;
        for (; to && at[to - 1] > first; to--) if (to < 4) { at[to] = at[to - 1]; found[to] = found[to - 1]; } /* what is said first counts most */
        if (to < 4) { at[to] = first; found[to] = &v[i]; }
    }
    if (called == 1) return 1;
    *one = NULL; start->n = 0;
    for (int i = 0; i < same; i++) buf_fmt(near, "%s%s", i ? ", " : "", found[i]->name);
    if (same) sets(found[0], &a, &by, start);
    return to_see(&a);
}

int ready_words(const char *said) {
    Words a;
    words_in(said, strlen(said), &a);
    return a.file && a.show < 2 && !a.play;
}

int ready_touched(const Ready *v, const char *said) {
    Words a;
    char t[TLEN];
    if (strlen(said) > 600) return 0;
    words_in(said, strlen(said), &a);
    for (const char *p = v->controls; *p;) {
        if (!next_term(&p, t) || stop_word(t) || among(t, EMPTY)) continue;
        for (int i = 0; i < a.n; i++) if (!strcmp(a.w[i], t)) return 1;
    }
    return a.more;
}

static const char *part_in(const char *line, const char *word, size_t n) { /* where its name stands in "NE555 LM555": "DIP8 GND TRIG ...", */
    const char *p = strchr(line, '"');
    for (p++; *p != '"'; p += strspn(p, " ")) {
        size_t k = strcspn(p, " \"");
        if (n >= k && !strncasecmp(word, p, k) && !isdigit((unsigned char)word[k])) return p;
        p += k;
    }
    return NULL;
}
void ready_pins(const char *said, Buf *out) {
    static const char *const MAKER[] = { "SN", "MC", "UA", "HEF", "HCF" };
    const Ready *v = ready_named("board-layout");
    const char *table = v ? strstr(v->html, "const PINS = {") : NULL, *end = table ? strstr(table, "\n};") : NULL, *given[4];
    Words a;
    words_in(said, strlen(said), &a);
    int told = 0;
    for (const char *w = said, *word; end && *(word = w);) {
        size_t n = 0;
        while (isalnum((unsigned char)w[n])) n++;
        w += n ? n : 1;
        if (n < 3 || (!a.wire && strspn(word, "0123456789") == n)) continue; /* a mere 555 is mostly just a number */
        for (int i = 0; i < 5; i++) { size_t k = strlen(MAKER[i]); if (!strncasecmp(word, MAKER[i], k) && isdigit((unsigned char)word[k])) { word += k; n -= k; break; } }
        for (const char *l = strchr(table, '\n'); l != end && told < 4; l = strchr(l + 1, '\n')) { /* one chip can come in two shapes */
            const char *name = part_in(l, word, n), *p = name ? strchr(strchr(name, '"') + 1, '"') + 1 : NULL;
            for (int i = 0; i < told; i++) if (given[i] == l) p = NULL;
            if (!p) continue;
            given[told] = l;
            buf_fmt(out, "%s%.*s (", told++ ? "; " : "", (int)strcspn(name, " \""), name);
            for (int no = 0; *p != '"'; no++) {
                size_t k = strcspn(p, " \"");
                if (!no) buf_fmt(out, "%.*s):", (int)k, p); else buf_fmt(out, "%s %d %.*s", no > 1 ? "," : "", no, (int)k, p);
                p += k; p += strspn(p, " ");
            }
        }
    }
}

void ready_page(const Ready *v, const char *start, Buf *out) {
    buf_str(out, READY_MARK "\n");
    if (start && start[strspn(start, " ;\t\r\n")]) {
        buf_str(out, "<meta name=\"start\" content=\"");
        for (; *start; start++) switch (*start) {
            case '&': buf_str(out, "&amp;"); break;
            case '"': buf_str(out, "&quot;"); break;
            case '<': buf_str(out, "&lt;"); break;
            case '>': buf_str(out, "&gt;"); break;
            case '\n': case '\r': buf_str(out, " "); break;
            default: buf_add(out, start, 1);
        }
        buf_str(out, "\">\n");
    }
    buf_str(out, v->html);
}
