#include "seen.h"
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define AROUND 2      /* lines shown on both sides of what is new */
#define WORTH 6       /* so many lines or more are left out together */
#define WIDEST 300    /* characters of a line that is only shown to say where something is */
#define EACH_NUMBER 5 /* in a program, every fifth line has its number: with one on each, a file takes a fifth more tokens */

/* ---- the lines of a text, and a number that tells each from others ---- */
typedef struct { const char *s; size_t n; } Line;
static Line *split(const char *text, int *n) {
    int room = 256, k = 0;
    Line *l = xmalloc(sizeof *l * (size_t)room);
    for (const char *p = text; *p;) {
        size_t len = strcspn(p, "\n");
        if (k == room) l = xrealloc(l, sizeof *l * (size_t)(room *= 2));
        l[k++] = (Line){ p, len - (len && p[len - 1] == '\r') };
        p += len;
        if (*p) p++;
    }
    *n = k;
    return l;
}
static uint64_t mark(Line l) { /* 36 bits, never 0: that is a line the model has not seen */
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < l.n; i++) h = (h ^ (unsigned char)l.s[i]) * 1099511628211ull;
    h = ((h ^ h >> 32) * 0x9e3779b97f4a7c15ull) >> 28;
    return h ? h : 1;
}
static uint64_t *marks(const Line *l, int n) {
    uint64_t *m = xmalloc(sizeof *m * (size_t)(n + 1));
    for (int i = 0; i < n; i++) m[i] = mark(l[i]);
    return m;
}

/* ---- kept with the messages ---- */
#define LETTERS 6 /* for each mark */
static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
static uint64_t *load(const Json *messages, const char *path, int *n) {
    const char *s = "";
    for (const Json *m = messages->child; m; m = m->next) {
        const Json *a = json_get(m, "saw");
        for (const Json *e = a ? a->child : NULL; e; e = e->next) if (!strcmp(json_str(e, "path", ""), path)) s = json_str(e, "lines", "");
    }
    *n = (int)(strlen(s) / LETTERS);
    uint64_t *m = xmalloc(sizeof *m * (size_t)(*n + 1));
    for (int i = 0; i < *n; i++) {
        m[i] = 0;
        for (int k = 0; k < LETTERS; k++) { const char *c = strchr(ALPHABET, *s++); m[i] = m[i] << 6 | (uint64_t)(c ? c - ALPHABET : 0); }
    }
    return m;
}
void seen_forget(Json *messages, const char *path) {
    for (Json *m = messages->child; m; m = m->next) {
        Json *a = json_get(m, "saw");
        if (!a) continue;
        for (Json **e = &a->child; path && *e;) {
            if (strcmp(json_str(*e, "path", ""), path)) { e = &(*e)->next; continue; }
            Json *old = *e;
            *e = old->next; old->next = NULL;
            json_free(old);
        }
        if (!path || !a->child) json_drop(m, "saw");
    }
}
static void save(Json *messages, Json *to, const char *path, const uint64_t *m, int n) {
    char *s = xmalloc((size_t)n * LETTERS + 1);
    for (int i = 0; i < n; i++) for (int k = 0; k < LETTERS; k++) s[i * LETTERS + k] = ALPHABET[m[i] >> (6 * (LETTERS - 1 - k)) & 63];
    s[(size_t)n * LETTERS] = 0;
    seen_forget(messages, path);
    if (!json_get(to, "saw")) json_set(to, "saw", json_arr());
    Json *e = json_obj();
    json_set_str(e, "path", path); json_set_str(e, "lines", s);
    json_push(json_get(to, "saw"), e);
    free(s);
}

