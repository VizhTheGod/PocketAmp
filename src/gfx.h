#ifndef GFX_H
#define GFX_H

#include <stdint.h>

typedef struct {
    int w, h;
    int tw, th;
    uint32_t *data;
    int swizzled;
} Texture;

void  gfx_init(void);
void  gfx_shutdown(void);

void  gfx_begin_frame(void);
void  gfx_end_frame(void);
float gfx_dt(void);
unsigned int gfx_frame(void);

void gfx_quad(float x, float y, float w, float h, unsigned int color);
void gfx_quad_grad_v(float x, float y, float w, float h,
                     unsigned int top, unsigned int bot);
void gfx_rect_outline(float x, float y, float w, float h, float t,
                      unsigned int color);
void gfx_hline(float x, float y, float w, float thick, unsigned int color);

void gfx_clip(int x, int y, int w, int h);
void gfx_clip_reset(void);

void gfx_draw_background(float time);

#define WP_MAX_FILES 32

typedef enum {
    WP_MODE_DEFAULT = 0,
    WP_MODE_BLUR    = 1
} WallpaperMode;

typedef enum {
    BG_DIM_0     = 0,
    BG_DIM_25    = 1,
    BG_DIM_50    = 2,
    BG_DIM_75    = 3,
    BG_DIM_COUNT = 4
} BgDimLevel;

void        gfx_wallpaper_init(const char *eboot_argv0);
void        gfx_wallpaper_shutdown(void);
void        gfx_wallpaper_scan(void);
int         gfx_wallpaper_list_count(void);
int         gfx_wallpaper_list_current(void);
void        gfx_wallpaper_list_item(int idx, char *out_name, int namesz,
                                    char *out_tag, int tagsz);
void        gfx_wallpaper_list_select(int idx);
const char *gfx_wallpaper_display_name(void);
const char *gfx_wallpaper_config_str(void);
void        gfx_wallpaper_set_from_config(const char *val);

void        gfx_set_bg_dim(int level);
int         gfx_bg_dim(void);
void        gfx_cycle_bg_dim(int dir);
const char *gfx_bg_dim_name(void);
int         gfx_bg_dim_alpha(void);

Texture *tex_create(int w, int h);
void     tex_free(Texture *t);
void     tex_upload(Texture *t);

void gfx_blit(Texture *t, float x, float y, float w, float h,
              unsigned int tint);

void gfx_blit_nn(Texture *t, float x, float y, float w, float h,
                 unsigned int tint);

void gfx_blit_sub_nn(Texture *t, int sx, int sy, int sw, int sh,
                     float x, float y, float w, float h,
                     unsigned int tint);

void gfx_blit_rot(Texture *t, float cx, float cy, float dw, float dh,
                  float angle, unsigned int tint);

#endif
