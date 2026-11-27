#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <setjmp.h>
#include <jpeglib.h>
#include <png.h>

#include "image.h"
#include "theme.h"
#include "wsz.h"

static int g_cover_dither = 0;
static int g_cover_radius = 0;

void image_set_dither(int on) { g_cover_dither = on ? 1 : 0; }
int  image_dither(void)       { return g_cover_dither; }

void image_set_corner_radius(int radius) { g_cover_radius = (radius > 0) ? radius : 0; }
int  image_corner_radius(void)           { return g_cover_radius; }

struct jerr_mgr {
    struct jpeg_error_mgr pub;
    jmp_buf jb;
};

static void jerr_exit(j_common_ptr cinfo)
{
    struct jerr_mgr *e = (struct jerr_mgr *)cinfo->err;
    longjmp(e->jb, 1);
}

static const unsigned char bayer8[8][8] = {
    {  0, 48, 12, 60,  3, 51, 15, 63 },
    { 32, 16, 44, 28, 35, 19, 47, 31 },
    {  8, 56,  4, 52, 11, 59,  7, 55 },
    { 40, 24, 36, 20, 43, 27, 39, 23 },
    {  2, 50, 14, 62,  1, 49, 13, 61 },
    { 34, 18, 46, 30, 33, 17, 45, 29 },
    { 10, 58,  6, 54,  9, 57,  5, 53 },
    { 42, 26, 38, 22, 41, 25, 37, 21 },
};

static void dither_tex(Texture *t)
{
    unsigned int ink = g_theme->cover_ink | 0xFF000000u;
    int invert = g_theme->cover_invert;
    int y, x;
    for (y = 0; y < t->h; y++) {
        for (x = 0; x < t->w; x++) {
            unsigned int px = t->data[y * t->tw + x];
            int r = px & 0xFF, g = (px >> 8) & 0xFF, b = (px >> 16) & 0xFF;
            int L = (r * 77 + g * 150 + b * 29) >> 8;
            int thr = bayer8[y & 7][x & 7] * 4 + 2;
            int on = invert ? (L > thr) : ((255 - L) > thr);
            t->data[y * t->tw + x] = on ? ink : 0u;
        }
    }
}

static void clamp_texture_borders(Texture *t)
{
    int x, y;
    if (!t || !t->data || t->w <= 0 || t->h <= 0) return;
    if (t->w < t->tw) {
        for (y = 0; y < t->h; y++)
            t->data[y * t->tw + t->w] = t->data[y * t->tw + (t->w - 1)];
    }
    if (t->h < t->th) {
        for (x = 0; x < t->w; x++)
            t->data[t->h * t->tw + x] = t->data[(t->h - 1) * t->tw + x];
        if (t->w < t->tw)
            t->data[t->h * t->tw + t->w] = t->data[(t->h - 1) * t->tw + (t->w - 1)];
    }
}

void image_apply_rounded_corners(Texture *t, int radius)
{
    int x, y, max_r;
    float r;
    if (!t || !t->data || t->w <= 0 || t->h <= 0 || radius <= 0)
        return;

    max_r = (t->w < t->h ? t->w : t->h) / 2;
    if (radius > max_r) radius = max_r;
    r = (float)radius;

    for (y = 0; y < t->h; y++) {
        float cy = -1.0f;
        if (y < radius)            cy = r;
        else if (y >= t->h - radius) cy = (float)(t->h - radius);

        for (x = 0; x < t->w; x++) {
            float cx = -1.0f;
            uint32_t px = t->data[y * t->tw + x];
            unsigned int a = (px >> 24) & 0xFFu;
            if (a == 0) continue;

            if (x < radius)            cx = r;
            else if (x >= t->w - radius) cx = (float)(t->w - radius);

            if (cx >= 0.0f && cy >= 0.0f) {
                float dx = ((float)x + 0.5f) - cx;
                float dy = ((float)y + 0.5f) - cy;
                float dist = sqrtf(dx * dx + dy * dy);
                float cov = (r + 0.5f) - dist;
                if (cov <= 0.0f) {
                    t->data[y * t->tw + x] = px & 0x00FFFFFFu;
                } else if (cov < 1.0f) {
                    unsigned int na = (unsigned int)((float)a * cov + 0.5f);
                    t->data[y * t->tw + x] = (px & 0x00FFFFFFu) | (na << 24);
                }
            }
        }
    }

    clamp_texture_borders(t);
    tex_upload(t);
}

