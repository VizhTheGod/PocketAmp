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

/* Loads a PNG (with full 8-bit alpha channel), JPEG, or BMP image at its native
 * resolution (clamped to PSP GU 512x512 max) without square cropping or
 * dithering, for custom theme backgrounds, wallpapers, frames, and icons. */
Texture *image_load_rgba_file(const char *path);

/* Fast content signature of a texture's pixel buffer to detect cover changes
 * even when malloc reuses the same Texture* address. */
unsigned int image_texture_sig(const Texture *t);

/* Downsamples a source cover texture (16:9 center crop) into a 128x64 target
 * texture and runs a 3-pass Separable Box Blur (radius r = 5), then uploads
 * to PSP GE dcache. */
void image_blur_from_cover(Texture *dst_128x64, const Texture *src,
                           unsigned int bg_col);

/* Extracts a vibrant dominant accent color from a cover texture, ensuring
 * strong luminance contrast against bg_col. */
unsigned int image_extract_accent_color(const Texture *src, unsigned int bg_col,
                                        unsigned int fallback_accent);

void image_set_dither(int on);
int  image_dither(void);

void image_set_corner_radius(int radius);
int  image_corner_radius(void);
void image_apply_rounded_corners(Texture *t, int radius);

#endif
