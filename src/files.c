/* Project files: safe paths, text extraction and ranked search (BM25). */
#include "files.h"
#include "ready.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FILES 20000
#define MAX_FILE (32u << 20)   /* bytes on disk */
#define MAX_TEXT (8u << 20)    /* text kept from one file */
#define MAX_PICTURE (12u << 20)
#define MAX_SCAN (96u << 20)   /* text read in one search */

static char *cache_root;
void files_cache_dir(const char *dir) { free(cache_root); cache_root = xstrdup(dir); make_dirs(dir); }

char *project_path(const char *root, const char *rel, int make) {
    char base[PATH_MAX], real[PATH_MAX];
    if (!rel || !*rel || !realpath(root, base)) return NULL;
    size_t bl = strlen(base);
    if (rel[0] == '/') { /* accept an absolute path that is already inside */
        if (strncmp(rel, base, bl) || (rel[bl] && rel[bl] != '/')) return NULL;
        rel += bl;
        while (*rel == '/') rel++;
        if (!*rel) rel = ".";
    }
    for (const char *p = rel; *p;) {
        size_t n = strcspn(p, "/");
        if (n == 2 && p[0] == '.' && p[1] == '.') return NULL;
        p += n; while (*p == '/') p++;
    }
    for (const char *p = rel; *p; p++) if ((unsigned char)*p < 32) return NULL;
    Buf b = { 0 };
    buf_fmt(&b, "%s/%s", base, rel);
    while (b.n > 1 && b.s[b.n - 1] == '/') b.s[--b.n] = 0;
    /* Check the deepest part that exists, so links cannot lead outside, and
     * check it before creating anything. */
    char *probe = xstrdup(b.s);
    struct stat st;
    while (lstat(probe, &st) && errno == ENOENT) { char *s = strrchr(probe, '/'); if (!s || s == probe) break; *s = 0; }
    int ok = realpath(probe, real) && !strncmp(real, base, bl) && (!real[bl] || real[bl] == '/');
    free(probe);
    if (!ok) { buf_free(&b); return NULL; }
    if (make) { char *s = strrchr(b.s, '/'); *s = 0; ok = make_dirs(b.s); *s = '/'; if (!ok) { buf_free(&b); return NULL; } }
    return buf_take(&b);
}

char *file_unused(const char *root, const char *rel) {
    const char *base = strrchr(rel, '/'), *dot = strrchr(base ? base + 1 : rel, '.');
    size_t stem = dot && dot > (base ? base + 1 : rel) ? (size_t)(dot - rel) : strlen(rel);
    for (int i = 1;; i++) {
        Buf b = { 0 }, full = { 0 };
        struct stat st;
        if (i == 1) buf_str(&b, rel); else buf_fmt(&b, "%.*s-%d%s", (int)stem, rel, i, rel + stem);
        buf_fmt(&full, "%s/%s", root, b.s);
        int taken = !lstat(full.s, &st);
        buf_free(&full);
        if (!taken) return buf_take(&b);
        buf_free(&b);
    }
}
char *file_named(const char *words) {
    Buf b = { 0 };
    for (const char *p = words; *p && b.n < 48 + 3; p++) { /* as far as the end of a letter that begins within the 48 */
        unsigned char c = (unsigned char)*p;
        char low = (char)tolower(c);
        if (c == 0xE2 && (unsigned char)p[1] == 0x80 && p[2]) { /* a long dash, a quotation mark: as with the plain ones */
            p += 2; c = (unsigned char)*p == 0x99 ? '\'' : ' ';
        }
        if (isalnum(c) || c & 0x80) buf_add(&b, c & 0x80 ? p : &low, 1);
        else if (b.n && b.s[b.n - 1] != '-' && c != '\'') buf_str(&b, "-"); /* "Earth's pull" gives earths-pull */
    }
    if (b.n) b.n = utf8_cut(b.s, 48);
    while (b.n && b.s[b.n - 1] == '-') b.n--;
    if (!b.n) buf_str(&b, "untitled"); else b.s[b.n] = 0;
    return buf_take(&b);
}
int file_copy(const char *from, const char *to) {
    int in = open(from, O_RDONLY | O_CLOEXEC | O_NOFOLLOW), ok = in >= 0;
    struct stat st;
    if (!ok || fstat(in, &st) || !S_ISREG(st.st_mode)) { if (ok) close(in); return 0; }
    Buf t = { 0 };
    buf_fmt(&t, "%s.fred-XXXXXX", to);
    int out = mkstemp(t.s);
    ok = out >= 0;
    char part[65536];
    ssize_t n = 0;
    while (ok && (n = read(in, part, sizeof part)) > 0) for (ssize_t at = 0, w; ok && at < n; at += w) if ((w = write(out, part + at, (size_t)(n - at))) <= 0) { ok = 0; w = 0; }
    close(in);
    if (out >= 0) { if (n || fchmod(out, 0644) || (ok && fsync(out))) ok = 0; if (close(out)) ok = 0; }
    if (ok && rename(t.s, to)) ok = 0;
    if (!ok && out >= 0) unlink(t.s);
    buf_free(&t);
    return ok;
}
static int take_away(const char *path, const struct stat *st, int kind, struct FTW *at) { (void)st; (void)kind; (void)at; return remove(path); }
int folder_remove(const char *path) { return !nftw(path, take_away, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT); }

