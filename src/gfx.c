#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspthreadman.h>
#include <pspiofilemgr.h>

#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>

#include "gfx.h"
#include "theme.h"
#include "app.h"
#include "image.h"
#include "theme_json.h"

#define BUF_W      512
#define LIST_WORDS (256 * 1024)

static unsigned int __attribute__((aligned(16))) g_list[LIST_WORDS];
static int g_fbp0, g_fbp1, g_zbp;
static unsigned int g_frame_ctr = 0;
static float g_dt = 1.0f / 60.0f;
static int64_t g_last_us = 0;

typedef struct { unsigned int color; float x, y, z; } CVtx;
typedef struct { float u, v; unsigned int color; float x, y, z; } TVtx;

static inline void *vrel(int off) { return (void *)(intptr_t)off; }

static int next_pow2(int x)
{
    int p = 1;
    while (p < x) p <<= 1;
    return p;
}

void gfx_init(void)
{
    g_fbp0 = 0;
    g_fbp1 = BUF_W * SCR_H * 4;
    g_zbp  = g_fbp1 + BUF_W * SCR_H * 4;

    sceGuInit();
    sceGuStart(GU_DIRECT, g_list);

    sceGuDrawBuffer(GU_PSM_8888, vrel(g_fbp0), BUF_W);
    sceGuDispBuffer(SCR_W, SCR_H, vrel(g_fbp1), BUF_W);
    sceGuDepthBuffer(vrel(g_zbp), BUF_W);

    sceGuOffset(2048 - (SCR_W / 2), 2048 - (SCR_H / 2));
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuDepthRange(65535, 0);

    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);

    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);
    sceGuDisable(GU_CULL_FACE);
    sceGuShadeModel(GU_SMOOTH);

    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuDisable(GU_DITHER);

    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);

    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);

    g_last_us = sceKernelGetSystemTimeWide();
}

void gfx_shutdown(void)
{
    sceGuTerm();
}

void gfx_begin_frame(void)
{
    sceGuStart(GU_DIRECT, g_list);
    sceGuClearColor(0xff000000);
    sceGuClearDepth(0);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
}

void gfx_end_frame(void)
{
    int64_t now;

    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();

    g_frame_ctr++;
    now = sceKernelGetSystemTimeWide();
    if (g_last_us) {
        g_dt = (float)(now - g_last_us) / 1000000.0f;
        if (g_dt > 0.1f) g_dt = 0.1f;
        if (g_dt < 0.0f) g_dt = 1.0f / 60.0f;
    }
    g_last_us = now;
}

float gfx_dt(void)           { return g_dt; }
unsigned int gfx_frame(void) { return g_frame_ctr; }

static void cquad(float x, float y, float w, float h,
                  unsigned int cTL, unsigned int cTR,
                  unsigned int cBL, unsigned int cBR)
{
    CVtx *v = (CVtx *)sceGuGetMemory(4 * sizeof(CVtx));
    v[0].color = cTL; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].color = cBL; v[1].x = x;     v[1].y = y + h; v[1].z = 0;
    v[2].color = cTR; v[2].x = x + w; v[2].y = y;     v[2].z = 0;
    v[3].color = cBR; v[3].x = x + w; v[3].y = y + h; v[3].z = 0;

    sceGuDisable(GU_TEXTURE_2D);
    sceGuDrawArray(GU_TRIANGLE_STRIP,
                   GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                   4, 0, v);
}

void gfx_quad(float x, float y, float w, float h, unsigned int c)
{
    cquad(x, y, w, h, c, c, c, c);
}

void gfx_quad_grad_v(float x, float y, float w, float h,
                     unsigned int top, unsigned int bot)
{
    cquad(x, y, w, h, top, top, bot, bot);
}

void gfx_hline(float x, float y, float w, float thick, unsigned int c)
{
    cquad(x, y, w, thick, c, c, c, c);
}

void gfx_rect_outline(float x, float y, float w, float h, float t,
                      unsigned int c)
{
    gfx_quad(x, y, w, t, c);
    gfx_quad(x, y + h - t, w, t, c);
    gfx_quad(x, y, t, h, c);
    gfx_quad(x + w - t, y, t, h, c);
}