static inline int clamp_u8(int v)
{
    if (v < 0)   return 0;
    if (v > 255) return 255;
    return v;
}

static Texture *finish_decode(unsigned char *rgb, int dw, int dh, int size)
{
    Texture *t;
    int crop, ox, oy, y, x;

    crop = (dw < dh) ? dw : dh;
    if (crop <= 0) return NULL;
    ox = (dw - crop) / 2;
    oy = (dh - crop) / 2;

    t = tex_create(size, size);
    if (!t) return NULL;

    for (y = 0; y < size; y++) {
        /* 2x2 sub-pixel supersampling on top of integer box-filter range */
        float fy0 = (float)oy + ((float)y       * (float)crop) / (float)size;
        float fy1 = (float)oy + ((float)(y + 1) * (float)crop) / (float)size;
        int sy0 = (int)fy0;
        int sy1 = (int)(fy1 + 0.999f);
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy0 < 0)    sy0 = 0;
        if (sy1 > dh)   sy1 = dh;

        for (x = 0; x < size; x++) {
            float fx0 = (float)ox + ((float)x       * (float)crop) / (float)size;
            float fx1 = (float)ox + ((float)(x + 1) * (float)crop) / (float)size;
            int sx0 = (int)fx0;
            int sx1 = (int)(fx1 + 0.999f);
            unsigned int sr = 0, sg = 0, sb = 0, wsum = 0;
            int yy, xx, r, g, b;

            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sx0 < 0)    sx0 = 0;
            if (sx1 > dw)   sx1 = dw;

            for (yy = sy0; yy < sy1; yy++) {
                const unsigned char *row = rgb + (size_t)yy * dw * 3;
                unsigned int wy = (yy > sy0 && yy + 1 < sy1) ? 2u : 1u;
                for (xx = sx0; xx < sx1; xx++) {
                    const unsigned char *p = row + (size_t)xx * 3;
                    unsigned int wx = (xx > sx0 && xx + 1 < sx1) ? 2u : 1u;
                    unsigned int w  = wx * wy;
                    sr += (unsigned int)p[0] * w;
                    sg += (unsigned int)p[1] * w;
                    sb += (unsigned int)p[2] * w;
                    wsum += w;
                }
            }
            if (wsum == 0) wsum = 1;
            r = (int)(sr / wsum);
            g = (int)(sg / wsum);
            b = (int)(sb / wsum);

            if (!g_cover_dither) {
                /* Subtle vibrancy & micro-contrast boost for crisp True Color covers */
                int luma = (r * 77 + g * 150 + b * 29) >> 8;
                /* Slight contrast S-curve (~5%) around midpoint 128 */
                r = 128 + (((r - 128) * 268) >> 8);
                g = 128 + (((g - 128) * 268) >> 8);
                b = 128 + (((b - 128) * 268) >> 8);
                /* Vibrancy saturation boost (~11%) around luminance */
                r = luma + (((r - luma) * 284) >> 8);
                g = luma + (((g - luma) * 284) >> 8);
                b = luma + (((b - luma) * 284) >> 8);
                r = clamp_u8(r);
                g = clamp_u8(g);
                b = clamp_u8(b);
            }

            t->data[y * t->tw + x] = RGBA(r, g, b, 255);
        }
    }

    if (g_cover_dither) {
        dither_tex(t);
    } else if (g_cover_radius > 0) {
        image_apply_rounded_corners(t, g_cover_radius);
    }

    clamp_texture_borders(t);
    tex_upload(t);
    return t;
}