static int ends(const char *s, const char *suf) { size_t a = strlen(s), b = strlen(suf); return a >= b && !strcasecmp(s + a - b, suf); }

/* ---- pictures ---- */
/* What these bytes are, if they are a picture a browser can show. The engine reads fewer kinds
 * than that: picture_uri turns away the ones it cannot. Every kind show_picture keeps in the
 * project has to be here, or the chat would ask for a picture that is there and be turned away. */
const char *picture_type(const char *d, size_t n) {
    if (n > 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return "image/png";
    if (n > 3 && !memcmp(d, "\xff\xd8\xff", 3)) return "image/jpeg";
    if (n > 6 && (!memcmp(d, "GIF87a", 6) || !memcmp(d, "GIF89a", 6))) return "image/gif";
    if (n > 26 && !memcmp(d, "BM", 2)) return "image/bmp";
    if (n > 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) return "image/webp";
    return NULL;
}
/* The kind of picture a file holds, by its first bytes and not by its name. NULL if it is none. */
const char *picture_of(const char *path, const char **why) {
    char head[32] = { 0 };
    struct stat st;
    FILE *f;
    size_t n = 0;
    if (stat(path, &st) || !S_ISREG(st.st_mode)) { *why = "no such file"; return NULL; }
    if ((f = fopen(path, "rb"))) { n = fread(head, 1, sizeof head, f); fclose(f); }
    const char *type = picture_type(head, n);
    if (!type) *why = "it is not a PNG, JPEG, GIF, BMP or WebP picture";
    return type;
}
/* Why the engine cannot be given this picture, although the chat can show it. NULL if it can. */
const char *picture_unseen(const char *path) {
    struct stat st;
    const char *why = NULL, *type = picture_of(path, &why);
    if (!type) return why;
    if (!strcmp(type, "image/webp")) return "it is a WebP, and the engine reads PNG, JPEG, GIF and BMP";
    if (!stat(path, &st) && (unsigned long long)st.st_size > MAX_PICTURE) return "it is over 12 MB";
    return NULL;
}
int picture_name(const char *p) {
    static const char *const E[] = { ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp", ".heic", ".tif", ".tiff" };
    for (size_t i = 0; i < sizeof E / sizeof *E; i++) if (ends(p, E[i])) return 1;
    return 0;
}
char *picture_uri(const char *path, const char **why) {
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = 0;
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode)) { *why = "no such file"; return NULL; }
    if ((unsigned long long)st.st_size > MAX_PICTURE) { *why = "the picture is over 12 MB"; return NULL; }
    char *d = file_read(path, MAX_PICTURE, &n);
    const char *type = d ? picture_type(d, n) : NULL;
    /* The chat shows a WebP; the engine cannot read one, so it never gets that far. */
    if (type && !strcmp(type, "image/webp")) { free(d); *why = "Fred cannot look at a WebP picture, only at a PNG, JPEG, GIF or BMP"; return NULL; }
    if (!type) { free(d); *why = "it is not a PNG, JPEG, GIF or BMP picture"; return NULL; }
    char *out = xmalloc(32 + (n + 2) / 3 * 4), *o = out + sprintf(out, "data:%s;base64,", type);
    const unsigned char *s = (const unsigned char *)d;
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned)s[i] << 16 | (i + 1 < n ? (unsigned)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
        *o++ = A[v >> 18]; *o++ = A[v >> 12 & 63]; *o++ = i + 1 < n ? A[v >> 6 & 63] : '='; *o++ = i + 2 < n ? A[v & 63] : '=';
    }
    *o = 0;
    free(d);
    return out;
}