void gfx_clip(int x, int y, int w, int h)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w > SCR_W) ? SCR_W : (x + w);
    int y1 = (y + h > SCR_H) ? SCR_H : (y + h);
    if (x1 <= x0 || y1 <= y0) {
        sceGuScissor(0, 0, 0, 0);
        return;
    }
    sceGuScissor(x0, y0, x1 - x0, y1 - y0);
}

void gfx_clip_reset(void)
{
    sceGuScissor(0, 0, SCR_W, SCR_H);
}

static char         g_wp_root[256] = "ms0:/PSP/GAME/PocketAmp/wallpapers";
static char         g_wp_files[WP_MAX_FILES][64];
static char         g_wp_names[WP_MAX_FILES][64];
static char         g_wp_tags[WP_MAX_FILES][8];
static int          g_wp_file_count = 0;

static int          g_wp_mode = WP_MODE_DEFAULT;
static char         g_wp_active_file[64] = "";
static Texture     *g_wp_tex = NULL;

static Texture     *g_blur_tex = NULL;
static Texture     *last_src_tex = NULL;
static unsigned int last_src_sig = 0;

static int          g_bg_dim = BG_DIM_0;

static const char *const BG_DIM_NAMES[BG_DIM_COUNT] = {
    "0%", "25%", "50%", "75%"
};
static const int BG_DIM_ALPHAS[BG_DIM_COUNT] = {
    0, 64, 128, 192
};

static int is_wp_image_file(const char *name, char *out_tag, int tagsz)
{
    const char *dot;
    if (out_tag && tagsz > 0) out_tag[0] = '\0';
    if (!name || !name[0]) return 0;
    dot = strrchr(name, '.');
    if (!dot) return 0;
    if (strcasecmp(dot, ".png") == 0) {
        if (out_tag && tagsz > 0) snprintf(out_tag, (size_t)tagsz, "PNG");
        return 1;
    }
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) {
        if (out_tag && tagsz > 0) snprintf(out_tag, (size_t)tagsz, "JPG");
        return 1;
    }
    if (strcasecmp(dot, ".bmp") == 0) {
        if (out_tag && tagsz > 0) snprintf(out_tag, (size_t)tagsz, "BMP");
        return 1;
    }
    return 0;
}

static void format_wp_display_name(const char *filename, char *out, int outsz)
{
    int i = 0, max_len;
    const char *dot;
    if (!out || outsz <= 0) return;
    out[0] = '\0';
    if (!filename) return;
    dot = strrchr(filename, '.');
    max_len = dot ? (int)(dot - filename) : (int)strlen(filename);
    if (max_len >= outsz) max_len = outsz - 1;
    for (i = 0; i < max_len; i++) {
        char c = filename[i];
        if (c == '_' || c == '-') c = ' ';
        out[i] = (char)toupper((unsigned char)c);
    }
    out[i] = '\0';
}

void gfx_wallpaper_init(const char *eboot_argv0)
{
    const char *slash;
    int dirlen;

    if (eboot_argv0 && eboot_argv0[0]) {
        slash = strrchr(eboot_argv0, '/');
        if (slash) {
            dirlen = (int)(slash - eboot_argv0);
            if (dirlen > 0 && dirlen < (int)sizeof(g_wp_root) - 16) {
                memcpy(g_wp_root, eboot_argv0, (size_t)dirlen);
                strcpy(g_wp_root + dirlen, "/wallpapers");
            }
        }
    }

    if (g_wp_tex)   { tex_free(g_wp_tex);   g_wp_tex   = NULL; }
    if (g_blur_tex) { tex_free(g_blur_tex); g_blur_tex = NULL; }
    last_src_tex = NULL;
    last_src_sig = 0;
    g_wp_mode = WP_MODE_DEFAULT;
    g_wp_active_file[0] = '\0';
    g_bg_dim = BG_DIM_0;
    gfx_wallpaper_scan();
}

void gfx_wallpaper_shutdown(void)
{
    if (g_wp_tex)   { tex_free(g_wp_tex);   g_wp_tex   = NULL; }
    if (g_blur_tex) { tex_free(g_blur_tex); g_blur_tex = NULL; }
    last_src_tex = NULL;
    last_src_sig = 0;
}