/* Finds the lines the model knows in the file as it is now. at[i]: where line i stands among them, or -1. */
static void match(const uint64_t *old, int m, const uint64_t *now, int n, int *at) {
    int same = m == n, a = 0, b = 0;
    for (int i = 0; i < n; i++) at[i] = -1;
    for (int i = 0; same && i < n; i++) same = !old[i] || old[i] == now[i];
    if (same) { for (int i = 0; i < n; i++) if (old[i]) at[i] = i; return; }
    for (; a < m && a < n && old[a] == now[a]; a++) at[a] = a;
    for (; b < m - a && b < n - a && old[m - 1 - b] == now[n - 1 - b]; b++) at[n - 1 - b] = m - 1 - b;
    int p = m - a - b, q = n - a - b;
    if (!p || !q || (long long)p * q > 4000000) return; /* too much has changed to look for what stayed */
    const uint64_t *x = old + a, *y = now + a;
    size_t w = (size_t)q + 1;
    uint16_t *l = calloc((size_t)(p + 1) * w, sizeof *l); /* how many lines the rest of both has in common */
    if (!l) return;
    for (int i = p - 1; i >= 0; i--) for (int j = q - 1; j >= 0; j--) {
        size_t c = (size_t)i * w + (size_t)j;
        l[c] = x[i] == y[j] ? (uint16_t)(1 + l[c + w + 1]) : l[c + w] > l[c + 1] ? l[c + w] : l[c + 1];
    }
    for (int i = 0, j = 0; i < p && j < q;) {
        size_t c = (size_t)i * w + (size_t)j;
        if (x[i] == y[j]) at[a + j++] = a + i++; else if (l[c + w] >= l[c + 1]) i++; else j++;
    }
    free(l);
}

int seen_numbered(const char *path) {
    static const char CODE[] = " c h cc cpp cxx hpp hh m mm cs java kt kts swift go rs zig d js mjs cjs ts tsx jsx vue svelte html htm css scss less php py pyi pyw rb pl pm lua r jl sh bash zsh fish ps1 bat cmd"
                               " sql asm s v sv vhd vhdl ino pde dart scala clj hs ml fs ex exs erl lisp el scm tcl f f90 pas vb gd glsl hlsl vert frag cu cl cmake mk gradle nix tf proto ";
    const char *dot = strrchr(path, '.');
    char k[12] = " ";
    size_t n = 1;
    if (!dot || strchr(dot, '/') || strlen(dot + 1) > 8) return 0;
    while (*++dot) k[n++] = (char)tolower((unsigned char)*dot);
    k[n++] = ' '; k[n] = 0;
    return n > 2 && strstr(CODE, k) != NULL;
}
static void put_line(Buf *out, const Line *l, int i, int *number, size_t show) { /* number: -1: none in this file, 1: this line has it in any case */
    if (*number > 0 || (!*number && (i + 1) % EACH_NUMBER == 0)) buf_fmt(out, "%d\t", i + 1);
    if (*number > 0) *number = 0;
    buf_add(out, l[i].s, show);
    buf_str(out, show < l[i].n ? " [line cut]\n" : "\n");
}

