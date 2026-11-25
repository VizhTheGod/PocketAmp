#ifndef IMAGE_H
#define IMAGE_H

#include "gfx.h"

Texture *image_load_cover_file(const char *path, int size);
Texture *image_load_cover_mem(const unsigned char *buf, unsigned long len,
                              int size);

Texture *image_load_jpeg_file(const char *path, int size);
Texture *image_load_jpeg_mem(const unsigned char *buf, unsigned long len,
                             int size);
Texture *image_make_placeholder(int size, unsigned int seed);

/* Loads a PNG (with full 8-bit alpha channel) or JPEG image at its native
 * resolution (clamped to PSP GU 512x512 max) without square cropping or
 * dithering, for custom theme backgrounds, frames, stickers, and icons. */
Texture *image_load_rgba_file(const char *path);

void image_set_dither(int on);
int  image_dither(void);

void image_set_corner_radius(int radius);
int  image_corner_radius(void);
void image_apply_rounded_corners(Texture *t, int radius);

#endif