void gfx_wallpaper_scan(void)
{
    SceUID dfd;
    SceIoDirent ent;
    int i, j;

    g_wp_file_count = 0;
    dfd = sceIoDopen(g_wp_root);
    if (dfd < 0) {
        dfd = sceIoDopen("ms0:/PSP/GAME/2TUFFwav/wallpapers");
        if (dfd >= 0) {
            strcpy(g_wp_root, "ms0:/PSP/GAME/2TUFFwav/wallpapers");
        } else {
            dfd = sceIoDopen("wallpapers");
            if (dfd >= 0)
                strcpy(g_wp_root, "wallpapers");
            else
                return;
        }
    }

    memset(&ent, 0, sizeof(ent));
    while (sceIoDread(dfd, &ent) > 0) {
        if (ent.d_name[0] != '.' && !FIO_S_ISDIR(ent.d_stat.st_mode)) {
            char tag[8];
            if (is_wp_image_file(ent.d_name, tag, sizeof(tag)) &&
                g_wp_file_count < WP_MAX_FILES) {
                snprintf(g_wp_files[g_wp_file_count],
                         sizeof(g_wp_files[0]), "%s", ent.d_name);
                format_wp_display_name(ent.d_name,
                                       g_wp_names[g_wp_file_count],
                                       (int)sizeof(g_wp_names[0]));
                snprintf(g_wp_tags[g_wp_file_count],
                         sizeof(g_wp_tags[0]), "%s", tag);
                g_wp_file_count++;
            }
        }
        memset(&ent, 0, sizeof(ent));
    }
    sceIoDclose(dfd);

    /* Sort alphabetically for deterministic ordering */
    for (i = 0; i < g_wp_file_count - 1; i++) {
        for (j = i + 1; j < g_wp_file_count; j++) {
            if (strcasecmp(g_wp_files[i], g_wp_files[j]) > 0) {
                char tmp[64], ttag[8];
                memcpy(tmp, g_wp_files[i], sizeof(tmp));
                memcpy(g_wp_files[i], g_wp_files[j], sizeof(tmp));
                memcpy(g_wp_files[j], tmp, sizeof(tmp));

                memcpy(tmp, g_wp_names[i], sizeof(tmp));
                memcpy(g_wp_names[i], g_wp_names[j], sizeof(tmp));
                memcpy(g_wp_names[j], tmp, sizeof(tmp));

                memcpy(ttag, g_wp_tags[i], sizeof(ttag));
                memcpy(g_wp_tags[i], g_wp_tags[j], sizeof(ttag));
                memcpy(g_wp_tags[j], ttag, sizeof(ttag));
            }
        }
    }

    if (g_wp_mode >= 2 && g_wp_active_file[0]) {
        int found = -1;
        for (i = 0; i < g_wp_file_count; i++) {
            if (strcasecmp(g_wp_files[i], g_wp_active_file) == 0) {
                found = i;
                break;
            }
        }
        if (found >= 0)
            g_wp_mode = 2 + found;
    }
}

int gfx_wallpaper_list_count(void)
{
    return 2 + g_wp_file_count;
}

int gfx_wallpaper_list_current(void)
{
    if (g_wp_mode == WP_MODE_DEFAULT) return 0;
    if (g_wp_mode == WP_MODE_BLUR)    return 1;
    if (g_wp_mode >= 2 && g_wp_mode < 2 + g_wp_file_count)
        return g_wp_mode;
    return 0;
}

void gfx_wallpaper_list_item(int idx, char *out_name, int namesz,
                             char *out_tag, int tagsz)
{
    if (out_name && namesz > 0) out_name[0] = '\0';
    if (out_tag  && tagsz  > 0) out_tag[0]  = '\0';

    if (idx == 0) {
        if (out_name && namesz > 0)
            snprintf(out_name, (size_t)namesz, "THEME DEFAULT");
    } else if (idx == 1) {
        if (out_name && namesz > 0)
            snprintf(out_name, (size_t)namesz, "ALBUM ART BLUR");
        if (out_tag && tagsz > 0)
            snprintf(out_tag, (size_t)tagsz, "BLUR");
    } else if (idx >= 2 && idx < 2 + g_wp_file_count) {
        int f = idx - 2;
        if (out_name && namesz > 0)
            snprintf(out_name, (size_t)namesz, "%s", g_wp_names[f]);
        if (out_tag && tagsz > 0)
            snprintf(out_tag, (size_t)tagsz, "%s", g_wp_tags[f]);
    }
}

