#ifndef WSZ_H
#define WSZ_H

#include <stddef.h>
#include <stdint.h>
#include "gfx.h"

/* Decoded raw RGBA (ABGR in little-endian uint32_t matching PSP GU_PSM_8888)
 * image surface in RAM for pixel-perfect Nearest-Neighbor sprite composition. */
typedef struct {
    int       w;
    int       h;
    uint32_t *px;
} WszSurface;

/* Winamp Classic viscolor.txt (24 entries) + pledit.txt + text.bmp color table */
typedef struct {
    uint32_t viscolor[24];
    uint32_t pl_normal;
    uint32_t pl_current;
    uint32_t pl_normal_bg;
    uint32_t pl_selected_bg;
    uint32_t mb_avg_color;
    uint32_t text_color;
} WszPalette;

/* Decodes a memory buffer containing a BMP (OS/2 Core, Windows V3/V4/V5,
 * top-down or bottom-up, 1/4/8-bit indexed, RLE4, RLE8, 16-bit 555/565,
 * 24-bit BGR, 32-bit BGRA/BGRX), PNG, or JPEG into a newly allocated
 * uint32_t RGBA pixel array. Caller frees returned pointer with free(). */
uint32_t *wsz_decode_image(const unsigned char *data, size_t len,
                           int *out_w, int *out_h);

typedef struct WszArchive WszArchive;

/* Opens a .wsz ZIP archive once and caches its Central Directory in memory.
 * Skips macOS junk entries (__MACOSX/ and ._*) automatically. */
WszArchive *wsz_archive_open(const char *wsz_path);
void        wsz_archive_close(WszArchive *arc);

/* Loads a single image sheet by stem (ignoring extension) with priority:
 * .bmp -> .png -> .jpg -> .jpeg. Returns 1 on success, 0 otherwise. */
int  wsz_archive_load_image(WszArchive *arc, const char *stem,
                            WszSurface *out_surf);

/* Loads viscolor.txt, pledit.txt, and text image from an open WszArchive. */
void wsz_archive_load_palette(WszArchive *arc, const WszSurface *main_bmp,
                              WszPalette *out_pal);

/* Legacy one-shot helpers (implemented via WszArchive) */
int  wsz_load_surface_from_zip(const char *wsz_path, const char *basename_target,
                               WszSurface *out_surf);

void wsz_free_surface(WszSurface *s);

void wsz_load_palette_from_zip(const char *wsz_path, const WszSurface *main_bmp,
                               WszPalette *out_pal);

/* Nearest-Neighbor sprite composition helpers for building 480x272 PSP
 * textures from Winamp Classic skin sheets. */
int  wsz_surface_create(WszSurface *s, int w, int h, uint32_t fill_color);
void wsz_blit_nn(WszSurface *dst, int dx, int dy, int dw, int dh,
                 const WszSurface *src, int sx, int sy, int sw, int sh);
void wsz_tile_nn(WszSurface *dst, int dx, int dy, int dw, int dh,
                 const WszSurface *src, int sx, int sy, int sw, int sh);
void wsz_fill_rect(WszSurface *dst, int dx, int dy, int dw, int dh,
                   uint32_t color);
void wsz_bevel_rect(WszSurface *dst, int dx, int dy, int dw, int dh,
                    uint32_t hi, uint32_t lo);
Texture *wsz_surface_to_texture(const WszSurface *s);

#endif
