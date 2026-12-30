/* Searches the web and reads pages, through curl. */
#include "web.h"
#include "files.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_PAGE (12u << 20) /* bytes */
#define PART 5000            /* characters the model gets at a time */
#define RESULTS 6

static char *folder;
void web_init(const char *cache) { free(folder); folder = xstrdup(cache); }

/* ---- where an address leads ---- */
static int public4(uint32_t a) {
    static const struct { uint32_t net; int bits; } NOT[] = {
        { 0x00000000, 8 }, { 0x0a000000, 8 }, { 0x64400000, 10 }, { 0x7f000000, 8 }, { 0xa9fe0000, 16 }, { 0xac100000, 12 }, { 0xc0000000, 24 },
        { 0xc0000200, 24 }, { 0xc0a80000, 16 }, { 0xc6120000, 15 }, { 0xc6336400, 24 }, { 0xcb007100, 24 }, { 0xe0000000, 3 } };
    for (size_t i = 0; i < sizeof NOT / sizeof *NOT; i++) if (a >> (32 - NOT[i].bits) == NOT[i].net >> (32 - NOT[i].bits)) return 0;
    return 1;
}
static int is_public(const struct sockaddr *s) {
    if (s->sa_family == AF_INET) return public4(ntohl(((const struct sockaddr_in *)(const void *)s)->sin_addr.s_addr));
    if (s->sa_family != AF_INET6) return 0;
    const uint8_t *b = ((const struct sockaddr_in6 *)(const void *)s)->sin6_addr.s6_addr;
    uint32_t last = (uint32_t)b[12] << 24 | (uint32_t)b[13] << 16 | (uint32_t)b[14] << 8 | b[15];
    static const uint8_t MAPPED[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff }, NAT64[12] = { 0, 0x64, 0xff, 0x9b };
    if (!memcmp(b, MAPPED, 12) || !memcmp(b, NAT64, 12)) return public4(last);
    if ((b[0] & 0xe0) != 0x20) return 0;                                           /* not a public address */
    return !(b[0] == 0x20 && (b[1] == 0x02 || (b[1] == 0x01 && (b[2] < 2 || (b[2] == 0x0d && b[3] == 0xb8))))); /* tunnels and examples */
}
static int proxied(void) {
    static const char *const V[] = { "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY" };
    for (int i = 0; i < 4; i++) { const char *v = getenv(V[i]); if (v && *v) return 1; }
    return 0;
}
/* Checks an address and finds the machine it names, as curl wants it for
 * --connect-to, so that curl cannot end up anywhere else. */
static int locate(const char *url, Buf *to, const char **why) {
    *why = "that is not a web address";
    int tls = !strncasecmp(url, "https://", 8);
    if (!tls && strncasecmp(url, "http://", 7)) return 0;
    const char *h = url + (tls ? 8 : 7), *end = h + strcspn(h, "/?#");
    for (const char *p = url; *p; p++) if ((unsigned char)*p <= 32 || (unsigned char)*p == 127 || strchr("\"<>\\^`{|}", *p)) return 0;
    if (memchr(h, '@', (size_t)(end - h)) || end == h) return 0;
    char host[256], port[8] = "";
    const char *colon = NULL;
    if (*h == '[') { const char *b = memchr(h, ']', (size_t)(end - h)); if (!b) return 0; if (b + 1 < end) { if (b[1] != ':') return 0; colon = b + 1; } }
    else colon = memchr(h, ':', (size_t)(end - h));
    size_t n = (size_t)((colon ? colon : end) - h), pn = colon ? (size_t)(end - colon - 1) : 0;
    if (!n || n >= sizeof host || pn > 5) return 0;
    memcpy(host, h, n); host[n] = 0;
    if (pn) { memcpy(port, colon + 1, pn); port[pn] = 0; } else strcpy(port, tls ? "443" : "80");
    if (port[strspn(port, "0123456789")]) return 0;
    if (*host != '[' && host[strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")]) return 0;
    if (*host == '[') { host[n - 1] = 0; memmove(host, host + 1, n - 1); }
    const char *local = getenv("FRED_WEB_LOCAL");
    if (local && !strcmp(local, "1")) return 1;
    struct addrinfo hint = { 0 }, *a = NULL;
    hint.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hint, &a)) {
        if (proxied() && strcasecmp(host, "localhost")) return 1; /* only the proxy knows the way */
        *why = "that site was not found. Is this computer connected to the internet?";
        return 0;
    }
    int ok = 1;
    for (struct addrinfo *x = a; x; x = x->ai_next) ok &= is_public(x->ai_addr);
    if (!ok) *why = "that address is inside the user's own network";
    else if (!proxied()) {
        char ip[INET6_ADDRSTRLEN];
        struct addrinfo *x = a; /* IPv4 if there is one: it works in more places */
        while (x->ai_next && x->ai_family != AF_INET) x = x->ai_next;
        if (x->ai_family != AF_INET) x = a;
        if (getnameinfo(x->ai_addr, x->ai_addrlen, ip, sizeof ip, NULL, 0, NI_NUMERICHOST)) ok = 0;
        else buf_fmt(to, strchr(ip, ':') ? "::[%s]:%s" : "::%s:%s", ip, port);
    }
    freeaddrinfo(a);
    return ok;
}