void gfx_wallpaper_list_select(int idx)
{
    int was_default = (g_wp_mode == WP_MODE_DEFAULT);

    /* Strictly at most 1 custom wallpaper texture in RAM */
    if (g_wp_tex) {
        tex_free(g_wp_tex);
        g_wp_tex = NULL;
    }

    if (idx <= 0) {
        g_wp_mode = WP_MODE_DEFAULT;
        g_wp_active_file[0] = '\0';
        return;
    }

    if (idx == 1) {
        g_wp_mode = WP_MODE_BLUR;
        g_wp_active_file[0] = '\0';
        if (was_default && g_bg_dim == BG_DIM_0)
            g_bg_dim = BG_DIM_50;
        last_src_tex = NULL;
        last_src_sig = 0;
        if (!g_blur_tex)
            g_blur_tex = tex_create(128, 64);
        return;
    }

    if (idx >= 2 && idx < 2 + g_wp_file_count) {
        int f = idx - 2;
        char full_path[512];
        snprintf(full_path, sizeof(full_path), "%s/%s", g_wp_root, g_wp_files[f]);
        g_wp_tex = image_load_rgba_file(full_path);
        if (g_wp_tex) {
            g_wp_mode = 2 + f;
            snprintf(g_wp_active_file, sizeof(g_wp_active_file), "%s", g_wp_files[f]);
            if (was_default && g_bg_dim == BG_DIM_0)
                g_bg_dim = BG_DIM_50;
        } else {
            g_wp_mode = WP_MODE_DEFAULT;
            g_wp_active_file[0] = '\0';
            theme_json_set_toast("WALLPAPER LOAD ERR -> DEFAULT", 1);
        }
    }
}

const char *gfx_wallpaper_display_name(void)
{
    if (g_wp_mode == WP_MODE_BLUR)
        return "ALBUM BLUR";
    if (g_wp_mode >= 2 && g_wp_mode < 2 + g_wp_file_count)
        return g_wp_names[g_wp_mode - 2];
    return "DEFAULT";
}

const char *gfx_wallpaper_config_str(void)
{
    if (g_wp_mode == WP_MODE_BLUR)
        return "Blur";
    if (g_wp_mode >= 2 && g_wp_active_file[0])
        return g_wp_active_file;
    return "Default";
}

void gfx_wallpaper_set_from_config(const char *val)
{
    int i;
    if (!val || !val[0] ||
        strcasecmp(val, "Default") == 0 ||
        strcasecmp(val, "0") == 0) {
        gfx_wallpaper_list_select(0);
        return;
    }
    if (strcasecmp(val, "Blur") == 0 ||
        strcasecmp(val, "ALBUM ART BLUR") == 0 ||
        strcasecmp(val, "1") == 0) {
        gfx_wallpaper_list_select(1);
        return;
    }
    gfx_wallpaper_scan();
    for (i = 0; i < g_wp_file_count; i++) {
        if (strcasecmp(g_wp_files[i], val) == 0 ||
            strcasecmp(g_wp_names[i], val) == 0) {
            gfx_wallpaper_list_select(2 + i);
            return;
        }
    }
    gfx_wallpaper_list_select(0);
}

void gfx_set_bg_dim(int level)
{
    if (level >= 0 && level < BG_DIM_COUNT)
        g_bg_dim = level;
}

int gfx_bg_dim(void)
{
    return g_bg_dim;
}

void gfx_cycle_bg_dim(int dir)
{
    int next;
    if (dir == 0) dir = 1;
    next = (g_bg_dim + dir) % BG_DIM_COUNT;
    if (next < 0) next += BG_DIM_COUNT;
    g_bg_dim = next;
}

