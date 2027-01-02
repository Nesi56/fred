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
static const char *script_start(const char *page, const char *at) {
    const char *from = page;
    for (const char *p = page; (p = strcasestr(p, "<script")) && p < at; ) from = p += strcspn(p, ">");
    return from;
}

static char *lines_in_order(const char *page, const char *wrong) {
    const char *said = strstr(wrong, " In this line: "), *stop = strstr(wrong, "' before initialization"), *name = stop, *early = NULL, *after = NULL, *late = NULL;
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
    const char *from = script_start(page, early), *end = next_line(late), *next = after + strspn(after, " \t\r\n");
    int goes_on = strchr("+-*/.,?:&|=<>", *next) && strncmp(next, "//", 2) && strncmp(next, "/*", 2);
    if (goes_on || open_brackets(from, early) || open_brackets(early, after) || open_brackets(after, late)) return NULL; /* it is a part of something */
    while (*end && open_brackets(late, end)) end = next_line(end);
    Buf b = { 0 };
    buf_add(&b, page, (size_t)(early - page)); buf_add(&b, after, (size_t)(end - after));
    if (end[-1] != '\n') buf_str(&b, "\n");
    buf_add(&b, early, (size_t)(after - early)); buf_str(&b, end);
    return buf_take(&b);
}

#define HERE "<div class=\"here\"></div>\n" /* where the parts go: ui/visual.html */
static char *script_last(const char *page, const char *wrong) {
    if ((!strstr(wrong, " is null") && !strstr(wrong, " of null")) || strstr(page, HERE)) return NULL;
    Buf b = { 0 }, last = { 0 };
    const char *done = page, *open, *close, *end;
    for (const char *p = page; (p = strcasestr(p, "<script")) && (open = strchr(p, '>')) && (close = strcasestr(open, "</script")) && (end = strchr(close, '>')); p = done = end + 1) {
        buf_add(&b, done, (size_t)(p - done));
        if (!last.n) buf_str(&b, HERE);
        buf_add(&last, p, (size_t)(end + 1 - p)); buf_str(&last, "\n");
    }
    end = strcasestr(done, "</body");
    if (!end) end = done + strlen(done);
    if (last.n) { buf_add(&b, done, (size_t)(end - done)); if (b.s[b.n - 1] != '\n') buf_str(&b, "\n"); buf_str(&b, last.s); buf_str(&b, end); }
    buf_free(&last);
    return b.n ? buf_take(&b) : NULL;
}

static size_t keyword(const char *p) { return !strncmp(p, "const ", 6) ? 6 : !strncmp(p, "let ", 4) || !strncmp(p, "var ", 4) ? 4 : 0; }
static char *made_once(const char *page, const char *wrong) {
    static const char AGAIN[] = "redeclaration of ", AS[] = "Identifier '", LINE[] = " In this line: ";
    const char *name = strstr(wrong, AGAIN), *line = strstr(wrong, LINE), *early = NULL, *late = NULL;
    struct { const char *at; int deep; } made[32];
    int count = 0;
    if (name) { name += strlen(AGAIN); name += keyword(name); } else if ((name = strstr(wrong, AS))) name += strlen(AS);
    if (!name || !line) return NULL;
    size_t n = 0;
    while (letter(name[n])) n++;
    line += strlen(LINE);
    for (const char *p = page, *q; n && *p && !late && count < 32; p = next_line(p)) {
        q = p + strspn(p, " \t");
        size_t k = keyword(q), len = strcspn(q, "\r\n");
        if (!k || strncmp(q + k, name, n) || letter(q[k + n])) continue;
        while (len && strchr(" \t", q[len - 1])) len--;
        int deep = open_brackets(script_start(page, q), q);
        for (int i = 0; i < count; i++) if (made[i].deep == deep && !strncmp(line, q, len < 200 ? len : 200)) { early = made[i].at; late = q; } /* the one the browser names */
        made[count].at = q; made[count++].deep = deep;
    }
    if (!late) return NULL;
    size_t k = keyword(early), l = strcspn(early, "\r\n");
    Buf b = { 0 };
    buf_add(&b, page, (size_t)(early - page));
    if (!strncmp(early, late, l + 1) && memmem(early, l, "fred.", 5) && !open_brackets(late, next_line(late))) { buf_add(&b, early, (size_t)(late - early)); buf_str(&b, next_line(late)); } /* one of the parts twice: once is enough */
    else { buf_str(&b, "let "); buf_add(&b, early + k, (size_t)(late - early) - k); buf_str(&b, late + keyword(late)); }
    return buf_take(&b);
}
char *page_in_order(const char *page, const char *wrong) {
    char *b = lines_in_order(page, wrong);
    if (!b) b = script_last(page, wrong);
    return b ? b : made_once(page, wrong);
}

#define WITHOUT "<script>fred.without(" /* ui/visual.html */
#define END ")</script>\n"
char *page_without(const char *page, const char *wrong) {
    static const char SAYS[] = "Moving ", NOTHING[] = " changes nothing.";
    size_t at = page_head(page);
    Buf b = { 0 }, line = { 0 };
    buf_add(&b, page, at);
    for (const char *p = wrong, *end; *p; p = end + strlen(NOTHING), p += strspn(p, " ")) {
        end = strstr(p, NOTHING);
        if (strncmp(p, SAYS, strlen(SAYS)) || !end || memchr(p, '<', (size_t)(end - p))) goto other;
        char *name = xstrndup(p + strlen(SAYS), (size_t)(end - p) - strlen(SAYS));
        line.n = 0;
        buf_str(&line, WITHOUT); json_quote(&line, name); buf_str(&line, END);
        free(name);
        if (strstr(page, line.s)) goto other;
        buf_str(&b, line.s);
    }
    if (b.n == at) goto other;
    buf_str(&b, page + at);
    buf_free(&line);
    return buf_take(&b);
other:
    buf_free(&line); buf_free(&b);
    return NULL;
}
void page_with_all(char *page) {
    for (char *p = page, *end; (p = strstr(p, WITHOUT)) && (end = strstr(p, END)); ) memmove(p, end + strlen(END), strlen(end + strlen(END)) + 1);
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