/* ---- one request ---- */
typedef struct { int status; char *type, *next; } Got; /* next: where a redirect leads */
static void got_free(Got *g) { free(g->type); free(g->next); memset(g, 0, sizeof *g); }
static int request(const char *url, const char *head, int trusted, const char *file, Flag *stop, Got *g, const char **why) {
    Buf to = { 0 }, out = { 0 }, h = { 0 };
    char size[16];
    memset(g, 0, sizeof *g);
    if (!trusted && !locate(url, &to, why)) { buf_free(&to); return 0; }
    snprintf(size, sizeof size, "%u", MAX_PAGE);
    if (head) buf_fmt(&h, "@%s", head);
    char *argv[40] = { "curl", "-q", "-s", "-g", "--proto", "=http,https", "--compressed", "--connect-timeout", "10", "--max-time", "30", "--max-filesize", size,
                       "-A", "Mozilla/5.0 (compatible; Fred)", "-H", "Accept-Language: en;q=0.9,*;q=0.5", "-o", (char *)file, "-w", "%{http_code}\n%{content_type}\n%{redirect_url}\n" };
    int n = 21;
    if (to.n) { argv[n++] = "--connect-to"; argv[n++] = to.s; }
    if (head) { argv[n++] = "-H"; argv[n++] = h.s; }
    argv[n++] = "--url"; argv[n++] = (char *)url;
    int rc = run_capture(argv, NULL, 0, 40000, 65536, stop, &out);
    buf_free(&to); buf_free(&h);
    char *a = out.s ? strchr(out.s, '\n') : NULL, *b = a ? strchr(a + 1, '\n') : NULL, *c = b ? strchr(b + 1, '\n') : NULL;
    *why = rc == -3 ? "stopped by the user" : rc == 127 || rc == -1 ? "curl is not installed" : rc == 6 || rc == 5 ? "that site was not found. Is this computer connected to the internet?"
         : rc == 7 ? "that site does not answer. Is this computer connected to the internet?" : rc == 28 || rc == -2 ? "that site took too long to answer" : rc == 63 ? "that page is over 12 MB"
         : rc == 35 || rc == 60 ? "there is no safe connection to that site" : "the connection failed";
    if (!rc && c) {
        g->status = atoi(out.s);
        g->type = xstrndup(a + 1, (size_t)(b - a - 1)); g->next = xstrndup(b + 1, (size_t)(c - b - 1));
    }
    buf_free(&out);
    return g->status;
}
static int temp(Buf *name) {
    buf_fmt(name, "%s/web-XXXXXX", folder ? folder : "/tmp");
    int fd = mkstemp(name->s);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}
