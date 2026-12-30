/* Reading picture files: PNG, JPEG, GIF and BMP, into plain red-green-blue bytes.
 *
 * Only what a photograph or a screenshot actually uses is here. Anything else is
 * refused with a reason the person can act on, rather than decoded wrongly. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "picture.h"
#include <math.h>
#include "../src/util.h"

#define BIG (1 << 28) /* no picture may take more than this, decoded */

typedef struct { const uint8_t *s; size_t n, at; const char *why; } In;

static int take(In *in, size_t n, const uint8_t **to) {
    if (in->why) return 0;
    if (n > in->n - in->at) { in->why = "the file stops in the middle"; return 0; }
    *to = in->s + in->at; in->at += n;
    return 1;
}
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* ---- the compression inside PNG (RFC 1951) ---- */

typedef struct { const uint8_t *s; size_t n, at; uint32_t bits; int have; const char *why; } Bits;
typedef struct { uint16_t first[16], from[16], *sym, n; } Tree; /* canonical Huffman */

static int bit(Bits *b) {
    if (!b->have) {
        if (b->at == b->n) { b->why = "the picture stops in the middle"; return 0; }
        b->bits = b->s[b->at++]; b->have = 8;
    }
    int v = b->bits & 1;
    b->bits >>= 1; b->have--;
    return v;
}
static uint32_t bits(Bits *b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint32_t)bit(b) << i;
    return v;
}
static int tree_make(Tree *t, const uint8_t *len, int n) {
    uint16_t count[16] = { 0 }, next[16];
    for (int i = 0; i < n; i++) count[len[i]]++;
    count[0] = 0;
    for (int i = 1, code = 0, k = 0; i < 16; i++) {
        t->first[i] = (uint16_t)code; t->from[i] = (uint16_t)k;
        next[i] = (uint16_t)k;
        code = (code + count[i]) << 1; k += count[i];
    }
    t->n = (uint16_t)n;
    for (int i = 0; i < n; i++) if (len[i]) t->sym[next[len[i]]++] = (uint16_t)i;
    return 1;
}
static int tree_read(Bits *b, const Tree *t) {
    int code = 0;
    for (int l = 1; l < 16; l++) {
        code = code << 1 | bit(b);
        int n = (l + 1 < 16 ? t->from[l + 1] : t->n) - t->from[l];
        if (code - t->first[l] < n) return t->sym[t->from[l] + code - t->first[l]];
        if (b->why) return -1;
    }
    b->why = "the picture is damaged";
    return -1;
}
static const uint16_t LEN[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t LEN_BITS[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t FAR[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t FAR_BITS[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

/* Unpacks a zlib stream into out, which must hold want bytes. 0 if it cannot. */
static int inflate(const uint8_t *s, size_t n, uint8_t *out, size_t want, const char **why) {
    if (n < 2 || (s[0] & 15) != 8 || ((s[0] << 8 | s[1]) % 31)) { *why = "the picture is not packed in the usual way"; return 0; }
    Bits b = { .s = s + 2, .n = n - 2 };
    uint16_t lit_sym[288 + 32], dist_sym[32];
    Tree lit = { .sym = lit_sym }, dist = { .sym = dist_sym };
    size_t at = 0;
    for (int last = 0; !last;) {
        last = bit(&b);
        int kind = (int)bits(&b, 2);
        if (b.why) break;
        if (kind == 0) { /* stored */
            b.have = 0; b.bits = 0;
            if (b.at + 4 > b.n) { b.why = "the picture stops in the middle"; break; }
            size_t len = (size_t)b.s[b.at] | (size_t)b.s[b.at + 1] << 8;
            b.at += 4;
            if (len > b.n - b.at || len > want - at) { b.why = "the picture is damaged"; break; }
            memcpy(out + at, b.s + b.at, len); at += len; b.at += len;
            continue;
        }
        if (kind == 3) { b.why = "the picture is damaged"; break; }
        if (kind == 1) { /* the fixed trees */
            uint8_t len[288];
            for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            tree_make(&lit, len, 288);
            memset(len, 5, 32);
            tree_make(&dist, len, 32);
        } else { /* the trees are in the file */
            static const uint8_t ORDER[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            int nlit = (int)bits(&b, 5) + 257, ndist = (int)bits(&b, 5) + 1, ncode = (int)bits(&b, 4) + 4;
            uint8_t len[288 + 32] = { 0 }, code_len[19] = { 0 };
            uint16_t code_sym[19];
            Tree code = { .sym = code_sym };
            for (int i = 0; i < ncode; i++) code_len[ORDER[i]] = (uint8_t)bits(&b, 3);
            tree_make(&code, code_len, 19);
            for (int i = 0; i < nlit + ndist && !b.why;) {
                int s2 = tree_read(&b, &code), n2 = 1, v = 0;
                if (s2 < 0) break;
                if (s2 < 16) v = s2;
                else if (s2 == 16) { if (!i) { b.why = "the picture is damaged"; break; } v = len[i - 1]; n2 = 3 + (int)bits(&b, 2); }
                else if (s2 == 17) n2 = 3 + (int)bits(&b, 3);
                else n2 = 11 + (int)bits(&b, 7);
                if (i + n2 > nlit + ndist) { b.why = "the picture is damaged"; break; }
                while (n2--) len[i++] = (uint8_t)v;
            }
            if (b.why) break;
            tree_make(&lit, len, nlit);
            tree_make(&dist, len + nlit, ndist);
        }
        for (;;) {
            int s2 = tree_read(&b, &lit);
            if (s2 < 0) break;
            if (s2 == 256) break;
            if (s2 < 256) {
                if (at == want) { b.why = "the picture is larger than it says"; break; }
                out[at++] = (uint8_t)s2;
                continue;
            }
            s2 -= 257;
            if (s2 >= 29) { b.why = "the picture is damaged"; break; }
            size_t len = LEN[s2] + bits(&b, LEN_BITS[s2]);
            int d = tree_read(&b, &dist);
            if (d < 0 || d >= 30) { b.why = "the picture is damaged"; break; }
            size_t back = FAR[d] + bits(&b, FAR_BITS[d]);
            if (back > at || len > want - at) { b.why = "the picture is damaged"; break; }
            for (size_t i = 0; i < len; i++, at++) out[at] = out[at - back];
        }
        if (b.why) break;
    }
    if (b.why) { *why = b.why; return 0; }
    if (at != want) { *why = "the picture is shorter than it says"; return 0; }
    return 1;
}

/* ---- PNG ---- */

static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
static uint8_t *png_read(const uint8_t *s, size_t n, int *out_w, int *out_h, const char **why) {
    In in = { .s = s, .n = n, .at = 8 };
    const uint8_t *p;
    int w = 0, h = 0, depth = 0, colour = 0, interlaced = 0, palette_n = 0;
    uint8_t palette[256 * 3] = { 0 }, clear[256];
    int has_clear = 0;
    Buf packed = { 0 };
    memset(clear, 255, sizeof clear);
    for (;;) {
        if (!take(&in, 8, &p)) break;
        uint32_t len = be32(p);
        char kind[5] = { (char)p[4], (char)p[5], (char)p[6], (char)p[7], 0 };
        if (len > n) { in.why = "the file is damaged"; break; }
        if (!take(&in, len, &p)) break;
        if (!strcmp(kind, "IHDR") && len >= 13) {
            w = (int)be32(p); h = (int)be32(p + 4); depth = p[8]; colour = p[9]; interlaced = p[12];
            if (w <= 0 || h <= 0 || (double)w * h > BIG / 4.0) { in.why = "the picture is too large"; break; }
            if (p[10] || p[11]) { in.why = "the picture uses a kind of PNG Fred cannot read"; break; }
        } else if (!strcmp(kind, "PLTE")) {
            palette_n = (int)(len / 3) < 256 ? (int)(len / 3) : 256;
            memcpy(palette, p, (size_t)palette_n * 3);
        } else if (!strcmp(kind, "tRNS") && colour == 3) {
            has_clear = 1;
            for (uint32_t i = 0; i < len && i < 256; i++) clear[i] = p[i];
        } else if (!strcmp(kind, "IDAT")) {
            buf_add(&packed, (const char *)p, len);
        } else if (!strcmp(kind, "IEND")) break;
        if (!take(&in, 4, &p)) break; /* the check, which the file system already looks after */
    }
    if (!in.why && (!w || !packed.n)) in.why = "the file is not a picture Fred can read";
    if (!in.why && interlaced) in.why = "the picture is interlaced, which Fred cannot read; save it again without that";
    if (!in.why && depth != 8 && depth != 16 && !(depth < 8 && colour == 3))
        in.why = "the picture has an unusual number of colours";
    if (in.why) { buf_free(&packed); *why = in.why; return NULL; }

    int parts = colour == 0 ? 1 : colour == 2 ? 3 : colour == 3 ? 1 : colour == 4 ? 2 : 4;
    size_t line = ((size_t)w * parts * depth + 7) / 8, want = ((size_t)line + 1) * h;
    uint8_t *raw = malloc(want);
    if (!raw || !inflate((const uint8_t *)packed.s, packed.n, raw, want, why)) { free(raw); buf_free(&packed); return NULL; }
    buf_free(&packed);

    size_t step = ((size_t)parts * depth + 7) / 8;
    for (int y = 0; y < h; y++) { /* take the filtering back out, line by line */
        uint8_t *row = raw + (size_t)y * (line + 1), kind = row[0];
        uint8_t *now = row + 1, *up = y ? raw + (size_t)(y - 1) * (line + 1) + 1 : NULL;
        for (size_t i = 0; i < line; i++) {
            int a = i >= step ? now[i - step] : 0, b = up ? up[i] : 0, c = i >= step && up ? up[i - step] : 0;
            switch (kind) {
                case 1: now[i] = (uint8_t)(now[i] + a); break;
                case 2: now[i] = (uint8_t)(now[i] + b); break;
                case 3: now[i] = (uint8_t)(now[i] + ((a + b) >> 1)); break;
                case 4: now[i] = (uint8_t)(now[i] + paeth(a, b, c)); break;
                default: break;
            }
        }
    }
    uint8_t *rgb = malloc((size_t)w * h * 3);
    if (!rgb) { free(raw); *why = "there is not enough memory for this picture"; return NULL; }
    for (int y = 0; y < h; y++) {
        const uint8_t *row = raw + (size_t)y * (line + 1) + 1;
        uint8_t *to = rgb + (size_t)y * w * 3;
        for (int x = 0; x < w; x++) {
            int v[4] = { 0, 0, 0, 255 };
            if (depth == 16) for (int k = 0; k < parts; k++) v[k] = row[(x * parts + k) * 2];
            else if (depth == 8) for (int k = 0; k < parts; k++) v[k] = row[x * parts + k];
            else { /* 1, 2 or 4 bits, which only a palette uses */
                int per = 8 / depth, at = x / per, shift = 8 - depth * (x % per + 1);
                v[0] = row[at] >> shift & ((1 << depth) - 1);
            }
            int r, g, b2, a = 255;
            if (colour == 3) {
                int i = v[0] < palette_n ? v[0] : 0;
                r = palette[i * 3]; g = palette[i * 3 + 1]; b2 = palette[i * 3 + 2];
                if (has_clear) a = clear[i];
            } else if (colour == 0 || colour == 4) { r = g = b2 = v[0]; if (colour == 4) a = v[1]; }
            else { r = v[0]; g = v[1]; b2 = v[2]; if (colour == 6) a = v[3]; }
            if (a != 255) { r = (r * a + 255 * (255 - a)) / 255; g = (g * a + 255 * (255 - a)) / 255; b2 = (b2 * a + 255 * (255 - a)) / 255; } /* on white */
            to[x * 3] = (uint8_t)r; to[x * 3 + 1] = (uint8_t)g; to[x * 3 + 2] = (uint8_t)b2;
        }
    }
    free(raw);
    *out_w = w; *out_h = h;
    return rgb;
}

/* ---- JPEG, the ordinary kind ---- */

typedef struct {
    uint8_t bits[17], sym[256];      /* how many codes of each length, and what they mean */
    int first[18], from[18];         /* a code of 16 bits does not fit in a short */
} Huff;
typedef struct {
    int id, sx, sy, quant;           /* how many blocks of this part go with one of the smallest */
    int dc_tree, ac_tree, last_dc;
    int bw, bh;                      /* blocks across and down, for the whole picture */
    int wide;                        /* samples a row in out, once spread */
    uint8_t *out;                    /* bw * 8 by bh * 8 samples, then the whole picture */
} Part;

/* Colour is often kept at half size. Spreading it back out by halves, the way the
 * usual reader does, rather than simply repeating it: the picture comes out the same. */
static int spread(Part *p, int w, int h, int maxx, int maxy) {
    int from_w = (w * p->sx + maxx - 1) / maxx, from_h = (h * p->sy + maxy - 1) / maxy;
    int rx = maxx / p->sx, ry = maxy / p->sy, stride = p->bw * 8;
    p->wide = stride;
    if (rx == 1 && ry == 1) return 1;
    uint8_t *to = malloc((size_t)w * h);
    if (!to) return 0;
    for (int y = 0; y < h; y++) {
        int sy = y / ry;
        if (sy > from_h - 1) sy = from_h - 1;
        const uint8_t *now = p->out + (size_t)sy * stride, *near = now;
        int colsum[3] = { 0, 0, 0 }; /* three columns of the smaller picture at a time */
        if (ry == 2) { /* the row above or below, three parts this row to one of that */
            int other = y % 2 ? sy + 1 : sy - 1;
            if (other < 0) other = 0;
            if (other > from_h - 1) other = from_h - 1;
            near = p->out + (size_t)other * stride;
        }
        if (rx != 2) { /* only the rows were halved */
            for (int x = 0; x < w; x++) {
                int sx = x / rx;
                if (sx > from_w - 1) sx = from_w - 1;
                to[(size_t)y * w + x] = ry == 2 ? (uint8_t)((now[sx] * 3 + near[sx] + 2) / 4) : now[sx];
            }
            continue;
        }
        for (int x = 0; x < w; x += 2) {
            int sx = x / 2;
            for (int k = 0; k < 3; k++) {
                int at = sx + k - 1;
                at = at < 0 ? 0 : at > from_w - 1 ? from_w - 1 : at;
                colsum[k] = ry == 2 ? now[at] * 3 + near[at] : now[at] * 4;
            }
            to[(size_t)y * w + x] = (uint8_t)((colsum[1] * 3 + colsum[0] + 8) >> 4);
            if (x + 1 < w) to[(size_t)y * w + x + 1] = (uint8_t)((colsum[1] * 3 + colsum[2] + 7) >> 4);
        }
    }
    free(p->out);
    p->out = to;
    p->wide = w;
    return 1;
}
typedef struct {
    const uint8_t *s; size_t n, at;
    uint32_t hold; int held, marker;
    const char *why;
} Jbits;

static int jpeg_bit(Jbits *b) {
    if (!b->held) {
        if (b->at >= b->n) { b->why = "the picture stops in the middle"; return 0; }
        int v = b->s[b->at++];
        if (v == 0xFF) { /* 0xFF00 stands for a plain 0xFF; anything else ends the run */
            int next = b->at < b->n ? b->s[b->at] : 0xD9;
            if (next == 0) b->at++;
            else { b->marker = next; v = 0; }
        }
        b->hold = (uint32_t)v; b->held = 8;
    }
    b->held--;
    return (int)(b->hold >> b->held) & 1;
}
static int jpeg_bits(Jbits *b, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) v = v << 1 | jpeg_bit(b);
    return v;
}
static int jpeg_value(Jbits *b, int n) { /* a number written the way JPEG writes it */
    if (!n) return 0;
    int v = jpeg_bits(b, n);
    return v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
}
static int jpeg_code(Jbits *b, const Huff *h) {
    int code = 0;
    for (int l = 1; l <= 16; l++) {
        code = code << 1 | jpeg_bit(b);
        if (b->why) return -1;
        if (h->bits[l] && code - h->first[l] < h->bits[l]) return h->sym[h->from[l] + code - h->first[l]];
    }
    b->why = "the picture is damaged";
    return -1;
}
static void huff_make(Huff *h) {
    for (int l = 1, code = 0, k = 0; l <= 16; l++) {
        h->first[l] = code; h->from[l] = k;
        code = (code + h->bits[l]) << 1; k += h->bits[l];
    }
}
static const uint8_t ZIG[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};
static void idct(const int *in, uint8_t *out, int stride) { /* the usual separable one, in floating point */
    static float table[8][8];
    if (!table[0][0]) for (int x = 0; x < 8; x++) for (int u = 0; u < 8; u++)
        table[x][u] = (float)((u ? 0.5 : 0.353553390593273762) * cos((2 * x + 1) * u * 3.14159265358979324 / 16));
    float rows[64];
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
        float v = 0;
        for (int u = 0; u < 8; u++) v += table[x][u] * (float)in[y * 8 + u];
        rows[y * 8 + x] = v;
    }
    for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) {
        float v = 0;
        for (int u = 0; u < 8; u++) v += table[y][u] * rows[u * 8 + x];
        int k = (int)lrintf(v) + 128;
        out[y * stride + x] = (uint8_t)(k < 0 ? 0 : k > 255 ? 255 : k);
    }
}
static uint8_t *jpeg_read(const uint8_t *s, size_t n, int *out_w, int *out_h, const char **why) {
    uint16_t quant[4][64] = { { 0 } };
    Huff dc[4] = { { { 0 }, { 0 }, { 0 }, { 0 } } }, ac[4] = { { { 0 }, { 0 }, { 0 }, { 0 } } };
    Part part[4] = { { 0 } };
    int parts = 0, w = 0, h = 0, restart = 0, maxx = 1, maxy = 1;
    uint8_t *rgb = NULL;
    size_t at = 2;
    for (;;) {
        if (at + 2 > n) { *why = "the picture stops in the middle"; goto fail; }
        if (s[at] != 0xFF) { at++; continue; }
        int kind = s[at + 1];
        at += 2;
        if (kind == 0xD8 || kind == 0x01 || (kind >= 0xD0 && kind <= 0xD7)) continue;
        if (kind == 0xD9) break;
        if (at + 2 > n) { *why = "the picture stops in the middle"; goto fail; }
        size_t len = (size_t)s[at] << 8 | s[at + 1];
        if (len < 2 || at + len > n) { *why = "the picture is damaged"; goto fail; }
        const uint8_t *p = s + at + 2;
        size_t left = len - 2;
        if (kind == 0xC0 || kind == 0xC1) { /* the size and the parts */
            if (left < 6) { *why = "the picture is damaged"; goto fail; }
            h = p[1] << 8 | p[2]; w = p[3] << 8 | p[4]; parts = p[5];
            if (w <= 0 || h <= 0 || (double)w * h > BIG / 4.0) { *why = "the picture is too large"; goto fail; }
            if (parts != 1 && parts != 3) { *why = "the picture has an unusual number of colours"; goto fail; }
            if (left < 6 + (size_t)parts * 3) { *why = "the picture is damaged"; goto fail; }
            for (int i = 0; i < parts; i++) {
                part[i].id = p[6 + i * 3];
                part[i].sx = p[7 + i * 3] >> 4; part[i].sy = p[7 + i * 3] & 15;
                part[i].quant = p[8 + i * 3] & 3;
                if (part[i].sx < 1 || part[i].sy < 1 || part[i].sx > 4 || part[i].sy > 4) { *why = "the picture is damaged"; goto fail; }
                if (part[i].sx > maxx) maxx = part[i].sx;
                if (part[i].sy > maxy) maxy = part[i].sy;
            }
        } else if (kind == 0xC2) { *why = "the picture is a progressive JPEG, which Fred cannot read; save it as PNG or as an ordinary JPEG"; goto fail; }
        else if (kind >= 0xC3 && kind <= 0xCF && kind != 0xC4 && kind != 0xC8 && kind != 0xCC) { *why = "the picture is an unusual kind of JPEG Fred cannot read"; goto fail; }
        else if (kind == 0xC4) { /* the code tables */
            while (left >= 17) {
                int which = *p & 3, is_ac = *p >> 4;
                Huff *t = is_ac ? &ac[which] : &dc[which];
                int all = 0;
                for (int i = 1; i <= 16; i++) { t->bits[i] = p[i]; all += p[i]; }
                if (all > 256 || (size_t)all + 17 > left) { *why = "the picture is damaged"; goto fail; }
                memcpy(t->sym, p + 17, (size_t)all);
                huff_make(t);
                p += 17 + all; left -= 17 + (size_t)all;
            }
        } else if (kind == 0xDB) { /* how much was thrown away */
            while (left >= 65) {
                int which = *p & 3, wide = *p >> 4;
                if (wide && left < 129) { *why = "the picture is damaged"; goto fail; }
                for (int i = 0; i < 64; i++) quant[which][i] = wide ? (uint16_t)(p[1 + i * 2] << 8 | p[2 + i * 2]) : p[1 + i];
                p += 1 + (wide ? 128 : 64); left -= 1 + (size_t)(wide ? 128 : 64);
            }
        } else if (kind == 0xDD) { if (left >= 2) restart = p[0] << 8 | p[1]; }
        else if (kind == 0xDA) { /* the picture itself follows */
            if (!w || !parts) { *why = "the picture is damaged"; goto fail; }
            int in_scan = left ? p[0] : 0;
            if (in_scan != parts) { *why = "the picture is a kind of JPEG Fred cannot read; save it as PNG"; goto fail; }
            for (int i = 0; i < in_scan && 1 + (size_t)i * 2 + 2 <= left; i++) {
                int id = p[1 + i * 2], which = p[2 + i * 2];
                for (int k = 0; k < parts; k++) if (part[k].id == id) { part[k].dc_tree = which >> 4 & 3; part[k].ac_tree = which & 3; }
            }
            at += len;
            int mcux = (w + 8 * maxx - 1) / (8 * maxx), mcuy = (h + 8 * maxy - 1) / (8 * maxy);
            for (int i = 0; i < parts; i++) {
                part[i].bw = mcux * part[i].sx; part[i].bh = mcuy * part[i].sy;
                part[i].out = malloc((size_t)part[i].bw * part[i].bh * 64);
                if (!part[i].out) { *why = "there is not enough memory for this picture"; goto fail; }
            }
            Jbits b = { .s = s + at, .n = n - at };
            int since = 0;
            for (int my = 0; my < mcuy && !b.why; my++) for (int mx = 0; mx < mcux && !b.why; mx++) {
                if (restart && since == restart) { /* the writer starts afresh here */
                    b.held = 0;
                    size_t k = b.at;
                    while (k + 1 < b.n && !(b.s[k] == 0xFF && b.s[k + 1] >= 0xD0 && b.s[k + 1] <= 0xD7)) k++;
                    b.at = k + 2 <= b.n ? k + 2 : b.n;
                    b.marker = 0; since = 0;
                    for (int i = 0; i < parts; i++) part[i].last_dc = 0;
                }
                since++;
                for (int i = 0; i < parts; i++) for (int y = 0; y < part[i].sy; y++) for (int x = 0; x < part[i].sx; x++) {
                    int block[64] = { 0 };
                    int t = jpeg_code(&b, &dc[part[i].dc_tree]);
                    if (t < 0 || t > 15) { if (!b.why) b.why = "the picture is damaged"; break; }
                    part[i].last_dc += jpeg_value(&b, t);
                    block[0] = part[i].last_dc * quant[part[i].quant][0];
                    for (int k = 1; k < 64;) {
                        int code = jpeg_code(&b, &ac[part[i].ac_tree]);
                        if (code < 0) break;
                        if (!(code & 15)) { if (code != 0xF0) break; k += 16; continue; }
                        k += code >> 4;
                        if (k > 63) break;
                        block[ZIG[k]] = jpeg_value(&b, code & 15) * quant[part[i].quant][k];
                        k++;
                    }
                    int bx = mx * part[i].sx + x, by = my * part[i].sy + y;
                    idct(block, part[i].out + ((size_t)by * 8 * part[i].bw * 8) + (size_t)bx * 8, part[i].bw * 8);
                }
            }
            if (b.why) { *why = b.why; goto fail; }
            for (int i = 0; i < parts; i++)
                if (!spread(&part[i], w, h, maxx, maxy)) { *why = "there is not enough memory for this picture"; goto fail; }
            rgb = malloc((size_t)w * h * 3);
            if (!rgb) { *why = "there is not enough memory for this picture"; goto fail; }
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                int v[3] = { 128, 128, 128 };
                for (int i = 0; i < parts; i++) v[i] = part[i].out[(size_t)y * part[i].wide + x];
                uint8_t *to = rgb + ((size_t)y * w + x) * 3;
                if (parts == 1) { to[0] = to[1] = to[2] = (uint8_t)v[0]; continue; }
                double Y = v[0], cb = v[1] - 128.0, cr = v[2] - 128.0;
                double r = Y + 1.402 * cr, g = Y - 0.344136 * cb - 0.714136 * cr, bl = Y + 1.772 * cb;
                to[0] = (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : lrint(r));
                to[1] = (uint8_t)(g < 0 ? 0 : g > 255 ? 255 : lrint(g));
                to[2] = (uint8_t)(bl < 0 ? 0 : bl > 255 ? 255 : lrint(bl));
            }
            break;
        }
        if (kind != 0xDA) at += len;
    }
    if (!rgb) { *why = "the file has no picture in it"; goto fail; }
    for (int i = 0; i < parts; i++) free(part[i].out);
    *out_w = w; *out_h = h;
    return rgb;
fail:
    for (int i = 0; i < 4; i++) free(part[i].out);
    free(rgb);
    return NULL;
}

/* ---- BMP, the simple kinds ---- */

static uint8_t *bmp_read(const uint8_t *s, size_t n, int *out_w, int *out_h, const char **why) {
    if (n < 54) { *why = "the file stops in the middle"; return NULL; }
    uint32_t at = (uint32_t)s[10] | (uint32_t)s[11] << 8 | (uint32_t)s[12] << 16 | (uint32_t)s[13] << 24;
    int w = (int)((uint32_t)s[18] | (uint32_t)s[19] << 8 | (uint32_t)s[20] << 16 | (uint32_t)s[21] << 24);
    int h = (int)((uint32_t)s[22] | (uint32_t)s[23] << 8 | (uint32_t)s[24] << 16 | (uint32_t)s[25] << 24);
    int bits_per = s[28] | s[29] << 8, packed = (int)((uint32_t)s[30] | (uint32_t)s[31] << 8);
    int upside = h > 0;
    if (h < 0) h = -h;
    if (w <= 0 || h <= 0 || (double)w * h > BIG / 4.0) { *why = "the picture is too large"; return NULL; }
    if (packed || (bits_per != 24 && bits_per != 32)) { *why = "the picture is a kind of BMP Fred cannot read; save it as PNG"; return NULL; }
    size_t line = ((size_t)w * (bits_per / 8) + 3) & ~(size_t)3;
    if (at + line * h > n) { *why = "the file stops in the middle"; return NULL; }
    uint8_t *rgb = malloc((size_t)w * h * 3);
    if (!rgb) { *why = "there is not enough memory for this picture"; return NULL; }
    for (int y = 0; y < h; y++) {
        const uint8_t *row = s + at + line * (size_t)(upside ? h - 1 - y : y);
        for (int x = 0; x < w; x++) { /* BMP keeps them blue first */
            rgb[((size_t)y * w + x) * 3] = row[x * (bits_per / 8) + 2];
            rgb[((size_t)y * w + x) * 3 + 1] = row[x * (bits_per / 8) + 1];
            rgb[((size_t)y * w + x) * 3 + 2] = row[x * (bits_per / 8)];
        }
    }
    *out_w = w; *out_h = h;
    return rgb;
}

/* ---- GIF, one frame ---- */

static uint8_t *gif_read(const uint8_t *s, size_t n, int *out_w, int *out_h, const char **why) {
    In in = { .s = s, .n = n, .at = 6 };
    const uint8_t *p;
    if (!take(&in, 7, &p)) { *why = in.why; return NULL; }
    int w = p[0] | p[1] << 8, h = p[2] | p[3] << 8, flags = p[4];
    uint8_t table[256 * 3] = { 0 };
    int table_n = flags & 0x80 ? 2 << (flags & 7) : 0;
    if (table_n) { if (!take(&in, (size_t)table_n * 3, &p)) { *why = in.why; return NULL; } memcpy(table, p, (size_t)table_n * 3); }
    int clear_at = -1;
    for (;;) { /* up to the first picture */
        if (!take(&in, 1, &p)) { *why = in.why; return NULL; }
        if (*p == 0x3B) { *why = "the file has no picture in it"; return NULL; }
        if (*p == 0x21) { /* an extra block */
            if (!take(&in, 1, &p)) { *why = in.why; return NULL; }
            int kind = *p;
            for (;;) {
                if (!take(&in, 1, &p)) { *why = in.why; return NULL; }
                int len = *p;
                if (!len) break;
                if (!take(&in, (size_t)len, &p)) { *why = in.why; return NULL; }
                if (kind == 0xF9 && len >= 4 && (p[0] & 1)) clear_at = p[3];
            }
            continue;
        }
        if (*p == 0x2C) break;
        *why = "the file is damaged"; return NULL;
    }
    if (!take(&in, 9, &p)) { *why = in.why; return NULL; }
    int x0 = p[0] | p[1] << 8, y0 = p[2] | p[3] << 8, fw = p[4] | p[5] << 8, fh = p[6] | p[7] << 8, f2 = p[8];
    int in_passes = f2 & 0x40;
    if (f2 & 0x80) {
        table_n = 2 << (f2 & 7);
        if (!take(&in, (size_t)table_n * 3, &p)) { *why = in.why; return NULL; }
        memcpy(table, p, (size_t)table_n * 3);
    }
    if (w <= 0 || h <= 0 || fw <= 0 || fh <= 0 || x0 + fw > w || y0 + fh > h) { *why = "the file is damaged"; return NULL; }
    if (!take(&in, 1, &p)) { *why = in.why; return NULL; }
    int least = *p + 1;
    if (least < 2 || least > 12) { *why = "the file is damaged"; return NULL; }
    Buf packed = { 0 };
    for (;;) { /* the pieces are strung together */
        if (!take(&in, 1, &p)) { buf_free(&packed); *why = in.why; return NULL; }
        if (!*p) break;
        size_t len = *p;
        if (!take(&in, len, &p)) { buf_free(&packed); *why = in.why; return NULL; }
        buf_add(&packed, (const char *)p, len);
    }
    uint8_t *index = calloc((size_t)fw * fh, 1);
    if (!index) { buf_free(&packed); *why = "there is not enough memory for this picture"; return NULL; }
    /* The packing GIF uses: every new pair of (code, next byte) becomes a code of its own. */
    uint16_t before[4096];
    uint8_t last[4096], stack[4096];
    int clear_code = 1 << (least - 1), end_code = clear_code + 1;
    int size = least, next = end_code + 1, prev = -1;
    uint32_t hold = 0;
    int held = 0;
    size_t where = 0, done = 0;
    for (int i = 0; i < clear_code; i++) { before[i] = 0xFFFF; last[i] = (uint8_t)i; }
    for (;;) {
        while (held < size && where < packed.n) { hold |= (uint32_t)(uint8_t)packed.s[where++] << held; held += 8; }
        if (held < size) break;
        int now = (int)(hold & (uint32_t)((1 << size) - 1));
        hold >>= size; held -= size;
        if (now == clear_code) { size = least; next = end_code + 1; prev = -1; continue; }
        if (now == end_code) break;
        if (now > next || (now == next && prev < 0)) break; /* damaged */
        int sp = 0, walk = now == next ? prev : now;
        while (walk != 0xFFFF && sp < 4096) { stack[sp++] = last[walk]; walk = before[walk]; }
        if (!sp) break;
        uint8_t first = stack[sp - 1];
        for (int i = sp - 1; i >= 0 && done < (size_t)fw * fh; i--) index[done++] = stack[i];
        if (now == next && done < (size_t)fw * fh) index[done++] = first;
        if (prev >= 0 && next < 4096) {
            before[next] = (uint16_t)prev; last[next] = first;
            if (++next == (1 << size) && size < 12) size++;
        }
        prev = now;
        if (done >= (size_t)fw * fh) break;
    }
    buf_free(&packed);
    uint8_t *rgb = malloc((size_t)w * h * 3);
    if (!rgb) { free(index); *why = "there is not enough memory for this picture"; return NULL; }
    memset(rgb, 255, (size_t)w * h * 3);
    static const int pass_from[4] = { 0, 4, 2, 1 }, pass_step[4] = { 8, 8, 4, 2 };
    for (int row = 0, y = 0; row < fh; row++) {
        if (in_passes) { /* written as four passes down the picture */
            int p2 = 0, k = row;
            while (p2 < 3 && k >= (fh - pass_from[p2] + pass_step[p2] - 1) / pass_step[p2]) { k -= (fh - pass_from[p2] + pass_step[p2] - 1) / pass_step[p2]; p2++; }
            y = pass_from[p2] + k * pass_step[p2];
        } else y = row;
        if (y >= fh) continue;
        for (int x = 0; x < fw; x++) {
        int i = index[(size_t)row * fw + x];
        if (i == clear_at) continue;
        uint8_t *to = rgb + (((size_t)(y + y0) * w) + x + x0) * 3;
        to[0] = table[i * 3]; to[1] = table[i * 3 + 1]; to[2] = table[i * 3 + 2];
        }
    }
    free(index);
    *out_w = w; *out_h = h;
    return rgb;
}

uint8_t *picture_read(const void *data, size_t n, int *w, int *h, const char **why) {
    const uint8_t *s = data;
    const char *mine = "the file is not a PNG, JPEG, GIF or BMP picture";
    if (!why) why = &mine;
    *why = mine;
    if (n > 8 && !memcmp(s, "\x89PNG\r\n\x1a\n", 8)) return png_read(s, n, w, h, why);
    if (n > 3 && s[0] == 0xFF && s[1] == 0xD8) return jpeg_read(s, n, w, h, why);
    if (n > 6 && !memcmp(s, "GIF8", 4)) return gif_read(s, n, w, h, why);
    if (n > 54 && s[0] == 'B' && s[1] == 'M') return bmp_read(s, n, w, h, why);
    return NULL;
}