int seen_show(Json *messages, Json *to, const char *path, const char *text, int start, int lines, int again, size_t most, Buf *out) {
    int n, m, less = 0, first_number = seen_numbered(path) ? 1 : -1, number = first_number;
    Line *l = split(text, &n);
    size_t base = out->n;
    if (start < 1) start = 1;
    if (!n) buf_str(out, "(empty file)"); else if (start > n) buf_fmt(out, "The file has only %d lines.", n);
    if (start > n) { free(l); return 0; }
    uint64_t *now = marks(l, n), *old = load(messages, path, &m);
    int *at = xmalloc(sizeof *at * (size_t)n), first = start - 1, end = lines > 0 && lines < n - first ? first + lines : n;
    char *say = calloc((size_t)n, 1); /* 1: this line is shown, 2: it was, all of it */
    if (!say) abort();
    match(old, m, now, n, at);
    for (int i = first; i < end; i++) {
        int gone = i && at[i] >= 0 && at[i - 1] >= 0 && at[i] > at[i - 1] + 1; /* something was taken out before this line */
        if (at[i] >= 0 && !gone && !again) continue;
        for (int k = i - AROUND; k < i + AROUND + (at[i] < 0); k++) if (k >= first && k < end) say[k] = 1;
    }
    for (int i = first; i < end;) { /* a few lines are shown as quickly as named */
        int k = i;
        while (k < end && !say[k]) k++;
        if (k - i < WORTH && !(i == first && k == end)) memset(say + i, 1, (size_t)(k - i));
        i = k + 1;
    }
    if (number < 0 && first && say[first]) buf_fmt(out, "[from line %d]\n", start);
    for (int i = first; i < end;) {
        if (!say[i]) {
            int k = i;
            while (k < end && !say[k]) k++;
            less = 1; number = first_number;
            if (i == first && k == end) buf_fmt(out, "%s has not changed: you have lines %d-%d above, just as they are now.", path, i + 1, k);
            else buf_fmt(out, "[lines %d-%d have not changed, you have them above]\n", i + 1, k);
            i = k;
            continue;
        }
        int gone = 0;
        if (i && at[i] >= 0 && at[i - 1] >= 0) for (int k = at[i - 1] + 1; k < at[i]; k++) gone += old[k] != 0;
        if (gone) buf_fmt(out, "[%d line%s that stood here %s gone]\n", gone, gone > 1 ? "s" : "", gone > 1 ? "are" : "is");
        size_t show = l[i].n, had = out->n - base;
        if (had + 80 > most) { buf_fmt(out, "... more follows; read again with start=%d\n", i + 1); break; }
        if (show > most - had - 60) show = utf8_cut(l[i].s, most - had - 60);
        put_line(out, l, i, &number, show);
        if (show == l[i].n) say[i] = 2;
        i++;
    }
    for (int i = 0; i < n; i++) if (at[i] < 0 && say[i] != 2) now[i] = 0;
    save(messages, to, path, now, n);
    free(l); free(now); free(old); free(at); free(say);
    return less;
}

void seen_wrote(Json *messages, Json *to, const char *path, const char *text) {
    int n;
    Line *l = split(text, &n);
    uint64_t *m = marks(l, n);
    save(messages, to, path, m, n);
    free(l); free(m);
}

void seen_edited(Json *messages, Json *to, const char *path, const char *as, const char *was, const char *now, size_t at, size_t len, Buf *out) {
    int n, nw, m, a = 0, b;
    Line *l = split(now, &n), *w = split(was, &nw);
    uint64_t *mine = load(messages, as, &m), *before = marks(w, nw), *after = marks(l, n);
    int *known = xmalloc(sizeof *known * (size_t)(nw + 1));
    match(mine, m, before, nw, known);
    while (a + 1 < n && (size_t)(l[a + 1].s - now) <= at) a++;
    for (b = a; b + 1 < n && (size_t)(l[b + 1].s - now) < at + len; b++);
    for (int i = 0; i < n; i++) { /* it wrote the lines from a to b; around them it knows what it knew */
        int k = i < a ? i : i + nw - n;
        int shown = i >= a - AROUND && i <= b + AROUND && l[i].n <= WIDEST;
        if ((i < a || i > b) && !shown && (k < 0 || k >= nw || known[k] < 0)) after[i] = 0;
    }
    save(messages, to, path, after, n);
    int from = a > AROUND ? a - AROUND : 0, end = b + AROUND < n ? b + AROUND + 1 : n, first_number = seen_numbered(path) ? 1 : -1, number = first_number;
    if (n && number < 0 && from) buf_fmt(out, " From line %d on it now says:\n", from + 1); else if (n) buf_str(out, " Now it says:\n");
    for (int i = from; i < end; i++) {
        if (b - a > 11 && i > a + 3 && i < b - 2) { if (i == a + 4) { buf_str(out, "[...]\n"); number = first_number; } continue; }
        put_line(out, l, i, &number, l[i].n > WIDEST ? utf8_cut(l[i].s, WIDEST) : l[i].n);
    }
    free(l); free(w); free(mine); free(before); free(after); free(known);
}

