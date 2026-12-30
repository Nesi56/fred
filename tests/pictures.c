/* Checks the picture reader from the outside: tests/test_pictures.py makes the files
 * and says what should come out.
 *
 *   pictures read FILE...     each: name, width, height, and a number made from the pixels
 *   pictures fit W H MOST     the size Fred would use for a picture that size
 *   pictures resize FILE W H  the pixels after resizing, as the same kind of number
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../engine/picture.h"

static unsigned long long number_of(const unsigned char *p, size_t n) { /* one number that changes with any pixel */
    unsigned long long h = 14695981039346656037ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static unsigned char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = malloc(len > 0 ? (size_t)len : 1);
    if (!d || fread(d, 1, (size_t)len, f) != (size_t)len) { free(d); fclose(f); return NULL; }
    fclose(f);
    *n = (size_t)len;
    return d;
}
int main(int argc, char **argv) {
    if (argc > 4 && !strcmp(argv[1], "fit")) {
        int w, h;
        picture_fit(atoi(argv[2]), atoi(argv[3]), atol(argv[4]), &w, &h);
        printf("%d %d\n", w, h);
        return 0;
    }
    if (argc > 4 && !strcmp(argv[1], "resize")) {
        size_t n = 0;
        unsigned char *d = slurp(argv[2], &n);
        int w = 0, h = 0, to_w = atoi(argv[3]), to_h = atoi(argv[4]);
        const char *why = NULL;
        unsigned char *rgb = d ? picture_read(d, n, &w, &h, &why) : NULL;
        if (!rgb) return fprintf(stderr, "no: %s\n", why ? why : "cannot read the file"), 1;
        float *pix = malloc((size_t)to_w * to_h * 3 * sizeof *pix);
        unsigned char *out = malloc((size_t)to_w * to_h * 3);
        if (!pix || !out) return 1;
        picture_resize(rgb, w, h, pix, to_w, to_h);
        for (int c = 0; c < 3; c++) for (int i = 0; i < to_w * to_h; i++) { /* back to plain bytes, in rows */
            float v = (pix[(size_t)c * to_w * to_h + i] + 1.f) * 127.5f;
            out[(size_t)i * 3 + c] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : (int)(v + 0.5f));
        }
        printf("%d %d %llu\n", to_w, to_h, number_of(out, (size_t)to_w * to_h * 3));
        free(d); free(rgb); free(pix); free(out);
        return 0;
    }
    if (argc < 3 || strcmp(argv[1], "read")) return fprintf(stderr, "pictures read FILE... | fit W H MOST | resize FILE W H\n"), 2;
    int bad = 0;
    for (int i = 2; i < argc; i++) {
        size_t n = 0;
        unsigned char *d = slurp(argv[i], &n);
        int w = 0, h = 0;
        const char *why = NULL;
        unsigned char *rgb = d ? picture_read(d, n, &w, &h, &why) : NULL;
        const char *name = strrchr(argv[i], '/');
        name = name ? name + 1 : argv[i];
        if (!rgb) { printf("%s no %s\n", name, why ? why : "cannot read the file"); bad++; }
        else printf("%s %d %d %llu\n", name, w, h, number_of(rgb, (size_t)w * h * 3));
        free(d);
        free(rgb);
    }
    return bad ? 1 : 0;
}
