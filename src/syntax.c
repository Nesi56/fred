#include "syntax.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MS 10000

static int ends(const char *s, const char *end) { size_t a = strlen(s), b = strlen(end); return a >= b && !strcasecmp(s + a - b, end); }

/* Runs argv with the name of a file that holds the text put in place of "%". -1 if the program is not here. */
static int ask(char **argv, const char *text, const char *end, Flag *stop, Buf *said) {
    const char *dir = getenv("TMPDIR");
    Buf name = { 0 };
    buf_fmt(&name, "%s/fred-XXXXXX%s", dir && *dir ? dir : "/tmp", end);
    int fd = mkstemps(name.s, (int)strlen(end)), back = -1;
    if (fd >= 0) {
        close(fd);
        for (char **a = argv; *a; a++) if (!strcmp(*a, "%")) *a = name.s;
        if (file_write(name.s, text, strlen(text))) back = run_capture(argv, NULL, 1, MS, 6000, stop, said);
        unlink(name.s);
    }
    buf_free(&name);
    return back == 127 ? -1 : back;
}
static void add_line(const char *text, int line, Buf *out) { /* shows it, as far as it is not too long */
    for (; line > 1 && *text; line--) { text += strcspn(text, "\n"); if (*text) text++; }
    while (*text == ' ' || *text == '\t') text++;
    size_t n = utf8_cut(text, 120), end = strcspn(text, "\r\n");
    if (end) { buf_str(out, "\n    "); buf_add(out, text, n < end ? n : end); }
}

/* node says "name:line", then the line itself, and then "SyntaxError: why". */
static int script(const char *text, int module, Flag *stop, Buf *out) {
    char *const kinds[] = { ".cjs", ".mjs" };
    int first_line = 0;
    char *why = NULL;
    for (int i = 0; i < 2; i++) { /* what is wrong as the one kind of script may be right as the other */
        char *argv[] = { "node", "--check", "%", NULL };
        Buf said = { 0 };
        int back = ask(argv, text, kinds[module ^ i], stop, &said);
        const char *e = said.s ? strstr(said.s, "\nSyntaxError: ") : NULL, *p = said.s ? strstr(said.s, "js:") : NULL;
        int wrong = back > 0 && e && !strstr(e, "'<'"); /* tags among the code, as in React, are not JavaScript, but meant */
        if (wrong && !i) {
            first_line = p ? atoi(p + 3) : 0;
            why = xstrndup(e + 1, strcspn(e + 1, "\r\n"));
        }
        buf_free(&said);
        if (!wrong) { free(why); return 0; }
    }
    buf_fmt(out, "line %d: %s", first_line, why);
    add_line(text, first_line, out);
    free(why);
    return 1;
}
static int is_module(const char *s) {
    for (; *s; s += strcspn(s, "\n"), s += *s != 0) {
        const char *p = s + strspn(s, " \t");
        if (!strncmp(p, "export ", 7) || (!strncmp(p, "import", 6) && strchr(" {*\"'", p[6]) && p[6])) return 1;
    }
    return 0;
}
static int page(const char *html, Flag *stop, Buf *out) { /* the scripts written into it, each at its own line */
    for (const char *p = html; (p = strcasestr(p, "<script"));) {
        const char *open = strchr(p, '>'), *close = open ? strcasestr(open, "</script") : NULL;
        if (!close) return 0;
        char *tag = xstrndup(p, (size_t)(open - p));
        const char *type = strcasestr(tag, "type=");
        int module = strcasestr(tag, "module") != NULL, other = strcasestr(tag, " src") || (type && !module && !strcasestr(type, "javascript"));
        free(tag);
        if (!other) {
            Buf b = { 0 };
            for (const char *c = html; c < open; c++) if (*c == '\n') buf_str(&b, "\n");
            buf_add(&b, open + 1, (size_t)(close - open - 1));
            int wrong = script(b.s, module, stop, out);
            buf_free(&b);
            if (wrong) return 1;
        }
        p = close;
    }
    return 0;
}

int syntax_wrong(const char *path, const char *text, Flag *stop, Buf *out) {
    if (!text[strspn(text, " \t\r\n")]) return 0;
    if (ends(path, ".js") || ends(path, ".mjs") || ends(path, ".cjs")) return script(text, ends(path, ".mjs") || is_module(text), stop, out);
    if (ends(path, ".html") || ends(path, ".htm")) return page(text, stop, out);
    if (ends(path, ".json")) {
        Json *j = json_parse(text);
        json_free(j);
        if (j || strstr(text, "//") || strstr(text, "/*")) return 0; /* some programs allow comments in theirs */
        buf_str(out, "this is not valid JSON");
        return 1;
    }
    int python = ends(path, ".py");
    if (!python && !ends(path, ".sh") && !ends(path, ".bash")) return 0;
    char *py[] = { "python3", "-I", "-W", "ignore", "-c", "import sys\ntry: compile(open(sys.argv[1], 'rb').read(), 'f', 'exec', dont_inherit=True)\nexcept SyntaxError as e: print('line %s: %s' % (e.lineno, e.msg)); sys.exit(3)", "%", NULL };
    char *sh[] = { "env", "LC_ALL=C", "bash", "-n", "%", NULL };
    Buf said = { 0 };
    int back = ask(python ? py : sh, text, python ? ".py" : ".sh", stop, &said);
    const char *at = said.s ? strstr(said.s, "line ") : NULL;
    int wrong = at && (python ? back == 3 : back > 0);
    if (wrong) { buf_add(out, at, strcspn(at, "\r\n")); add_line(text, atoi(at + 5), out); }
    buf_free(&said);
    return wrong;
}