static Texture *decode_common(struct jpeg_decompress_struct *cinfo, int size)
{
    unsigned char *rgb = NULL;
    Texture *tex = NULL;
    int dw, dh, denom, row_stride, target_decode_min;
    JSAMPROW rowptr[1];

    cinfo->out_color_space = JCS_RGB;

    jpeg_calc_output_dimensions(cinfo);
    target_decode_min = size * 2;
    if (target_decode_min > 512) target_decode_min = 512;
    denom = 1;
    while (denom < 8) {
        int ow = (int)cinfo->image_width / (denom * 2);
        int oh = (int)cinfo->image_height / (denom * 2);
        if (ow < target_decode_min || oh < target_decode_min) break;
        denom *= 2;
    }
    cinfo->scale_num = 1;
    cinfo->scale_denom = denom;

    jpeg_start_decompress(cinfo);
    dw = cinfo->output_width;
    dh = cinfo->output_height;
    if (cinfo->output_components != 3 || dw <= 0 || dh <= 0) {
        jpeg_abort_decompress(cinfo);
        return NULL;
    }

    row_stride = dw * 3;
    rgb = (unsigned char *)malloc((size_t)row_stride * dh);
    if (!rgb) { jpeg_abort_decompress(cinfo); return NULL; }

    while ((int)cinfo->output_scanline < dh) {
        rowptr[0] = rgb + (size_t)cinfo->output_scanline * row_stride;
        jpeg_read_scanlines(cinfo, rowptr, 1);
    }
    jpeg_finish_decompress(cinfo);

    tex = finish_decode(rgb, dw, dh, size);
    free(rgb);
    return tex;
}

Texture *image_load_jpeg_file(const char *path, int size)
{
    struct jpeg_decompress_struct cinfo;
    struct jerr_mgr jerr;
    Texture *tex = NULL;
    FILE *fp;

    if (!path || !path[0]) return NULL;
    fp = fopen(path, "rb");
    if (!fp) return NULL;

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jerr_exit;
    if (setjmp(jerr.jb)) {
        jpeg_destroy_decompress(&cinfo);
        fclose(fp);
        return NULL;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, fp);
    jpeg_read_header(&cinfo, TRUE);
    tex = decode_common(&cinfo, size);
    jpeg_destroy_decompress(&cinfo);
    fclose(fp);
    return tex;
}

Texture *image_load_jpeg_mem(const unsigned char *buf, unsigned long len,
                             int size)
{
    struct jpeg_decompress_struct cinfo;
    struct jerr_mgr jerr;
    Texture *tex = NULL;

    if (!buf || len == 0) return NULL;

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jerr_exit;
    if (setjmp(jerr.jb)) {
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (unsigned char *)buf, len);
    jpeg_read_header(&cinfo, TRUE);
    tex = decode_common(&cinfo, size);
    jpeg_destroy_decompress(&cinfo);
    return tex;
}

static Texture *png_decode(png_image *img, int size)
{
    unsigned char *rgb;
    Texture *t;

    img->format = PNG_FORMAT_RGB;
    rgb = (unsigned char *)malloc(PNG_IMAGE_SIZE(*img));
    if (!rgb) { png_image_free(img); return NULL; }

    if (!png_image_finish_read(img, NULL, rgb, 0, NULL)) {
        free(rgb); png_image_free(img); return NULL;
    }
    t = finish_decode(rgb, (int)img->width, (int)img->height, size);
    free(rgb);
    png_image_free(img);
    return t;
}

static Texture *image_load_png_mem(const unsigned char *buf, unsigned long len,
                                   int size)
{
    png_image img;
    memset(&img, 0, sizeof(img));
    img.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&img, buf, len)) return NULL;
    return png_decode(&img, size);
}

static Texture *image_load_png_file(const char *path, int size)
{
    png_image img;
    memset(&img, 0, sizeof(img));
    img.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&img, path)) return NULL;
    return png_decode(&img, size);
}

