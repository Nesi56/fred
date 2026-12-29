/* Project files: safe paths, text extraction and ranked search (BM25). */
#include "files.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FILES 5000
#define MAX_FILE (32u << 20)   /* bytes on disk */
#define MAX_TEXT (8u << 20)    /* text kept from one file */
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

static int ends(const char *s, const char *suf) { size_t a = strlen(s), b = strlen(suf); return a >= b && !strcasecmp(s + a - b, suf); }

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

