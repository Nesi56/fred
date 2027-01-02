#include "page.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char *next_line(const char *p) { p += strcspn(p, "\n"); return p + (*p != 0); }
static int letter(char c) { return isalnum((unsigned char)c) || c == '_' || c == '$'; }

/* Past the text, comment or pattern that begins at p, or p itself. before: the last thing in front of it that is no space. */
static const char *past(const char *p, const char *end, char before) {
    const char *q = p + 1, c = *p;
    if (c == '/' && *q == '/') { while (q < end && *q != '\n') q++; return q; }
    if (c == '/' && *q == '*') { for (q++; q < end; q++) if (*q == '*' && q[1] == '/') return q + 2; return end; }
    if (c != '\'' && c != '"' && c != '`' && (c != '/' || letter(before) || before == ')' || before == ']')) return p; /* a / after those divides */
    for (int set = 0; q < end; q++) {
        if (*q == '\\') q++;
        else if (*q == '\n' && c != '`') return c == '/' ? p : q;
        else if (c == '/' && (*q == '[' || *q == ']')) set = *q == '[';
        else if (*q == c && !set) return q + 1;
    }
    return end;
}
/* The next character of the script itself, or 0 where one of those was skipped. */
static char code(const char **at, const char *end, char *before) {
    const char *p = *at, *q = past(p, end, *before);
    if (q != p) { if (*p != '/' || (p[1] != '/' && p[1] != '*')) *before = 'a'; *at = q; return 0; }
    if (!isspace((unsigned char)*p)) *before = *p;
    *at = p + 1;
    return *p;
}
static int bracket(char c) { return c == '(' || c == '[' || c == '{' ? 1 : c == ')' || c == ']' || c == '}' ? -1 : 0; }
static int open_brackets(const char *p, const char *end) { /* those still open at the end */
    int n = 0;
    for (char before = 0; p < end; ) n += bracket(code(&p, end, &before));
    return n;
}

static int makes(const char *line, const char *name, size_t n) { /* const NAME = ..., const a = ..., NAME = ..., or const [a, NAME] = ... */
    size_t k = !strncmp(line, "const ", 6) ? 6 : !strncmp(line, "let ", 4) ? 4 : 0;
    const char *first = line + strcspn(line, "=\n"), *end = line + strcspn(line, "\n");
    for (const char *p = line + k; k && p < end; p++) {
        if (strncmp(p, name, n) || letter(p[-1]) || p[-1] == '.' || letter(p[n])) continue;
        const char *q = p + n + strspn(p + n, " ");
        if (p < first || (*q == '=' && q[1] != '=' && q[1] != '>' && !open_brackets(line, p))) return 1;
    }
    return 0;
}
char *page_in_order(const char *page, const char *wrong) {
    const char *said = strstr(wrong, " In this line: "), *stop = strstr(wrong, "' before initialization"), *name = stop, *early = NULL, *after = NULL, *late = NULL, *from = page;
    if (!said || !stop) return NULL;
    while (name > wrong && name[-1] != '\'') name--;
    said += 15;
    for (const char *p = page, *q; *p && !late; p = next_line(p)) {
        q = p + strspn(p, " \t");
        size_t n = strcspn(q, "\r\n");
        while (n && strchr(" \t", q[n - 1])) n--;
        if (n > 200) n = 200; /* as much as the browser gives */
        if (early) { if (makes(q, name, (size_t)(stop - name))) late = p; }
        else if (n > 2 && !strncmp(said, q, n)) { early = p; after = next_line(p); if (makes(q, name, (size_t)(stop - name))) return NULL; } /* const w = w.value */
    }
    if (!late || name == stop) return NULL;
    for (const char *p = page; (p = strstr(p, "<script")) && p < early; ) from = p += strcspn(p, ">");
    const char *end = next_line(late), *next = after + strspn(after, " \t\r\n");
    int goes_on = strchr("+-*/.,?:&|=<>", *next) && strncmp(next, "//", 2) && strncmp(next, "/*", 2);
    if (goes_on || open_brackets(from, early) || open_brackets(early, after) || open_brackets(after, late)) return NULL; /* it is a part of something */
    while (*end && open_brackets(late, end)) end = next_line(end);
    Buf b = { 0 };
    buf_add(&b, page, (size_t)(early - page)); buf_add(&b, after, (size_t)(end - after));
    if (end[-1] != '\n') buf_str(&b, "\n");
    buf_add(&b, early, (size_t)(after - early)); buf_str(&b, end);
    return buf_take(&b);
}

/* Where the condition begins in the brackets of a for that open at p. NULL: it goes over a list, and ends by itself. */
static const char *condition(const char *p, const char *end) {
    char before = 0, c;
    for (int open = 0; p < end; ) {
        open += bracket(c = code(&p, end, &before));
        if (!open) return NULL;
        if (open == 1 && c == ';') return p;
    }
    return NULL;
}
static int none(const char *p, const char *end) { /* no condition at all, at most a comment: for (;;) */
    char before = '(', c = ' ';
    while (p < end && (c ? isspace((unsigned char)c) : before == '(')) c = code(&p, end, &before);
    return c == ';';
}
void page_guarded(const char *page, size_t n, Buf *out) {
    const char *done = page, *open, *close;
    for (const char *p = page; (p = strcasestr(p, "<script")) && (open = strchr(p, '>')) && (close = strcasestr(open, "</script")); p = close) {
        char *tag = xstrndup(p, (size_t)(open - p)), before = 0;
        const char *type = strcasestr(tag, "type=");
        int other = type && !strcasestr(type, "javascript") && !strcasestr(type, "module"); /* data, or a program for the graphics */
        free(tag);
        for (p = other ? close : open + 1; p < close; ) {
            const char *word = p, *c = NULL;
            if (!code(&p, close, &before) || letter(word[-1]) || word[-1] == '.') continue;
            size_t k = !strncmp(word, "for", 3) ? 3 : !strncmp(word, "while", 5) ? 5 : 0;
            if (!k || letter(word[k])) continue;
            word += k + strspn(word + k, " \t\r\n");
            if (*word == '(') c = k == 5 ? word + 1 : condition(word, close);
            if (!c) continue;
            buf_add(out, done, (size_t)(c - done));
            buf_str(out, none(c, close) ? PAGE_ON : PAGE_ON ",");
            p = done = c; before = '(';
        }
    }
    buf_add(out, done, (size_t)(page + n - done));
}