Texture *image_load_cover_mem(const unsigned char *buf, unsigned long len,
                              int size)
{
    if (!buf || len < 4) return NULL;
    if (buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G')
        return image_load_png_mem(buf, len, size);
    if (buf[0] == 0xFF && buf[1] == 0xD8)
        return image_load_jpeg_mem(buf, len, size);
    return NULL;
}

Texture *image_load_cover_file(const char *path, int size)
{
    unsigned char sig[4];
    FILE *fp;
    size_t n;

    if (!path || !path[0]) return NULL;
    fp = fopen(path, "rb");
    if (!fp) return NULL;
    n = fread(sig, 1, 4, fp);
    fclose(fp);

    if (n >= 4 && sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G')
        return image_load_png_file(path, size);
    return image_load_jpeg_file(path, size);
}

Texture *image_make_placeholder(int size, unsigned int seed)
{
    Texture *t = tex_create(size, size);
    float cx, cy, rmax, pitch;
    int y, x;

    if (!t) return NULL;
    cx = size * 0.5f;
    cy = size * 0.5f;
    rmax = size * 0.5f;
    pitch = 0.7f + (float)(seed & 7) * 0.12f;

    for (y = 0; y < size; y++) {
        for (x = 0; x < size; x++) {
            float dx = x + 0.5f - cx;
            float dy = y + 0.5f - cy;
            float d  = sqrtf(dx * dx + dy * dy);
            float dn = d / rmax;
            float ring = 0.5f + 0.5f * sinf(d * pitch);
            float base = 1.0f - dn * 0.78f;
            float v;
            int L;
            if (base < 0.0f) base = 0.0f;
            v = base * 0.70f + ring * 0.30f;
            if (d < size * 0.045f) v = 0.05f;
            L = (int)(34.0f + 196.0f * v);
            if (L < 18) L = 18;
            if (L > 232) L = 232;
            t->data[y * t->tw + x] = RGBA(L, L, L, 255);
        }
    }
    if (g_cover_dither) {
        dither_tex(t);
    } else if (g_cover_radius > 0) {
        image_apply_rounded_corners(t, g_cover_radius);
    }
    clamp_texture_borders(t);
    tex_upload(t);
    return t;
}

static Texture *rgba_to_texture(const unsigned char *rgba, int sw, int sh)
{
    Texture *t;
    int dw, dh, x, y;

    if (!rgba || sw <= 0 || sh <= 0) return NULL;
    dw = (sw > 512) ? 512 : sw;
    dh = (sh > 512) ? 512 : sh;

    t = tex_create(dw, dh);
    if (!t) return NULL;

    if (dw == sw && dh == sh) {
        for (y = 0; y < dh; y++) {
            const unsigned char *src = rgba + (size_t)y * sw * 4;
            uint32_t *dst = t->data + (size_t)y * t->tw;
            for (x = 0; x < dw; x++) {
                dst[x] = RGBA(src[0], src[1], src[2], src[3]);
                src += 4;
            }
        }
    } else {
        for (y = 0; y < dh; y++) {
            int sy0 = (int)((long long)y * sh / dh);
            int sy1 = (int)((long long)(y + 1) * sh / dh);
            if (sy1 <= sy0) sy1 = sy0 + 1;
            if (sy1 > sh)   sy1 = sh;
            for (x = 0; x < dw; x++) {
                int sx0 = (int)((long long)x * sw / dw);
                int sx1 = (int)((long long)(x + 1) * sw / dw);
                unsigned int sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
                int yy, xx;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                if (sx1 > sw)   sx1 = sw;
                for (yy = sy0; yy < sy1; yy++) {
                    const unsigned char *row = rgba + (size_t)yy * sw * 4;
                    for (xx = sx0; xx < sx1; xx++) {
                        const unsigned char *p = row + (size_t)xx * 4;
                        sr += p[0]; sg += p[1]; sb += p[2]; sa += p[3];
                        cnt++;
                    }
                }
                if (cnt == 0) cnt = 1;
                t->data[y * t->tw + x] = RGBA(sr / cnt, sg / cnt, sb / cnt, sa / cnt);
            }
        }
    }

    clamp_texture_borders(t);
    tex_upload(t);
    return t;
}

static Texture *image_load_png_rgba_file(const char *path)
{
    png_image img;
    unsigned char *rgba;
    Texture *t;

    memset(&img, 0, sizeof(img));
    img.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&img, path))
        return NULL;

    img.format = PNG_FORMAT_RGBA;
    rgba = (unsigned char *)malloc(PNG_IMAGE_SIZE(img));
    if (!rgba) {
        png_image_free(&img);
        return NULL;
    }

    if (!png_image_finish_read(&img, NULL, rgba, 0, NULL)) {
        free(rgba);
        png_image_free(&img);
        return NULL;
    }

    t = rgba_to_texture(rgba, (int)img.width, (int)img.height);
    free(rgba);
    png_image_free(&img);
    return t;
}