/* Word and slide XML: keep text, turn paragraph ends into newlines. */
static char *strip_xml(const char *x) {
    static const struct { const char *e; const char *c; } ENT[] = { {"&amp;","&"},{"&lt;","<"},{"&gt;",">"},{"&quot;","\""},{"&apos;","'"} };
    Buf b = { 0 };
    buf_add(&b, "", 0);
    while (*x) {
        if (*x == '<') {
            if (!strncmp(x, "</w:p>", 6) || !strncmp(x, "</a:p>", 6) || !strncmp(x, "</text:p>", 9) || !strncmp(x, "</text:h>", 9) || !strncmp(x, "<w:br", 5)) buf_str(&b, "\n");
            else if (!strncmp(x, "<w:tab/>", 8) || !strncmp(x, "</w:tc>", 7) || !strncmp(x, "<text:tab", 9)) buf_str(&b, "\t");
            else if (!strncmp(x, "<text:s", 7)) buf_str(&b, " ");
            while (*x && *x != '>') x++;
            if (*x) x++;
            continue;
        }
        if (*x == '&') {
            int hit = 0;
            for (size_t i = 0; i < 5 && !hit; i++) if (!strncmp(x, ENT[i].e, strlen(ENT[i].e))) { buf_str(&b, ENT[i].c); x += strlen(ENT[i].e); hit = 1; }
            if (hit) continue;
        }
        buf_add(&b, x++, 1);
    }
    return buf_take(&b);
}

static uint64_t hash(const char *s) { uint64_t h = 14695981039346656037ull; for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ull; return h; }

/* A compiled program for Linux, Windows, the Mac or Android, by its first bytes. */
static int compiled(const char *path) {
    unsigned char b[4] = { 0 };
    FILE *f = fopen(path, "rbe");
    size_t n = f ? fread(b, 1, sizeof b, f) : 0;
    if (f) fclose(f);
    return n == 4 && (!memcmp(b, "\177ELF", 4) || (b[0] == 'M' && b[1] == 'Z') || !memcmp(b, "dex\n", 4) || ends(path, ".apk")
        || ((b[0] | 1) == 0xcf && b[1] == 0xfa && b[2] == 0xed && b[3] == 0xfe) || !memcmp(b, "\xca\xfe\xba\xbe", 4));
}

