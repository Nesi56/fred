#include "words.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "letters.h"

static struct { const char *s; int n; } text[WORDS];
static int *slots;            /* a table from text to token */
static const uint32_t MASK = (1u << 20) - 1;

void token_add(Tokens *l, int t) {
    if (l->n == l->cap) l->t = realloc(l->t, sizeof(int) * (size_t)(l->cap = l->cap * 2 + 256));
    l->t[l->n++] = t;
}
static uint32_t mixed(const char *s, int n) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
    return (uint32_t)(h ^ h >> 29) & MASK;
}
static int rank(const char *s, int n) { /* the token for exactly these bytes, or a very large number */
    for (uint32_t h = mixed(s, n); slots[h] >= 0; h = (h + 1) & MASK) { int t = slots[h]; if (text[t].n == n && !memcmp(text[t].s, s, (size_t)n)) return t; }
    return INT32_MAX;
}
int words_open(const char *p, size_t len) { /* one line for each token: its bytes in base64, and its number */
    static const char *const names[] = { "<|endoftext|>", "<|im_start|>", "<|im_end|>", "<|object_ref_start|>", "<|object_ref_end|>", "<|box_start|>", "<|box_end|>", "<|quad_start|>",
        "<|quad_end|>", "<|vision_start|>", "<|vision_end|>", "<|vision_pad|>", "<|image_pad|>", "<|video_pad|>", "<tool_call>", "</tool_call>", "<|fim_prefix|>", "<|fim_middle|>",
        "<|fim_suffix|>", "<|fim_pad|>", "<|repo_name|>", "<|file_sep|>", "<tool_response>", "</tool_response>", "<think>", "</think>", "<|audio_start|>", "<|audio_end|>",
        "<tts_pad>", "<tts_text_bos>", "<tts_text_eod>", "<tts_text_bos_single>", "<|audio_pad|>" };
    const char *end = p + len;
    char *out = malloc(len);
    int8_t six[256];
    memset(six, -1, sizeof six);
    for (int i = 0; i < 64; i++) six[(unsigned char)"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"[i]] = (int8_t)i;
    slots = malloc(sizeof(int) * (MASK + 1));
    memset(slots, -1, sizeof(int) * (MASK + 1));
    int count = 0;
    while (p < end) {
        char *o = out;
        uint32_t v = 0;
        int bits = 0;
        for (; p < end && six[(unsigned char)*p] >= 0; p++) { v = v << 6 | (uint32_t)six[(unsigned char)*p]; if ((bits += 6) >= 8) *o++ = (char)(v >> (bits -= 8)); }
        while (p < end && (*p == '=' || *p == ' ')) p++;
        int t = 0;
        for (; p < end && *p >= '0' && *p <= '9'; p++) t = t * 10 + *p - '0';
        while (p < end && *p != '\n') p++;
        p++;
        if (o == out || t >= END_TEXT) continue;
        text[t].s = out; text[t].n = (int)(o - out);
        uint32_t h = mixed(out, text[t].n);
        while (slots[h] >= 0) h = (h + 1) & MASK;
        slots[h] = t;
        out = o; count++;
    }
    for (int i = 0; i < (int)(sizeof names / sizeof *names); i++) { text[END_TEXT + i].s = names[i]; text[END_TEXT + i].n = (int)strlen(names[i]); }
    return count > 100000 ? 0 : -1;
}
const char *word(int t, int *n) { if (t < 0 || t >= WORDS || !text[t].s) { *n = 0; return ""; } *n = text[t].n; return text[t].s; }