static Texture *image_load_jpeg_rgba_file(const char *path)
{
    struct jpeg_decompress_struct cinfo;
    struct jerr_mgr jerr;
    unsigned char *rgb = NULL;
    unsigned char *rgba = NULL;
    Texture *tex = NULL;
    FILE *fp;
    int dw, dh, denom, row_stride, i, npix;
    JSAMPROW rowptr[1];

    fp = fopen(path, "rb");
    if (!fp) return NULL;

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jerr_exit;
    if (setjmp(jerr.jb)) {
        free(rgb);
        free(rgba);
        jpeg_destroy_decompress(&cinfo);
        fclose(fp);
        return NULL;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, fp);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;

    jpeg_calc_output_dimensions(&cinfo);
    denom = 1;
    while (denom < 8) {
        int ow = (int)cinfo.image_width / denom;
        int oh = (int)cinfo.image_height / denom;
        if (ow <= 512 && oh <= 512) break;
        denom *= 2;
    }
    cinfo.scale_num = 1;
    cinfo.scale_denom = (unsigned int)denom;

    jpeg_start_decompress(&cinfo);
    dw = (int)cinfo.output_width;
    dh = (int)cinfo.output_height;
    if (cinfo.output_components != 3 || dw <= 0 || dh <= 0) {
        jpeg_abort_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        fclose(fp);
        return NULL;
    }

    row_stride = dw * 3;
    rgb = (unsigned char *)malloc((size_t)row_stride * dh);
    if (!rgb) {
        jpeg_abort_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        fclose(fp);
        return NULL;
    }

    while ((int)cinfo.output_scanline < dh) {
        rowptr[0] = rgb + (size_t)cinfo.output_scanline * row_stride;
        jpeg_read_scanlines(&cinfo, rowptr, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    fclose(fp);

    npix = dw * dh;
    rgba = (unsigned char *)malloc((size_t)npix * 4);
    if (rgba) {
        for (i = 0; i < npix; i++) {
            rgba[i * 4 + 0] = rgb[i * 3 + 0];
            rgba[i * 4 + 1] = rgb[i * 3 + 1];
            rgba[i * 4 + 2] = rgb[i * 3 + 2];
            rgba[i * 4 + 3] = 255;
        }
        tex = rgba_to_texture(rgba, dw, dh);
        free(rgba);
    }
    free(rgb);
    return tex;
}

static Texture *image_load_bmp_rgba_file(const char *path)
{
    FILE *fp;
    long sz;
    unsigned char *buf;
    uint32_t *px;
    int w = 0, h = 0;
    Texture *tex = NULL;

    fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    sz = ftell(fp);
    if (sz <= 14 || sz > 4 * 1024 * 1024) { fclose(fp); return NULL; }
    rewind(fp);

    buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return NULL; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);

    px = wsz_decode_image(buf, (size_t)sz, &w, &h);
    free(buf);
    if (!px) return NULL;

    tex = rgba_to_texture((const unsigned char *)px, w, h);
    free(px);
    return tex;
}

Texture *image_load_rgba_file(const char *path)
{
    unsigned char sig[4];
    FILE *fp;
    size_t n;

    if (!path || !path[0]) return NULL;
    fp = fopen(path, "rb");
    if (!fp) return NULL;
    n = fread(sig, 1, 4, fp);
    fclose(fp);

    if (n >= 4 && sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G')
        return image_load_png_rgba_file(path);
    if (n >= 2 && sig[0] == 0xFF && sig[1] == 0xD8)
        return image_load_jpeg_rgba_file(path);
    if (n >= 2 && sig[0] == 'B' && sig[1] == 'M')
        return image_load_bmp_rgba_file(path);
    return NULL;
}

unsigned int image_texture_sig(const Texture *t)
{
    unsigned int h = 2166136261u;
    int x, y;
    if (!t || !t->data || t->w <= 0 || t->h <= 0) return 0;
    h ^= (unsigned int)t->w; h *= 16777619u;
    h ^= (unsigned int)t->h; h *= 16777619u;
    for (y = 0; y < 4; y++) {
        int sy = ((y * 2 + 1) * t->h) / 8;
        const uint32_t *row = t->data + sy * t->tw;
        for (x = 0; x < 4; x++) {
            int sx = ((x * 2 + 1) * t->w) / 8;
            h ^= row[sx];
            h *= 16777619u;
        }
    }
    return h ? h : 1u;
}

void image_blur_from_cover(Texture *dst, const Texture *src, unsigned int bg_col)
{
    const int bw = 128, bh = 64, rad = 5, ksz = 11;
    int sw, sh, crop_w, crop_h, ox, oy;
    int bg_r = (int)(bg_col & 0xFFu);
    int bg_g = (int)((bg_col >> 8) & 0xFFu);
    int bg_b = (int)((bg_col >> 16) & 0xFFu);
    int x, y, pass;
    uint32_t line[128];

    if (!dst || !dst->data || dst->w != bw || dst->h != bh) return;

    if (!src || !src->data || src->w <= 0 || src->h <= 0) {
        uint32_t fill = RGBA(bg_r, bg_g, bg_b, 255);
        for (y = 0; y < bh; y++)
            for (x = 0; x < bw; x++)
                dst->data[y * dst->tw + x] = fill;
        tex_upload(dst);
        return;
    }

    sw = src->w;
    sh = src->h;
    crop_w = sw;
    crop_h = (sw * 9) / 16;
    if (crop_h > sh) {
        crop_h = sh;
        crop_w = (sh * 16) / 9;
    }
    if (crop_w < 1) crop_w = 1;
    if (crop_h < 1) crop_h = 1;
    ox = (sw - crop_w) / 2;
    oy = (sh - crop_h) / 2;

    /* Step 1: Downsample 16:9 center crop from src into 128x64 buffer */
    for (y = 0; y < bh; y++) {
        int sy0 = oy + (y * crop_h) / bh;
        int sy1 = oy + ((y + 1) * crop_h) / bh;
        uint32_t *drow = dst->data + y * dst->tw;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy1 > sh)   sy1 = sh;
        for (x = 0; x < bw; x++) {
            int sx0 = ox + (x * crop_w) / bw;
            int sx1 = ox + ((x + 1) * crop_w) / bw;
            int yy, xx, sr = 0, sg = 0, sb = 0, cnt = 0;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sx1 > sw)   sx1 = sw;
            for (yy = sy0; yy < sy1; yy++) {
                const uint32_t *srow = src->data + yy * src->tw;
                for (xx = sx0; xx < sx1; xx++) {
                    uint32_t px = srow[xx];
                    int a = (int)((px >> 24) & 0xFFu);
                    int r = (int)(px & 0xFFu);
                    int g = (int)((px >> 8) & 0xFFu);
                    int b = (int)((px >> 16) & 0xFFu);
                    if (a < 255) {
                        r = (r * a + bg_r * (255 - a)) / 255;
                        g = (g * a + bg_g * (255 - a)) / 255;
                        b = (b * a + bg_b * (255 - a)) / 255;
                    }
                    sr += r; sg += g; sb += b;
                    cnt++;
                }
            }
            if (cnt == 0) cnt = 1;
            drow[x] = RGBA(sr / cnt, sg / cnt, sb / cnt, 255);
        }
    }

    /* Step 2: 3-pass Separable Box Blur (radius r = 5, window = 11) */
    for (pass = 0; pass < 3; pass++) {
        /* Horizontal pass */
        for (y = 0; y < bh; y++) {
            uint32_t *row = dst->data + y * dst->tw;
            int sr = 0, sg = 0, sb = 0, k;
            for (x = 0; x < bw; x++) line[x] = row[x];
            for (k = -rad; k <= rad; k++) {
                int idx = k < 0 ? 0 : (k >= bw ? bw - 1 : k);
                uint32_t p = line[idx];
                sr += (int)(p & 0xFFu);
                sg += (int)((p >> 8) & 0xFFu);
                sb += (int)((p >> 16) & 0xFFu);
            }
            for (x = 0; x < bw; x++) {
                int out_i, in_i;
                uint32_t p_out, p_in;
                row[x] = RGBA(sr / ksz, sg / ksz, sb / ksz, 255);
                out_i = x - rad;
                if (out_i < 0) out_i = 0;
                in_i = x + rad + 1;
                if (in_i >= bw) in_i = bw - 1;
                p_out = line[out_i];
                p_in  = line[in_i];
                sr += (int)(p_in & 0xFFu)         - (int)(p_out & 0xFFu);
                sg += (int)((p_in >> 8) & 0xFFu)  - (int)((p_out >> 8) & 0xFFu);
                sb += (int)((p_in >> 16) & 0xFFu) - (int)((p_out >> 16) & 0xFFu);
            }
        }

        /* Vertical pass */
        for (x = 0; x < bw; x++) {
            int sr = 0, sg = 0, sb = 0, k;
            for (y = 0; y < bh; y++) line[y] = dst->data[y * dst->tw + x];
            for (k = -rad; k <= rad; k++) {
                int idx = k < 0 ? 0 : (k >= bh ? bh - 1 : k);
                uint32_t p = line[idx];
                sr += (int)(p & 0xFFu);
                sg += (int)((p >> 8) & 0xFFu);
                sb += (int)((p >> 16) & 0xFFu);
            }
            for (y = 0; y < bh; y++) {
                int out_i, in_i;
                uint32_t p_out, p_in;
                dst->data[y * dst->tw + x] = RGBA(sr / ksz, sg / ksz, sb / ksz, 255);
                out_i = y - rad;
                if (out_i < 0) out_i = 0;
                in_i = y + rad + 1;
                if (in_i >= bh) in_i = bh - 1;
                p_out = line[out_i];
                p_in  = line[in_i];
                sr += (int)(p_in & 0xFFu)         - (int)(p_out & 0xFFu);
                sg += (int)((p_in >> 8) & 0xFFu)  - (int)((p_out >> 8) & 0xFFu);
                sb += (int)((p_in >> 16) & 0xFFu) - (int)((p_out >> 16) & 0xFFu);
            }
        }
    }

    tex_upload(dst);
}

