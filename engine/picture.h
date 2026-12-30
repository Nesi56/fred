/* Pictures: a file in, and what the model can look at out. */
#ifndef FRED_PICTURE_H
#define FRED_PICTURE_H
#include <stddef.h>
#include <stdint.h>

#define PATCH 16        /* pixels a patch */
#define MERGE 2         /* patches a token, each way */
#define PART (PATCH * MERGE)

/* Reads PNG, JPEG, GIF or BMP into width * height * 3 bytes, red green blue.
 * NULL if it cannot: why says what is wrong, in words for the person. */
uint8_t *picture_read(const void *data, size_t n, int *w, int *h, const char **why);

/* The size the model wants for a picture of this size: both sides a multiple of
 * PART, as near the original shape as can be, within most pixels. */
void picture_fit(int w, int h, long most, int *to_w, int *to_h);

/* Bicubic, and averaged where it shrinks, as the people who trained the model did it.
 * from is w * h * 3 bytes; to is to_w * to_h * 3 floats, each -1 to 1. */
void picture_resize(const uint8_t *from, int w, int h, float *to, int to_w, int to_h);

/* The part that turns a picture into something the model can read. The file is
 * the mmproj one. 0 if all is well. */
int eye_open(const char *path);
int eye_ready(void);
void eye_close(void);
/* Looks at one picture: gives rows of DIM floats, (w / PART) * (h / PART) of them,
 * which stand in for as many tokens. The caller frees it. NULL if it cannot. */
float *eye_look(const uint8_t *rgb, int w, int h, long most, int *rows, int *grid_w, int *grid_h, const char **why);
extern void (*eye_progress)(int done, int all); /* how far it is, or NULL */
#endif