/* ---- text that was not copied exactly ---- */
static Line bare(Line l) { /* without the space around it */
    while (l.n && isspace((unsigned char)*l.s)) l.s++, l.n--;
    while (l.n && isspace((unsigned char)l.s[l.n - 1])) l.n--;
    return l;
}
static int alike(Line a, Line b) { a = bare(a); b = bare(b); return a.n == b.n && !memcmp(a.s, b.s, a.n); }
static size_t indent(Line l) { return (size_t)(bare(l).s - l.s); }
static char *no_numbers(const char *s) { /* without the numbers read_file puts before lines */
    Buf b = { 0 };
    int n, had = 0;
    Line *l = split(s, &n);
    for (int i = 0; i < n; i++) {
        size_t d = 0;
        while (d < l[i].n && isdigit((unsigned char)l[i].s[d])) d++;
        if (d && d < l[i].n && l[i].s[d] == '\t') d++, had++; else d = 0;
        buf_add(&b, l[i].s + d, l[i].n - d);
        if (i + 1 < n || (*s && s[strlen(s) - 1] == '\n')) buf_str(&b, "\n");
    }
    free(l);
    if (!had) { buf_free(&b); return xstrdup(s); }
    return buf_take(&b);
}
long seen_find(const char *path, const char *text, const char *old, const char *new_text, size_t *n, char **with, Buf *out) {
    char *o = no_numbers(old), *w = no_numbers(new_text);
    const char *hit = *o ? strstr(text, o) : NULL;
    long found = -1;
    int nt, no, nw, best = 0, where = 0, whole = 0, place = 0, from = 0, blank = 0;
    if (hit && !strstr(hit + 1, o)) { *n = strlen(o); *with = w; free(o); return hit - text; }
    Line *t = split(text, &nt), *l = split(o, &no), *v = split(w, &nw);
    while (from < no && !bare(l[from]).n) from++;
    int cut = 0;
    while (no > from && !bare(l[no - 1]).n) no--, cut++;
    int need = no - from;
    for (int i = 0; need && i < nt; i++) { /* the place where most of its lines are */
        int k = 0;
        for (int j = 0; j < need && i + j < nt; j++) k += bare(l[from + j]).n && alike(t[i + j], l[from + j]);
        int all = i + need <= nt;
        for (int j = 0; j < need && all; j++) all = alike(t[i + j], l[from + j]);
        if (all) whole++, place = i;
        if (k > best) { best = k; where = i; }
    }
    if (whole == 1 && need) { /* all of them, but set in by more or less: then so is the new text, if it is by the same on each line */
        size_t mine = indent(l[from]), its = indent(t[place]);
        int fits = 1;
        for (int j = 0; j < need && fits; j++) {
            Line x = l[from + j], y = t[place + j];
            size_t a = indent(x), b = indent(y);
            if (!bare(x).n) continue;
            fits = a >= mine && b >= its && a - mine == b - its && !memcmp(x.s + mine, y.s + its, a - mine);
        }
        if (fits) {
            Buf b = { 0 };
            buf_add(&b, "", 0);
            while (blank < from && blank < nw && !bare(v[blank]).n) blank++; /* empty lines at both ends were left out of the old text, too */
            while (cut && nw > blank && !bare(v[nw - 1]).n) nw--, cut--;
            for (int j = blank; j < nw; j++) {
                Line x = v[j];
                if (bare(x).n) {
                    size_t skip = indent(x) < mine ? indent(x) : mine;
                    buf_add(&b, t[place].s, its); buf_add(&b, x.s + skip, x.n - skip);
                }
                if (j + 1 < nw) buf_str(&b, "\n");
            }
            Line last = t[place + need - 1];
            found = t[place].s - text;
            *n = (size_t)(last.s + last.n - t[place].s);
            *with = buf_take(&b);
        }
    }
    if (found < 0 && best && best * 3 >= need) {
        int a = where > AROUND ? where - AROUND : 0, b = where + (need < 40 ? need : 40) + AROUND, number = seen_numbered(path) ? 1 : -1;
        for (int i = a; i < b && i < nt; i++) put_line(out, t, i, &number, t[i].n > WIDEST ? utf8_cut(t[i].s, WIDEST) : t[i].n);
    }
    free(t); free(l); free(v); free(o); free(w);
    return found;
}