int file_document(const char *path) { return ends(path, ".pdf") || ends(path, ".docx") || ends(path, ".pptx") || ends(path, ".odt"); }
char *file_text(const char *path, const char **why) {
    const char *dummy;
    if (!why) why = &dummy;
    struct stat st;
    *why = "no such file";
    if (stat(path, &st)) return NULL;
    if (S_ISDIR(st.st_mode)) { *why = "that is a folder"; return NULL; }
    if (!S_ISREG(st.st_mode)) return NULL;
    if ((unsigned long long)st.st_size > MAX_FILE) { *why = "the file is over 32 MB"; return NULL; }
    if (!file_document(path)) {
        size_t n = 0;
        char *t = file_read(path, MAX_TEXT, &n);
        if (t && !memchr(t, 0, n)) return t;
        *why = compiled(path) ? "it is a compiled program, not text" : t ? "not a text file" : "the file could not be read or is over 8 MB";
        free(t);
        return NULL;
    }
    Buf key = { 0 }, cache = { 0 }, out = { 0 };
    buf_fmt(&key, "%s|%lld|%lld.%09ld", path, (long long)st.st_size, (long long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
    if (cache_root) {
        buf_fmt(&cache, "%s/%016llx.txt", cache_root, (unsigned long long)hash(key.s));
        char *t = file_read(cache.s, MAX_TEXT * 2u, NULL);
        if (t) { buf_free(&key); buf_free(&cache); return t; }
    }
    buf_free(&key);
    char *p = (char *)path;
    int pdf = ends(path, ".pdf"), docx = ends(path, ".docx"), pptx = ends(path, ".pptx");
    char *a_pdf[] = { "pdftotext", "-q", "-enc", "UTF-8", p, "-", NULL };
    char *a_docx[] = { "unzip", "-p", p, "word/document.xml", NULL };
    char *a_pptx[] = { "unzip", "-p", p, "ppt/slides/slide*.xml", NULL };
    char *a_odt[] = { "unzip", "-p", p, "content.xml", NULL };
    int rc = run_capture(pdf ? a_pdf : docx ? a_docx : pptx ? a_pptx : a_odt, NULL, 0, 60000, MAX_TEXT, NULL, &out);
    if (rc) { /* 127: the helper is missing */
        buf_free(&out); buf_free(&cache);
        *why = rc == 127 ? (pdf ? "PDF support needs poppler-utils" : "Word support needs unzip") : "the document is damaged, locked or too slow to read";
        return NULL;
    }
    char *t = buf_take(&out);
    if (!pdf) { char *x = strip_xml(t); free(t); t = x; }
    else for (char *c = t; *c; c++) if (*c == '\f') *c = '\n';
    if (!t[strspn(t, " \t\r\n")]) { free(t); buf_free(&cache); *why = "no text inside; it may be a scan"; return NULL; }
    if (cache.s) file_write(cache.s, t, strlen(t));
    buf_free(&cache);
    return t;
}

typedef struct { FileInfo *v; int n, cap; } List;
static int skip_dir(const char *n) {
    static const char *const S[] = { "node_modules", "__pycache__", "venv", "target", "dist", "build", "vendor" };
    if (n[0] == '.') return 1;
    for (size_t i = 0; i < sizeof S / sizeof *S; i++) if (!strcmp(n, S[i])) return 1;
    return 0;
}
static void walk(const char *root, List *l) { /* folder by folder, the upper ones first */
    int n = 1;
    char **todo = xmalloc(sizeof *todo);
    todo[0] = xstrdup("");
    for (int i = 0; i < n; i++) {
        const char *rel = todo[i];
        Buf d = { 0 };
        buf_fmt(&d, "%s%s%s", root, *rel ? "/" : "", rel);
        DIR *dir = l->n < MAX_FILES ? opendir(d.s) : NULL;
        struct dirent *e;
        while (dir && (e = readdir(dir)) && l->n < MAX_FILES) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || strstr(e->d_name, ".fred-")) continue;
            Buf r = { 0 };
            buf_fmt(&r, "%s%s%s", rel, *rel ? "/" : "", e->d_name);
            struct stat st;
            if (fstatat(dirfd(dir), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) { /* vanished */ }
            else if (S_ISDIR(st.st_mode) && !skip_dir(e->d_name) && n < MAX_FILES) { todo = xrealloc(todo, (size_t)(n + 1) * sizeof *todo); todo[n++] = xstrdup(r.s); rel = todo[i]; }
            else if (S_ISREG(st.st_mode)) {
                if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 64; l->v = xrealloc(l->v, (size_t)l->cap * sizeof *l->v); }
                l->v[l->n++] = (FileInfo){ xstrdup(r.s), st.st_size, st.st_mtim.tv_sec };
            }
            buf_free(&r);
        }
        if (dir) closedir(dir);
        buf_free(&d);
    }
    for (int i = 0; i < n; i++) free(todo[i]);
    free(todo);
}
static int by_path(const void *a, const void *b) { return strcmp(((const FileInfo *)a)->path, ((const FileInfo *)b)->path); }
FileInfo *project_files(const char *root, int *n) {
    List l = { 0 };
    walk(root, &l);
    if (l.n) qsort(l.v, (size_t)l.n, sizeof *l.v, by_path);
    *n = l.n;
    return l.v;
}
int files_old(const char *p) { return !strncmp(p, "_archive/", 9) || strstr(p, "/_archive/"); }
void files_free(FileInfo *f, int n) { for (int i = 0; i < n; i++) free(f[i].path); free(f); }