const char *gfx_bg_dim_name(void)
{
    if (g_bg_dim >= 0 && g_bg_dim < BG_DIM_COUNT)
        return BG_DIM_NAMES[g_bg_dim];
    return "50%";
}

int gfx_bg_dim_alpha(void)
{
    if (g_bg_dim >= 0 && g_bg_dim < BG_DIM_COUNT)
        return BG_DIM_ALPHAS[g_bg_dim];
    return 128;
}

static Texture *ensure_album_blur_tex(int scr)
{
    Texture *src_tex = app_active_cover_for_screen(scr);
    unsigned int sig;

    if (!src_tex) return NULL;
    if (!g_blur_tex) {
        g_blur_tex = tex_create(128, 64);
        if (!g_blur_tex) return NULL;
    }

    sig = image_texture_sig(src_tex);
    if (src_tex != last_src_tex || sig != last_src_sig) {
        image_blur_from_cover(g_blur_tex, src_tex, TH.bg);
        last_src_tex = src_tex;
        last_src_sig = sig;
    }
    return g_blur_tex;
}

void gfx_draw_background(float time)
{
    int i;
    int scr = (int)g_app.screen;
    int dim_alpha = gfx_bg_dim_alpha();
    int is_lib_or_rec = (scr == SCREEN_LIBRARY || scr == SCREEN_RECORD);
    int is_builtin_np = (scr == SCREEN_NOWPLAYING && !theme_json_has_nowplaying());
    (void)time;

    /* 1. Custom Wallpaper (C1) or Album Art Blur (C2) */
    if (is_lib_or_rec || is_builtin_np) {
        if (g_wp_mode >= 2 && g_wp_tex) {
            gfx_blit(g_wp_tex, 0, 0, SCR_W, SCR_H, 0xFFFFFFFFu);
            if (dim_alpha > 0)
                gfx_quad(0, 0, SCR_W, SCR_H, RGBA(0, 0, 0, dim_alpha));
            return;
        }
        if (g_wp_mode == WP_MODE_BLUR) {
            Texture *btex = ensure_album_blur_tex(scr);
            if (btex) {
                gfx_blit(btex, 0, 0, SCR_W, SCR_H, 0xFFFFFFFFu);
                if (dim_alpha > 0)
                    gfx_quad(0, 0, SCR_W, SCR_H, RGBA(0, 0, 0, dim_alpha));
                return;
            }
        }
    }

    /* 2. Custom JSON / .wsz theme background */
    if (theme_json_draw_background(scr)) {
        if (is_lib_or_rec && theme_json_screen_has_bg_tex(scr) && dim_alpha > 0)
            gfx_quad(0, 0, SCR_W, SCR_H, RGBA(0, 0, 0, dim_alpha));
        return;
    }

    /* 3. Built-in theme solid background + grid */
    gfx_quad(0, 0, SCR_W, SCR_H, TH.bg);

    for (i = GRID; i < SCR_W; i += GRID)
        gfx_quad((float)i, 0, 1, SCR_H, TH.grid);
    for (i = GRID; i < SCR_H; i += GRID)
        gfx_quad(0, (float)i, SCR_W, 1, TH.grid);
}

Texture *tex_create(int w, int h)
{
    Texture *t = (Texture *)malloc(sizeof(Texture));
    if (!t) return NULL;
    t->w = w;
    t->h = h;
    t->tw = next_pow2(w);
    t->th = next_pow2(h);
    t->swizzled = 0;
    t->data = (uint32_t *)memalign(16, (size_t)t->tw * t->th * 4);
    if (!t->data) { free(t); return NULL; }
    memset(t->data, 0, (size_t)t->tw * t->th * 4);
    return t;
}

void tex_free(Texture *t)
{
    if (!t) return;
    if (t == last_src_tex) {
        last_src_tex = NULL;
        last_src_sig = 0;
    }
    free(t->data);
    free(t);
}

void tex_upload(Texture *t)
{
    if (t) sceKernelDcacheWritebackRange(t->data, (size_t)t->tw * t->th * 4);
}