unsigned int image_extract_accent_color(const Texture *src, unsigned int bg_col,
                                        unsigned int fallback_accent)
{
    unsigned int bin_r[12] = {0}, bin_g[12] = {0}, bin_b[12] = {0}, bin_w[12] = {0};
    int gx, gy, best_bin = -1;
    unsigned int best_w = 0;
    int r, g, b, max_c, min_c, delta, luma, bg_luma;

    if (!src || !src->data || src->w <= 0 || src->h <= 0)
        return fallback_accent;

    for (gy = 0; gy < 16; gy++) {
        int sy = ((gy * 2 + 1) * src->h) / 32;
        const uint32_t *row = src->data + sy * src->tw;
        for (gx = 0; gx < 16; gx++) {
            int sx = ((gx * 2 + 1) * src->w) / 32;
            uint32_t px = row[sx];
            int a = (int)((px >> 24) & 0xFFu);
            int pr = (int)(px & 0xFFu);
            int pg = (int)((px >> 8) & 0xFFu);
            int pb = (int)((px >> 16) & 0xFFu);
            int mx, mn, dl, sat, hue60, bin;
            unsigned int w;

            if (a < 128) continue;
            mx = pr > pg ? (pr > pb ? pr : pb) : (pg > pb ? pg : pb);
            mn = pr < pg ? (pr < pb ? pr : pb) : (pg < pb ? pg : pb);
            dl = mx - mn;
            if (mx < 36 || mn > 228 || dl < 22) continue;

            sat = (dl * 255) / (mx > 0 ? mx : 1);
            if (sat < 35) continue;

            if (mx == pr)      hue60 = (60 * (pg - pb)) / dl;
            else if (mx == pg) hue60 = 120 + (60 * (pb - pr)) / dl;
            else               hue60 = 240 + (60 * (pr - pg)) / dl;
            if (hue60 < 0) hue60 += 360;
            bin = (hue60 / 30) % 12;

            w = (unsigned int)(sat + dl);
            bin_r[bin] += (unsigned int)pr * w;
            bin_g[bin] += (unsigned int)pg * w;
            bin_b[bin] += (unsigned int)pb * w;
            bin_w[bin] += w;
        }
    }

    for (gx = 0; gx < 12; gx++) {
        if (bin_w[gx] > best_w) {
            best_w   = bin_w[gx];
            best_bin = gx;
        }
    }

    if (best_bin < 0 || best_w == 0)
        return fallback_accent;

    r = (int)(bin_r[best_bin] / best_w);
    g = (int)(bin_g[best_bin] / best_w);
    b = (int)(bin_b[best_bin] / best_w);

    /* Boost saturation slightly so the extracted color pops as a UI accent */
    luma = (r * 77 + g * 150 + b * 29) >> 8;
    r = clamp_u8(luma + (((r - luma) * 320) >> 8));
    g = clamp_u8(luma + (((g - luma) * 320) >> 8));
    b = clamp_u8(luma + (((b - luma) * 320) >> 8));

    max_c = r > g ? (r > b ? r : b) : (g > b ? g : b);
    min_c = r < g ? (r < b ? r : b) : (g < b ? g : b);
    delta = max_c - min_c;
    (void)delta;

    /* Ensure strong luminance contrast against the active background TH.bg */
    bg_luma = (((int)(bg_col & 0xFFu) * 77) +
               ((int)((bg_col >> 8) & 0xFFu) * 150) +
               ((int)((bg_col >> 16) & 0xFFu) * 29)) >> 8;
    luma = (r * 77 + g * 150 + b * 29) >> 8;

    if (bg_luma < 128) {
        int min_luma = bg_luma + 85;
        if (min_luma < 135) min_luma = 135;
        if (min_luma > 215) min_luma = 215;
        if (luma < min_luma) {
            int boost = min_luma - luma;
            r = clamp_u8(r + boost);
            g = clamp_u8(g + boost);
            b = clamp_u8(b + boost);
        }
    } else {
        int max_luma = bg_luma - 85;
        if (max_luma > 130) max_luma = 130;
        if (max_luma < 45)  max_luma = 45;
        if (luma > max_luma) {
            int drop = luma - max_luma;
            r = clamp_u8(r - drop);
            g = clamp_u8(g - drop);
            b = clamp_u8(b - drop);
        }
    }

    return RGB(r, g, b);
}