/* ---- search ---- */
#define TERMS 24
size_t next_term(const char **s, char *t) { /* lowercase word, camelCase split, light stemming */
    const char *p = *s;
    while (*p && !isalnum((unsigned char)*p) && !((unsigned char)*p & 0x80)) p++;
    size_t n = 0;
    int low = 0;
    while (*p && (isalnum((unsigned char)*p) || ((unsigned char)*p & 0x80))) {
        if (isupper((unsigned char)*p) && low) break;
        low = islower((unsigned char)*p) != 0;
        if (n < TLEN - 1) t[n++] = (char)tolower((unsigned char)*p);
        p++;
    }
    t[n] = 0;
    *s = p;
    if (n > 5 && !strcmp(t + n - 3, "ing")) t[n -= 3] = 0;
    else if (n > 4 && (!strcmp(t + n - 2, "ed") || !strcmp(t + n - 2, "es"))) t[n -= 2] = 0;
    else if (n > 3 && t[n - 1] == 's' && t[n - 2] != 's') t[--n] = 0;
    if (n > 3 && t[n - 1] == 'e') t[--n] = 0;
    return n;
}
int stop_word(const char *t) {
    static const char S[] = " a an and are as at be been but by can could did do does for from had has hav how i if in into is it its just me my of on or our pleas should so tell than that th the their them then ther these they this to us was we wer what when wher which who why will with would you your about fil document say explain show summariz http https www com ";
    char k[TLEN + 2];
    snprintf(k, sizeof k, " %s ", t);
    return strstr(S, k) != NULL;
}
typedef struct { int file, line; size_t at, len; int words; uint16_t tf[TERMS]; double score; } Chunk;
static int by_score(const void *a, const void *b) {
    const Chunk *x = a, *y = b;
    if (x->score != y->score) return x->score < y->score ? 1 : -1;
    return x->file != y->file ? x->file - y->file : x->line - y->line;
}

/* Words of the query worth looking for. One letter or digit says next to nothing, so it counts only if that is all there is. */
static int terms_of(const char *query, char q[TERMS][TLEN]) {
    char t[TLEN];
    int nq = 0, n = 0;
    for (const char *p = query; *p && nq < TERMS;) {
        if (!next_term(&p, t) || stop_word(t)) continue;
        int dup = 0;
        for (int i = 0; i < nq; i++) dup |= !strcmp(q[i], t);
        if (!dup) strcpy(q[nq++], t);
    }
    for (int i = 0; i < nq; i++) if (q[i][1]) { if (n < i) strcpy(q[n], q[i]); n++; }
    return n ? n : nq;
}
typedef struct { Chunk *c; size_t n, cap; double words; int df[TERMS]; } Index;
/* Cuts a text near every "each" bytes, on a line end when there is one, and counts the terms in each piece. */
static void index_text(Index *x, int file, const char *text, size_t each, const char *name, char q[TERMS][TLEN], int nq) {
    char t[TLEN];
    size_t len = strlen(text), at = 0;
    int line = 1;
    while (at < len) {
        size_t n = len - at;
        if (n > each) {
            size_t k = each;
            while (k > each / 2 && text[at + k - 1] != '\n') k--;
            n = k > each / 2 ? k : utf8_cut(text + at, each);
            if (!n) n = each;
        }
        if (x->n == x->cap) { x->cap = x->cap ? x->cap * 2 : 256; x->c = xrealloc(x->c, x->cap * sizeof *x->c); }
        Chunk *k = &x->c[x->n++];
        memset(k, 0, sizeof *k);
        k->file = file; k->line = line; k->at = at; k->len = n;
        char *part = xstrndup(text + at, n);
        for (const char *p = part; *p;) {
            if (!next_term(&p, t)) continue;
            k->words++;
            for (int j = 0; j < nq; j++) if (!strcmp(q[j], t) && k->tf[j] < UINT16_MAX) k->tf[j]++;
        }
        for (const char *p = name; *p;) if (next_term(&p, t)) for (int j = 0; j < nq; j++) if (!strcmp(q[j], t) && k->tf[j] < 60000) k->tf[j] += 1;
        for (int j = 0; j < nq; j++) x->df[j] += k->tf[j] > 0;
        x->words += k->words;
        for (size_t i = 0; i < n; i++) line += text[at + i] == '\n';
        free(part);
        at += n;
    }
}
static void rank(Index *x, int nq) { /* best first */
    double avg = x->n ? x->words / (double)x->n : 1;
    if (avg < 1) avg = 1;
    for (size_t i = 0; i < x->n; i++) for (int j = 0; j < nq; j++) if (x->c[i].tf[j]) {
        double idf = log(1 + ((double)x->n - x->df[j] + 0.5) / (x->df[j] + 0.5)), tf = x->c[i].tf[j];
        x->c[i].score += idf * tf * 2.2 / (tf + 1.2 * (0.25 + 0.75 * x->c[i].words / avg));
    }
    if (x->n) qsort(x->c, x->n, sizeof *x->c, by_score);
}