static void tex_bind(Texture *t, int nearest)
{
    int flt = nearest ? GU_NEAREST : GU_LINEAR;
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, t->swizzled);
    sceGuTexImage(0, t->tw, t->th, t->tw, t->data);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(flt, flt);
}

static void blit_xy(Texture *t, float x, float y, float w, float h,
                    unsigned int tint, int nearest)
{
    TVtx *v;
    if (!t) return;
    tex_bind(t, nearest);
    v = (TVtx *)sceGuGetMemory(4 * sizeof(TVtx));
    v[0].u = 0;       v[0].v = 0;       v[0].color = tint; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].u = 0;       v[1].v = t->h;    v[1].color = tint; v[1].x = x;     v[1].y = y + h; v[1].z = 0;
    v[2].u = t->w;    v[2].v = 0;       v[2].color = tint; v[2].x = x + w; v[2].y = y;     v[2].z = 0;
    v[3].u = t->w;    v[3].v = t->h;    v[3].color = tint; v[3].x = x + w; v[3].y = y + h; v[3].z = 0;
    sceGuDrawArray(GU_TRIANGLE_STRIP,
                   GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                   4, 0, v);
    sceGuDisable(GU_TEXTURE_2D);
}

void gfx_blit(Texture *t, float x, float y, float w, float h, unsigned int tint)
{
    blit_xy(t, x, y, w, h, tint, 0);
}

void gfx_blit_nn(Texture *t, float x, float y, float w, float h, unsigned int tint)
{
    blit_xy(t, x, y, w, h, tint, 1);
}

void gfx_blit_sub_nn(Texture *t, int sx, int sy, int sw, int sh,
                     float x, float y, float w, float h, unsigned int tint)
{
    TVtx *v;
    if (!t) return;
    tex_bind(t, 1);
    v = (TVtx *)sceGuGetMemory(4 * sizeof(TVtx));
    v[0].u = (float)sx;        v[0].v = (float)sy;        v[0].color = tint; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].u = (float)sx;        v[1].v = (float)(sy + sh); v[1].color = tint; v[1].x = x;     v[1].y = y + h; v[1].z = 0;
    v[2].u = (float)(sx + sw); v[2].v = (float)sy;        v[2].color = tint; v[2].x = x + w; v[2].y = y;     v[2].z = 0;
    v[3].u = (float)(sx + sw); v[3].v = (float)(sy + sh); v[3].color = tint; v[3].x = x + w; v[3].y = y + h; v[3].z = 0;
    sceGuDrawArray(GU_TRIANGLE_STRIP,
                   GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                   4, 0, v);
    sceGuDisable(GU_TEXTURE_2D);
}

void gfx_blit_rot(Texture *t, float cx, float cy, float dw, float dh,
                  float angle, unsigned int tint)
{
    float c, s, hw, hh, uw, vh;
    TVtx *v;
    if (!t) return;

    c = cosf(angle);
    s = sinf(angle);
    hw = dw * 0.5f;
    hh = dh * 0.5f;
    uw = (float)t->w;
    vh = (float)t->h;

    tex_bind(t, 0);
    v = (TVtx *)sceGuGetMemory(4 * sizeof(TVtx));

    v[0].u = 0;  v[0].v = 0;  v[0].color = tint; v[0].x = cx + (-hw) * c - (-hh) * s; v[0].y = cy + (-hw) * s + (-hh) * c; v[0].z = 0;
    v[1].u = 0;  v[1].v = vh; v[1].color = tint; v[1].x = cx + (-hw) * c - ( hh) * s; v[1].y = cy + (-hw) * s + ( hh) * c; v[1].z = 0;
    v[2].u = uw; v[2].v = 0;  v[2].color = tint; v[2].x = cx + ( hw) * c - (-hh) * s; v[2].y = cy + ( hw) * s + (-hh) * c; v[2].z = 0;
    v[3].u = uw; v[3].v = vh; v[3].color = tint; v[3].x = cx + ( hw) * c - ( hh) * s; v[3].y = cy + ( hw) * s + ( hh) * c; v[3].z = 0;
    sceGuDrawArray(GU_TRIANGLE_STRIP,
                   GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                   4, 0, v);
    sceGuDisable(GU_TEXTURE_2D);
}