/* ---- one piece: the two neighbours that make the most common token are joined, again and again ---- */
typedef struct { int rank, at, len; } Pair;
static int before(Pair a, Pair b) { return a.rank < b.rank || (a.rank == b.rank && a.at < b.at); }
static void push(Pair *h, int *n, Pair p) { int i = (*n)++; while (i && before(p, h[(i - 1) / 2])) { h[i] = h[(i - 1) / 2]; i = (i - 1) / 2; } h[i] = p; }
static Pair pop(Pair *h, int *n) {
    Pair top = h[0], p = h[--*n];
    int i = 0;
    for (int c; (c = 2 * i + 1) < *n; i = c) { if (c + 1 < *n && before(h[c + 1], h[c])) c++; if (!before(h[c], p)) break; h[i] = h[c]; }
    h[i] = p;
    return top;
}
static void piece(Tokens *l, const char *s, int n) {
    int t = rank(s, n), few[4 * 64];
    if (t != INT32_MAX) { token_add(l, t); return; }
    Pair pfew[3 * 64], *heap = n > 64 ? malloc(sizeof(Pair) * 3 * (size_t)n) : pfew;
    int *size = n > 64 ? malloc(sizeof(int) * 2 * (size_t)n) : few, *prev = size + n, count = 0; /* size[i]: bytes of the part that starts at i, 0 if none does */
    for (int i = 0; i < n; i++) { size[i] = 1; prev[i] = i - 1; }
#define LOOK_AT(i) do { int a_ = (i), b_ = a_ + size[a_]; if (b_ < n) { int k_ = size[a_] + size[b_], r_ = rank(s + a_, k_); if (r_ != INT32_MAX) push(heap, &count, (Pair){ r_, a_, k_ }); } } while (0)
    for (int i = 0; i + 1 < n; i++) LOOK_AT(i);
    while (count) {
        Pair p = pop(heap, &count);
        int a = p.at, b = a + size[a];
        if (!size[a] || b >= n || size[a] + size[b] != p.len) continue; /* one of the two has been joined to something else */
        size[a] += size[b]; size[b] = 0;
        if (a + size[a] < n) prev[a + size[a]] = a;
        LOOK_AT(a);
        if (prev[a] >= 0) LOOK_AT(prev[a]);
    }
    for (int i = 0; i < n; i += size[i]) token_add(l, rank(s + i, size[i]));
    if (n > 64) { free(size); free(heap); }
}

/* ---- text to pieces: words with what stands before them, single digits, signs, line ends, spaces ---- */
enum { SIGN, LETTER, MARK, NUMBER, SPACE, LINE };
static int kind(const unsigned char *s, size_t n, int *len) {
    uint32_t c = s[0];
    *len = 1;
    if (c < 128) return (c | 32) >= 'a' && (c | 32) <= 'z' ? LETTER : c >= '0' && c <= '9' ? NUMBER : c == '\n' || c == '\r' ? LINE : c == ' ' || (c >= 9 && c <= 12) ? SPACE : SIGN;
    int k = c >= 0xf0 && c < 0xf8 ? 4 : c >= 0xe0 && c < 0xf0 ? 3 : c >= 0xc2 && c < 0xe0 ? 2 : 0;
    if (!k || (size_t)k > n) return SIGN;
    c &= 0xffu >> (k + 1);
    for (int i = 1; i < k; i++) { if ((s[i] & 0xc0) != 0x80) return SIGN; c = c << 6 | (s[i] & 63); }
    *len = k;
    if (c == 0x85 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000) return SPACE;
    int a = 0, b = (int)(sizeof letters / sizeof *letters) - 1;
    while (a <= b) { int m = (a + b) / 2; if (c < letters[m].from) b = m - 1; else if (c > letters[m].to) a = m + 1; else return (int)letters[m].kind; }
    return SIGN;
}
void words_add(Tokens *l, const char *str, size_t n) {
    const unsigned char *s = (const unsigned char *)str;
    for (size_t p = 0, e; p < n; p = e) {
        int k, len, len2, k2;
#define KIND(at) ((at) < n ? kind(s + (at), n - (at), &len2) : -1)
        k = kind(s + p, n - p, &len);
        e = p + (size_t)len;
        if (s[p] == '\'' && p + 1 < n) { /* endings such as 's and 'll */
            int a = s[p + 1] | 32, b = p + 2 < n ? s[p + 2] | 32 : 0;
            if (a == 's' || a == 't' || a == 'm' || a == 'd') { e = p + 2; goto found; }
            if ((a == 'r' && b == 'e') || (a == 'v' && b == 'e') || (a == 'l' && b == 'l')) { e = p + 3; goto found; }
        }
        k2 = KIND(e);
        if (k == LETTER || (k != LINE && k != NUMBER && (k2 == LETTER || k2 == MARK)) || k == MARK) {
            while (k2 == LETTER || k2 == MARK) { e += (size_t)len2; k2 = KIND(e); }
        } else if (k == NUMBER) {
        } else if (k == SIGN || (s[p] == ' ' && k2 == SIGN)) {
            while (k2 == SIGN) { e += (size_t)len2; k2 = KIND(e); }
            while (e < n && (s[e] == '\r' || s[e] == '\n')) e++;
        } else { /* spaces and line ends */
            size_t line = k == LINE ? e : 0, last = p;
            while (k2 == SPACE || k2 == LINE) { last = e; e += (size_t)len2; if (k2 == LINE) line = e; k2 = KIND(e); }
            if (line) e = line;
            else if (e < n && last > p) e = last; /* the last space belongs to the word that follows */
        }
    found:
        piece(l, str + p, (int)(e - p));
    }
}