int project_search(const char *root, const char *skip, const char *query, int hits, size_t each, Buf *out, Json *sources) {
    char q[TERMS][TLEN];
    int nq = terms_of(query, q), nf = 0, found = 0;
    if (!nq) return 0;
    FileInfo *f = project_files(root, &nf);
    Index x = { 0 };
    size_t scanned = 0;
    for (int i = 0; i < nf && scanned < MAX_SCAN; i++) {
        if (skip && !strncmp(f[i].path, skip, strlen(skip))) continue;
        Buf path = { 0 };
        buf_fmt(&path, "%s/%s", root, f[i].path);
        char *text = file_text(path.s, NULL);
        buf_free(&path);
        if (!text) continue;
        size_t n = strlen(text);
        scanned += n;
        if (!memmem(text, n < 600 ? n : 600, READY_MARK, sizeof READY_MARK - 1)) index_text(&x, i, text, each, f[i].path, q, nq); /* a visual that came with Fred is nobody's work here */
        free(text);
    }
    rank(&x, nq);
    Chunk *c = x.c;
    size_t now = 0; /* results of earlier runs count only if nothing else fits */
    while (now < x.n && files_old(f[c[now].file].path)) now++;
    if (now < x.n && c[now].score > 0) for (size_t i = 0; i < x.n; i++) if (files_old(f[c[i].file].path)) c[i].score = 0;
    double best = 0;
    for (size_t i = 0; i < x.n && found < hits; i++) {
        if (c[i].score <= 0) continue;
        if (!found) best = c[i].score;
        else if (c[i].score < best * 0.35) break;
        Buf path = { 0 };
        buf_fmt(&path, "%s/%s", root, f[c[i].file].path);
        char *text = file_text(path.s, NULL);
        buf_free(&path);
        if (!text || strlen(text) < c[i].at + c[i].len) { free(text); continue; }
        buf_fmt(out, "[%s, line %d]\n", f[c[i].file].path, c[i].line);
        buf_add(out, text + c[i].at, c[i].len);
        if (out->s[out->n - 1] != '\n') buf_str(out, "\n");
        buf_str(out, "\n");
        free(text);
        if (sources) { Buf s = { 0 }; buf_fmt(&s, "%s:%d", f[c[i].file].path, c[i].line); json_push(sources, json_new_str(s.s)); buf_free(&s); }
        found++;
    }
    free(c);
    files_free(f, nf);
    return found;
}

int texts_best(const char *const *names, const char *const *texts, int n, const char *query, size_t each, int *order, size_t *at, size_t *len) {
    char q[TERMS][TLEN];
    int nq = terms_of(query, q), found = 0;
    if (!nq) return 0;
    Index x = { 0 };
    for (int i = 0; i < n; i++) index_text(&x, i, texts[i], each, names ? names[i] : "", q, nq);
    rank(&x, nq);
    for (size_t i = 0; i < x.n && x.c[i].score > 0; i++) {
        int have = 0;
        for (int k = 0; k < found && !have; k++) have = order[k] == x.c[i].file;
        if (have) continue;
        order[found] = x.c[i].file; at[found] = x.c[i].at; len[found++] = x.c[i].len;
    }
    free(x.c);
    return found;
}

static int by_place(const void *a, const void *b) { const Chunk *x = a, *y = b; return (x->at > y->at) - (x->at < y->at); }
int text_passages(const char *text, const char *query, size_t each, size_t max, Buf *out) {
    char q[TERMS][TLEN];
    int nq = terms_of(query, q);
    if (!nq) return 0;
    Index x = { 0 };
    index_text(&x, 0, text, each, "", q, nq);
    rank(&x, nq);
    size_t n = 0, sum = 0;
    while (n < x.n && x.c[n].score > 0 && (!n || (sum + x.c[n].len <= max && x.c[n].score >= x.c[0].score * 0.25))) sum += x.c[n++].len;
    if (n) qsort(x.c, n, sizeof *x.c, by_place);
    size_t end = 0;
    for (size_t i = 0; i < n; i++) {
        if (x.c[i].at != end) buf_str(out, "\n[...]\n");
        buf_add(out, text + x.c[i].at, x.c[i].len);
        end = x.c[i].at + x.c[i].len;
    }
    if (n && text[end]) buf_str(out, "\n[...]\n");
    free(x.c);
    return n > 0;
}