int web_get(const char *url, const char *head, size_t max, Flag *stop, Buf *body, const char **why) {
    Buf f = { 0 };
    Got g = { 0 };
    int status = 0;
    *why = "there is no room for the download";
    if (temp(&f)) {
        status = request(url, head, 1, f.s, stop, &g, why);
        size_t n = 0;
        char *t = status ? file_read(f.s, max, &n) : NULL;
        if (t) buf_add(body, t, n);
        free(t); unlink(f.s);
    }
    got_free(&g); buf_free(&f);
    return status;
}

/* ---- HTML ---- */
static int name_is(const char *t, size_t n, const char *list) { /* list: " a b c " */
    char k[16];
    if (!n || n > 12) return 0;
    k[0] = ' ';
    for (size_t i = 0; i < n; i++) k[i + 1] = (char)tolower((unsigned char)t[i]);
    k[n + 1] = ' '; k[n + 2] = 0;
    return strstr(list, k) != NULL;
}
static void put_code(Buf *b, unsigned long u) {
    char c[4]; size_t n;
    if (u == 0xa0) u = ' ';
    if (u < 32 && u != '\n' && u != '\t') return;
    if (u < 0x80) { c[0] = (char)u; n = 1; }
    else if (u < 0x800) { c[0] = (char)(0xc0 | u >> 6); c[1] = (char)(0x80 | (u & 63)); n = 2; }
    else if (u >= 0xd800 && u < 0xe000) return;
    else if (u < 0x10000) { c[0] = (char)(0xe0 | u >> 12); c[1] = (char)(0x80 | (u >> 6 & 63)); c[2] = (char)(0x80 | (u & 63)); n = 3; }
    else if (u < 0x110000) { c[0] = (char)(0xf0 | u >> 18); c[1] = (char)(0x80 | (u >> 12 & 63)); c[2] = (char)(0x80 | (u >> 6 & 63)); c[3] = (char)(0x80 | (u & 63)); n = 4; }
    else return;
    buf_add(b, c, n);
}
static const char *entity(const char *s, Buf *b) { /* at '&'; returns what follows */
    static const struct { const char *n; unsigned u; } E[] = { {"amp",'&'},{"lt",'<'},{"gt",'>'},{"quot",'"'},{"apos",'\''},{"nbsp",' '},{"ndash",0x2013},{"mdash",0x2014},{"lsquo",0x2018},{"rsquo",0x2019},
        {"ldquo",0x201c},{"rdquo",0x201d},{"hellip",0x2026},{"copy",0xa9},{"reg",0xae},{"trade",0x2122},{"bull",0x2022},{"middot",0xb7},{"times",0xd7},{"deg",0xb0},{"euro",0x20ac},{"pound",0xa3},
        {"larr",0x2190},{"rarr",0x2192},{"laquo",0xab},{"raquo",0xbb},{"eacute",0xe9},{"egrave",0xe8},{"uuml",0xfc},{"ouml",0xf6},{"auml",0xe4},{"szlig",0xdf},{"shy",0},{"zwnj",0},{"ensp",' '},{"emsp",' '},{"thinsp",' '} };
    if (s[1] == '#') {
        int hex = s[2] == 'x' || s[2] == 'X';
        const char *d = s + 2 + hex;
        char *e;
        if (hex ? isxdigit((unsigned char)*d) : isdigit((unsigned char)*d)) { put_code(b, strtoul(d, &e, hex ? 16 : 10)); return e + (*e == ';'); }
    } else for (size_t i = 0; i < sizeof E / sizeof *E; i++) {
        size_t n = strlen(E[i].n);
        if (!strncmp(s + 1, E[i].n, n) && s[n + 1] == ';') { put_code(b, E[i].u); return s + n + 2; }
    }
    buf_str(b, "&");
    return s + 1;
}
static char *plain(const char *s, size_t n) { /* a piece of HTML as one line of text */
    Buf b = { 0 }, o = { 0 };
    char *p = xstrndup(s, n);
    for (const char *c = p; *c;) {
        if (*c == '<' && (isalpha((unsigned char)c[1]) || c[1] == '/' || c[1] == '!')) { while (*c && *c != '>') c++; if (*c) c++; }
        else if (*c == '&') c = entity(c, &b);
        else buf_add(&b, c++, 1);
    }
    free(p);
    for (const char *c = b.s ? b.s : ""; *c; c++) {
        if (!isspace((unsigned char)*c)) buf_add(&o, c, 1);
        else if (o.n && o.s[o.n - 1] != ' ') buf_str(&o, " ");
    }
    while (o.n && o.s[o.n - 1] == ' ') o.s[--o.n] = 0;
    buf_free(&b);
    return buf_take(&o);
}
static const char *tag_end(const char *s) { /* past the '>' of the tag that starts at s */
    char q = 0;
    const char *start = s;
    for (s++; *s; s++) {
        if (q) { if (*s == q) q = 0; }
        else if ((*s == '"' || *s == '\'') && s[-1] == '=') q = *s;
        else if (*s == '>') return s + 1;
    }
    s = strchr(start, '>'); /* a quote that is never closed */
    return s ? s + 1 : start + strlen(start);
}
static char *attribute(const char *tag, const char *end, const char *name) { /* NULL if it has none */
    size_t n = strlen(name);
    for (const char *p = tag + 1; p + n < end; p++) {
        if (!isspace((unsigned char)p[-1]) || strncasecmp(p, name, n)) continue;
        const char *v = p + n;
        while (v < end && isspace((unsigned char)*v)) v++;
        if (v >= end || *v != '=') continue;
        v++;
        while (v < end && isspace((unsigned char)*v)) v++;
        char q = *v == '"' || *v == '\'' ? *v++ : 0;
        const char *e = v;
        while (e < end && (q ? *e != q : !isspace((unsigned char)*e) && *e != '>')) e++;
        return plain(v, (size_t)(e - v));
    }
    return NULL;
}
static char *resolve(const char *base, const char *href) { /* NULL if it leads nowhere new */
    Buf b = { 0 };
    char *h = xstrndup(href, strcspn(href, "#"));
    for (char *p = h; *p; p++) if ((unsigned char)*p <= 32) { free(h); return NULL; }
    if (!*h) { free(h); return NULL; }
    if (!strncasecmp(h, "http://", 7) || !strncasecmp(h, "https://", 8)) return h;
    size_t scheme = strspn(h, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+.-");
    const char *slashes = strstr(base, "://");
    if (h[scheme] == ':' || !slashes) { free(h); return NULL; }
    const char *root = slashes + 3 + strcspn(slashes + 3, "/?#"), *path = root + strcspn(root, "?#");
    if (!strncmp(h, "//", 2)) buf_add(&b, base, (size_t)(slashes + 1 - base));
    else if (*h == '/') buf_add(&b, base, (size_t)(root - base));
    else if (*h == '?') buf_add(&b, base, (size_t)(path - base));
    else {
        while (path > root && path[-1] != '/') path--;
        buf_add(&b, base, (size_t)(path - base));
        if (path == root) buf_str(&b, "/");
        const char *r = h;
        size_t least = (size_t)(root - base) + 1;
        while (!strncmp(r, "./", 2) || !strncmp(r, "../", 3)) {
            if (r[1] == '.') { if (b.n > least) { b.n--; while (b.n > least && b.s[b.n - 1] != '/') b.n--; b.s[b.n] = 0; } r += 3; } else r += 2;
        }
        buf_str(&b, r);
        free(h);
        return buf_take(&b);
    }
    buf_str(&b, h);
    free(h);
    return buf_take(&b);
}

typedef struct { Buf out; int gap, item, pre; Buf links; int nlinks; } Page;
/* What is due before the next word: a space (1), a new line (2) or an empty line (3). */
static void gap(Page *g, int n) { if (g->gap < n) g->gap = n; }
static void flush(Page *g) {
    if (g->out.n) buf_str(&g->out, g->gap == 3 ? "\n\n" : g->gap == 2 ? "\n" : g->gap ? " " : "");
    g->gap = 0;
}
static void page_text(Page *g, const char *s, const char *end, const char *base) {
    const char *link = NULL; /* where the text of an open link starts */
    char *href = NULL;
    while (s < end) {
        if (*s != '<' || !(isalpha((unsigned char)s[1]) || s[1] == '/' || s[1] == '!' || s[1] == '?')) {
            if (g->pre) { if (*s == '&') s = entity(s, &g->out); else buf_add(&g->out, s++, 1); continue; }
            if (isspace((unsigned char)*s)) { gap(g, 1); s++; continue; }
            Buf one = { 0 };
            const char *next = s + 1;
            if (*s == '&') next = entity(s, &one); else buf_add(&one, s, 1);
            if (one.n && !strcmp(one.s, " ")) gap(g, 1); else if (one.n) { if (g->gap) flush(g); buf_add(&g->out, one.s, one.n); }
            buf_free(&one);
            s = next;
            continue;
        }
        if (!strncmp(s, "<!--", 4)) { const char *e = strstr(s + 4, "-->"); s = e && e < end ? e + 3 : end; continue; }
        const char *e = tag_end(s);
        int close = s[1] == '/';
        const char *t = s + 1 + close;
        size_t n = 0;
        while (isalnum((unsigned char)t[n])) n++;
        if (!close && name_is(t, n, " script style noscript template svg nav footer aside select iframe button textarea dialog head ")) { /* skip it whole */
            char name[16];
            snprintf(name, sizeof name, "%.*s", (int)n, t);
            int depth = 1, raw = name_is(t, n, " script style textarea ");
            const char *p = e;
            while (p < end && depth) {
                p = strchr(p, '<');
                if (!p || p >= end) { p = end; break; }
                int c = p[1] == '/';
                if (!strncasecmp(p + 1 + c, name, n) && !isalnum((unsigned char)p[1 + c + (int)n])) { if (c) depth--; else if (!raw) depth++; p = tag_end(p); }
                else p++;
            }
            if (depth && !raw) p = e; /* never closed: read on inside it */
            s = p; gap(g, 2);
            continue;
        }
        if (n == 2 && (t[0] == 'h' || t[0] == 'H') && t[1] >= '1' && t[1] <= '6') { gap(g, 3); if (!close) { flush(g); buf_str(&g->out, "## "); } }
        else if (name_is(t, n, " p div section article ul ol table blockquote main header figure dl form ")) gap(g, name_is(t, n, " div section ") ? 2 : 3);
        else if (name_is(t, n, " br tr dt dd hr option summary details figcaption ")) gap(g, 2);
        else if (name_is(t, n, " li ")) { gap(g, 2); if (!close) { flush(g); buf_str(&g->out, "- "); } }
        else if (name_is(t, n, " td th ")) { if (close) { flush(g); buf_str(&g->out, " |"); gap(g, 1); } }
        else if (name_is(t, n, " pre ")) {
            if (!close && !g->pre) { g->gap = 3; flush(g); buf_str(&g->out, "```\n"); g->pre = 1; }
            else if (close && g->pre) { while (g->out.n && isspace((unsigned char)g->out.s[g->out.n - 1])) g->out.s[--g->out.n] = 0; buf_str(&g->out, "\n```"); g->pre = 0; gap(g, 3); }
        } else if (name_is(t, n, " a ")) {
            if (link && href && g->nlinks < 40) {
                char *words = plain(link, (size_t)(s - link)), *full = resolve(base, href);
                size_t len = strlen(words);
                if (full && len > 2 && len < 120 && strlen(full) < 300 && (!g->links.s || !strstr(g->links.s, full))) { buf_fmt(&g->links, "- %s: %s\n", words, full); g->nlinks++; }
                free(words); free(full);
            }
            free(href); href = NULL; link = NULL;
            if (!close) { href = attribute(s, e, "href"); link = e; }
        }
        s = e;
    }
    free(href);
}
char *html_text(const char *html, const char *base) {
    const char *end = html + strlen(html), *body = strcasestr(html, "<body"), *t = strcasestr(html, "<title"), *in = NULL, *out = NULL;
    Page g = { 0 };
    Buf all = { 0 };
    static const char *const MAIN[][2] = { { "<main", "</main>" }, { "<article", "</article>" } };
    if (!body) body = html;
    for (int i = 0; i < 2 && !g.out.n; i++) { /* the part that matters, if the page says which that is */
        in = strcasestr(body, MAIN[i][0]); out = NULL;
        for (const char *p = in; p && (p = strcasestr(p, MAIN[i][1])); p++) out = p;
        if (!in || !out) continue;
        page_text(&g, tag_end(in), out, base);
        if (g.out.n < 400) { buf_free(&g.out); buf_free(&g.links); memset(&g, 0, sizeof g); }
    }
    if (!g.out.n) page_text(&g, body, end, base);
    if (t) {
        const char *a = tag_end(t), *b = strchr(a, '<');
        char *title = plain(a, b ? (size_t)(b - a) : 0);
        if (*title) buf_fmt(&all, "# %s\n\n", title);
        free(title);
    }
    if (g.out.n) buf_add(&all, g.out.s, g.out.n);
    if (g.links.n) { buf_str(&all, "\n\nLinks on this page:\n"); buf_add(&all, g.links.s, g.links.n); }
    buf_free(&g.out); buf_free(&g.links);
    return buf_take(&all);
}

/* ---- search ---- */
int web_key_ok(const char *k) { size_t n = strlen(k); return n >= 8 && n < 200 && strspn(k, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == n; }

static char *encode(const char *s) {
    Buf b = { 0 };
    for (; *s; s++) if (isalnum((unsigned char)*s) || strchr("-_.~", *s)) buf_add(&b, s, 1); else buf_fmt(&b, "%%%02X", (unsigned char)*s);
    return buf_take(&b);
}
static char *decode(const char *s, size_t n) {
    Buf b = { 0 };
    for (size_t i = 0; i < n; i++) {
        char h[3] = { i + 2 < n ? s[i + 1] : 0, i + 2 < n ? s[i + 2] : 0, 0 };
        if (s[i] == '%' && isxdigit((unsigned char)h[0]) && isxdigit((unsigned char)h[1])) { char c = (char)strtol(h, NULL, 16); buf_add(&b, &c, 1); i += 2; }
        else buf_add(&b, s + i, 1);
    }
    return buf_take(&b);
}
static int result(Buf *out, int n, const char *title, const char *url, const char *text) {
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return n;
    char *t = plain(title, strlen(title)), *x = plain(text, strlen(text));
    size_t cut = utf8_cut(x, 260);
    buf_fmt(out, "%d. %s\n%s\n%.*s%s\n\n", n + 1, t, url, (int)cut, x, x[cut] ? "..." : "");
    free(t); free(x);
    return n + 1;
}
/* DuckDuckGo's page without scripts, which needs no key. */
static int read_duck(const char *h, Buf *out) {
    int n = 0;
    for (const char *p = h; n < RESULTS && (p = strstr(p, "result__a")); p++) {
        const char *tag = p;
        while (tag > h && *tag != '<') tag--;
        const char *e = tag_end(tag), *end = strstr(e, "</a>"), *next = strstr(e, "result__a"), *s = strstr(e, "result__snippet");
        if (!end) break;
        char *href = attribute(tag, e, "href"), *title = xstrndup(e, (size_t)(end - e)), *text = NULL, *url = NULL;
        if (s && (!next || s < next)) { const char *a = strchr(s, '>'), *b = a ? strstr(a, "</a>") : NULL; if (b) text = xstrndup(a + 1, (size_t)(b - a - 1)); }
        const char *u = href ? strstr(href, "uddg=") : NULL;
        if (href && strstr(href, "duckduckgo.com/y.js")) { /* an advertisement */ }
        else if (u) url = decode(u + 5, strcspn(u + 5, "&"));
        else if (href) url = xstrdup(href);
        if (url && !strstr(url, "duckduckgo.com/y.js")) n = result(out, n, title, url, text ? text : "");
        free(href); free(title); free(text); free(url);
    }
    return n;
}
/* Brave, SearXNG and Wikipedia answer in JSON. */
static int read_json(const char *s, const char *wiki, Buf *out) {
    Json *j = json_parse(s), *l = json_get(json_get(j, "web"), "results");
    int n = 0;
    if (!l) l = json_get(j, "results");
    if (!l) l = json_get(json_get(j, "query"), "search");
    for (const Json *r = l && l->type == J_ARR ? l->child : NULL; r && n < RESULTS; r = r->next) {
        const char *title = json_str(r, "title", ""), *text = json_str(r, "description", json_str(r, "content", json_str(r, "snippet", "")));
        if (wiki) {
            char *e = encode(title);
            for (char *p = e; (p = strstr(p, "%20")); ) { *p = '_'; memmove(p + 1, p + 3, strlen(p + 3) + 1); }
            Buf u = { 0 };
            buf_fmt(&u, "%s%s", wiki, e);
            n = result(out, n, title, u.s, text);
            buf_free(&u); free(e);
        } else n = result(out, n, title, json_str(r, "url", ""), text);
    }
    json_free(j);
    return n;
}
static char *address(const char *form, const char *q) { /* %s in form becomes the words */
    const char *at = strstr(form, "%s");
    Buf b = { 0 };
    if (at) { buf_add(&b, form, (size_t)(at - form)); buf_str(&b, q); buf_str(&b, at + 2); } else { buf_str(&b, form); buf_str(&b, q); }
    return buf_take(&b);
}
int web_search(const char *query, Flag *stop, Buf *out) {
    const char *own = getenv("FRED_SEARCH_URL"), *wikipedia = getenv("FRED_WIKIPEDIA_URL"), *why = "";
    char *line = xstrndup(query, utf8_cut(query, 300));
    char *q = encode(line);
    free(line);
    Buf body = { 0 }, found = { 0 }, key = { 0 };
    int n = 0, status = 0, first = own && *own;
    buf_fmt(&key, "%s/../search-key", folder ? folder : "/tmp");
    if (!first && !access(key.s, R_OK)) {
        char *u = address("https://api.search.brave.com/res/v1/web/search?count=8&q=%s", q);
        status = web_get(u, key.s, MAX_PAGE, stop, &body, &why);
        if (status == 200) n = read_json(body.s ? body.s : "", NULL, &found);
        else if (status == 401 || status == 403 || status == 422) why = "Brave did not accept the search key";
        free(u);
    }
    if (!n && !(stop && *stop)) {
        char *u = address(first ? own : "https://html.duckduckgo.com/html/?q=%s", q);
        const char *w = "";
        body.n = 0;
        int s = web_get(u, NULL, MAX_PAGE, stop, &body, &w);
        if (body.n) n = s != 200 ? 0 : body.s[strspn(body.s, " \t\r\n")] == '{' ? read_json(body.s, NULL, &found) : read_duck(body.s, &found);
        if (!n && s == 200 && body.n && strstr(body.s, "no-results")) status = -1; /* it looked, and there is nothing */
        else if (!n && !status) { status = s; why = s ? "the search site did not answer this time, which it does when it is asked often or takes Fred for a robot" : w; }
        free(u);
    }
    if (!n && status > 0 && !(stop && *stop)) { /* the site is there but will not search for us */
        char *u = address(wikipedia && *wikipedia ? wikipedia : "https://en.wikipedia.org/w/api.php?action=query&list=search&format=json&srlimit=6&srsearch=%s", q);
        const char *w;
        body.n = 0;
        if (web_get(u, NULL, MAX_PAGE, stop, &body, &w) == 200) n = read_json(body.s ? body.s : "", "https://en.wikipedia.org/wiki/", &found);
        if (n) buf_fmt(out, "The web search failed (%s). These are from Wikipedia only:\n\n", why);
        free(u);
    }
    if (n) {
        char day[64];
        time_t now = time(NULL);
        struct tm tm;
        strftime(day, sizeof day, "%A %-d %B %Y", localtime_r(&now, &tm));
        buf_fmt(out, "Searched on %s.\n\n", day);
        buf_add(out, found.s, found.n);
    } else if (status == -1) buf_str(out, "Nothing was found. Try other words.");
    else buf_fmt(out, "Error: the search failed: %s.", *why ? why : "nothing came back");
    free(q); buf_free(&body); buf_free(&found); buf_free(&key);
    return n > 0;
}

/* ---- pages ---- */
int web_read(const char *url, const char *about, int part, Flag *stop, Buf *out) {
    char *at = xstrndup(url, strcspn(url, "#")), *text = NULL;
    const char *why = "";
    Buf f = { 0 };
    Got g = { 0 };
    if (!temp(&f)) { buf_str(out, "Error: there is no room for the download."); free(at); buf_free(&f); return 0; }
    for (int i = 0; ; i++) {
        got_free(&g);
        if (!request(at, NULL, 0, f.s, stop, &g, &why)) break;
        if (!*g.next) break;
        char *to = resolve(at, g.next);
        if (i == 6 || !to) { g.status = 0; why = "it leads from one address to another without end"; free(to); break; }
        free(at); at = to;
    }
    const char *type = g.type ? g.type : "";
    if (!g.status) buf_fmt(out, "Error: cannot open %s: %s.", at, why);
    else if (g.status >= 400) buf_fmt(out, "Error: %s answered with error %d%s.", at, g.status, g.status == 404 ? " (no such page)" : g.status == 401 || g.status == 403 || g.status == 429 ? " (it does not let Fred read this)" : "");
    else {
        const char *ext = strcasestr(type, "pdf") ? ".pdf" : strcasestr(type, "wordprocessingml") ? ".docx" : "";
        if (*ext) {
            Buf named = { 0 };
            buf_fmt(&named, "%s%s", f.s, ext);
            if (!rename(f.s, named.s)) { buf_free(&f); f = named; } else buf_free(&named);
        }
        text = file_text(f.s, &why);
        if (!text) buf_fmt(out, "Error: cannot read %s: %s.", at, why);
        else if (strcasestr(type, "html") || (!*type && strcasestr(text, "<html"))) { char *t = html_text(text, at); free(text); text = t; }
    }
    if (text) {
        size_t len = strlen(text);
        Buf best = { 0 };
        buf_fmt(out, "[%s]\n", at);
        if (len <= PART) buf_str(out, len ? text : "The page has no text in it. It may need a browser.");
        else if (about && *about && part < 2 && text_passages(text, about, 700, PART - 600, &best)) {
            char *top = xstrndup(text, strcspn(text, "\n"));
            if (*top == '#' && strncmp(best.s, top, strlen(top))) buf_fmt(out, "%s\n", top);
            buf_fmt(out, "(The passages that match best, from a page of %zu characters. Leave out about to read it from the start.)\n%s", len, best.s);
            free(top);
        } else {
            int parts = (int)((len + PART - 1) / PART);
            if (part < 1) part = 1;
            if (part > parts) buf_fmt(out, "It has only %d parts.", parts);
            else {
                size_t a = utf8_cut(text, (size_t)(part - 1) * PART), b = utf8_cut(text, (size_t)part * PART);
                buf_fmt(out, "(Part %d of %d.)\n", part, parts);
                buf_add(out, text + a, b - a);
            }
        }
        buf_free(&best); free(text);
    }
    int ok = g.status > 0 && g.status < 400;
    unlink(f.s); got_free(&g); buf_free(&f); free(at);
    return ok;
}
