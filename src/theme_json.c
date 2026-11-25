#include <pspiofilemgr.h>
#include <pspctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>

#include "theme_json.h"
#include "cJSON.h"
#include "app.h"
#include "audio.h"
#include "image.h"
#include "text.h"
#include "widgets.h"
#include "viz.h"
#include "favorites.h"
#include "lyrics.h"

/* -------------------------------------------------------------------------
 * Element & Screen Data Structures (zero disk I/O during rendering)
 * ------------------------------------------------------------------------- */

typedef enum {
    ELEM_NONE = 0,
    ELEM_IMAGE,
    ELEM_RECT,
    ELEM_ALBUM_ART,
    ELEM_TEXT,
    ELEM_PROGRESS_BAR,
    ELEM_VISUALIZER,
    ELEM_STATE_ICON,
    ELEM_LYRICS,
    ELEM_PAGE_DOTS
} ElemType;

typedef enum {
    EVIEW_ALL = 0,
    EVIEW_COVER = 1,
    EVIEW_LYRICS = 2,
    EVIEW_VIZ = 3
} ElemView;

typedef enum {
    ALIGN_LEFT = 0,
    ALIGN_CENTER = 1,
    ALIGN_RIGHT = 2
} TextAlign;

typedef enum {
    PBAR_SOLID = 0,
    PBAR_SEGMENTED = 1,
    PBAR_ASCII = 2
} PBarStyle;

typedef enum {
    TVIZ_BARS = 0,
    TVIZ_FIELD = 1,
    TVIZ_BLOBS = 2,
    TVIZ_ASCII = 3,
    TVIZ_WAVE = 4,
    TVIZ_SEGMENTED = 5
} TVizStyle;

typedef enum {
    BIND_PLAYBACK = 0,
    BIND_SHUFFLE = 1,
    BIND_FAVORITE = 2
} IconBind;

#define MAX_VIZ_BARS 64

typedef struct {
    ElemType     type;
    ElemView     view;
    int          x, y, w, h;
    int          radius;
    int          shadow;
    int          gloss;

    /* image */
    Texture     *tex;
    int          alpha;
    float        spin_rpm;
    int          spin_when_playing;
    float        spin_angle;

    /* rect */
    unsigned int color;
    unsigned int border_color;
    int          border_width;
    int          has_border;

    /* album_art */
    int          dither;
    Texture     *fallback_tex;

    /* text */
    char         content[128];
    Font         font;
    int          face_override; /* -1: inherit, FACE_PLEX/FACE_PIXEL/FACE_SANS */
    int          show_on_select;
    int          max_w;
    int          has_max_w;
    float        scale;
    TextAlign    align;
    int          scroll;
    float        scroll_t;
    char         last_rendered[160];

    /* progress_bar */
    unsigned int bg_color;
    unsigned int fill_color;
    PBarStyle    pbar_style;
    int          rounded;
    int          track_only;
    Texture     *thumb_tex;
    int          thumb_w;
    int          thumb_h;
    int          thumb_radius;
    unsigned int thumb_color;
    int          halo_radius;
    unsigned int halo_color;

    /* visualizer */
    int          bars;
    int          gap;
    unsigned int peak_color;
    int          has_peak;
    TVizStyle    viz_style;
    float        bar_val[MAX_VIZ_BARS];
    float        peak_val[MAX_VIZ_BARS];
    float        peak_hold[MAX_VIZ_BARS];

    /* state_icon */
    IconBind     bind;
    Texture     *tex_playing;
    Texture     *tex_paused;
    Texture     *tex_stopped;

    /* lyrics & page_dots */
    unsigned int active_color;
    char         empty_text[64];
    int          dot_count;
} ThemeElement;

typedef struct {
    int          present;
    unsigned int bg_color;
    Texture     *bg_tex;
    int          dither_covers;
    Theme        mapped_theme;
    char         theme_name[64];
    int          has_header_bg;
    unsigned int header_bg;
    int          has_header_text;
    unsigned int header_text;
} ThemeScreenCfg;

typedef struct {
    char           folder[64];
    char           name[64];
    char           author[64];
    char           version[24];

    ThemeScreenCfg np_cfg;
    ThemeElement   np_elems[THEME_MAX_ELEMENTS];
    int            np_elem_count;
    int            np_album_dither;
    int            np_album_radius;

    ThemeScreenCfg lib_cfg;
    ThemeScreenCfg rec_cfg;
} CustomThemeData;

typedef struct {
    char     rel_path[128];
    Texture *tex;
} TexCacheSlot;

static char            g_themes_root[256] = "ms0:/PSP/GAME/2TUFFwav/themes";
static char            g_folders[THEME_MAX_FOLDERS][64];
static int             g_folder_count = 0;

static TexCacheSlot    g_tex_pool[THEME_MAX_TEXTURES];
static int             g_tex_count = 0;
static cJSON          *g_cjson_root = NULL;

static CustomThemeData g_custom;
static int             g_json_active = 0;
static int             g_cur_screen = 0;
static Texture        *g_rounded_play_tex = NULL;
static int             g_rounded_play_rad = 0;

/* Toast state for hot-reload and fallback error messages */
static char            g_toast_msg[96] = "";
static float           g_toast_timer = 0.0f;
static int             g_toast_is_err = 0;

/* -------------------------------------------------------------------------
 * Helpers: Hex Color Parser (#RRGGBB, #AARRGGBB, #RGB, #ARGB)
 * ------------------------------------------------------------------------- */

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int parse_hex_color(const char *s, unsigned int *out)
{
    int len, i;
    unsigned int v = 0;

    if (!s || !out) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (strcasecmp(s, "none") == 0 || strcasecmp(s, "transparent") == 0) {
        *out = RGBA(0, 0, 0, 0);
        return 1;
    }
    if (*s == '#') s++;
    else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;

    len = 0;
    while (hex_nibble(s[len]) >= 0) len++;

    if (len != 3 && len != 4 && len != 6 && len != 8)
        return 0;

    for (i = 0; i < len; i++)
        v = (v << 4) | (unsigned int)hex_nibble(s[i]);

    if (len == 3) {
        unsigned int r = ((v >> 8) & 0xFu) * 17u;
        unsigned int g = ((v >> 4) & 0xFu) * 17u;
        unsigned int b = (v & 0xFu) * 17u;
        *out = RGBA(r, g, b, 255);
        return 1;
    }
    if (len == 4) {
        unsigned int a = ((v >> 12) & 0xFu) * 17u;
        unsigned int r = ((v >> 8) & 0xFu) * 17u;
        unsigned int g = ((v >> 4) & 0xFu) * 17u;
        unsigned int b = (v & 0xFu) * 17u;
        *out = RGBA(r, g, b, a);
        return 1;
    }
    if (len == 6) {
        unsigned int r = (v >> 16) & 0xFFu;
        unsigned int g = (v >> 8) & 0xFFu;
        unsigned int b = v & 0xFFu;
        *out = RGBA(r, g, b, 255);
        return 1;
    }
    /* len == 8: #AARRGGBB */
    {
        unsigned int a = (v >> 24) & 0xFFu;
        unsigned int r = (v >> 16) & 0xFFu;
        unsigned int g = (v >> 8) & 0xFFu;
        unsigned int b = v & 0xFFu;
        *out = RGBA(r, g, b, a);
        return 1;
    }
}

static unsigned int json_color(const cJSON *obj, const char *key,
                               unsigned int def_val, int *found)
{
    const cJSON *it = cJSON_GetObjectItem(obj, key);
    unsigned int col = def_val;
    if (found) *found = 0;
    if (cJSON_IsString(it) && it->valuestring) {
        if (parse_hex_color(it->valuestring, &col)) {
            if (found) *found = 1;
            return col;
        }
    }
    return def_val;
}

static int json_int(const cJSON *obj, const char *key, int def_val, int *found)
{
    const cJSON *it = cJSON_GetObjectItem(obj, key);
    if (found) *found = 0;
    if (cJSON_IsNumber(it)) {
        if (found) *found = 1;
        return it->valueint;
    }
    return def_val;
}

static float json_float(const cJSON *obj, const char *key, float def_val)
{
    const cJSON *it = cJSON_GetObjectItem(obj, key);
    if (cJSON_IsNumber(it))
        return (float)it->valuedouble;
    return def_val;
}

static int json_bool(const cJSON *obj, const char *key, int def_val, int *found)
{
    const cJSON *it = cJSON_GetObjectItem(obj, key);
    if (found) *found = 0;
    if (cJSON_IsBool(it)) {
        if (found) *found = 1;
        return cJSON_IsTrue(it) ? 1 : 0;
    }
    if (cJSON_IsNumber(it)) {
        if (found) *found = 1;
        return it->valueint != 0;
    }
    return def_val;
}

static void json_str(const cJSON *obj, const char *key,
                     char *dst, int dstsz, const char *def_val)
{
    const cJSON *it = cJSON_GetObjectItem(obj, key);
    const char *src = (cJSON_IsString(it) && it->valuestring) ? it->valuestring : def_val;
    if (!dst || dstsz <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, (size_t)(dstsz - 1));
    dst[dstsz - 1] = '\0';
}

/* -------------------------------------------------------------------------
 * Toast Notification System
 * ------------------------------------------------------------------------- */

void theme_json_set_toast(const char *msg, int is_error)
{
    if (!msg || !msg[0]) {
        g_toast_msg[0] = '\0';
        g_toast_timer  = 0.0f;
        return;
    }
    strncpy(g_toast_msg, msg, sizeof(g_toast_msg) - 1);
    g_toast_msg[sizeof(g_toast_msg) - 1] = '\0';
    g_toast_is_err = is_error;
    g_toast_timer  = is_error ? 3.5f : 2.2f;
}

void theme_json_draw_toast(float dt)
{
    float a = 1.0f;
    int tw, bw, bh, bx, by;
    unsigned int bg, fg, border;

    if (g_toast_timer <= 0.0f || !g_toast_msg[0]) return;
    g_toast_timer -= dt;
    if (g_toast_timer <= 0.0f) {
        g_toast_timer = 0.0f;
        return;
    }
    if (g_toast_timer < 0.4f)
        a = g_toast_timer / 0.4f;

    tw = text_w(F_SM, g_toast_msg);
    bw = tw + 20;
    if (bw > SCR_W - 16) bw = SCR_W - 16;
    bh = font_ch(F_SM) + 8;
    bx = (SCR_W - bw) / 2;
    by = SCR_H - FOOTER_H - bh - 4;

    bg     = g_toast_is_err ? RGBA(48, 12, 16, (int)(235 * a))
                            : RGBA(16, 24, 36, (int)(230 * a));
    border = g_toast_is_err ? RGBA(255, 70, 70, (int)(255 * a))
                            : RGBA(0, 229, 255, (int)(255 * a));
    fg     = RGBA(255, 255, 255, (int)(255 * a));

    gfx_quad((float)bx, (float)by, (float)bw, (float)bh, bg);
    gfx_rect_outline((float)bx, (float)by, (float)bw, (float)bh, 1.0f, border);
    text_put_clip(F_SM, bx + 10, by + 4, fg, g_toast_msg, bw - 20);
}

/* -------------------------------------------------------------------------
 * Strict 24-Texture Pool & Memory Management
 * ------------------------------------------------------------------------- */

static void free_all_theme_resources(void)
{
    int i;
    for (i = 0; i < THEME_MAX_TEXTURES; i++) {
        if (g_tex_pool[i].tex) {
            tex_free(g_tex_pool[i].tex);
            g_tex_pool[i].tex = NULL;
        }
        g_tex_pool[i].rel_path[0] = '\0';
    }
    g_tex_count = 0;

    if (g_cjson_root) {
        cJSON_Delete(g_cjson_root);
        g_cjson_root = NULL;
    }

    memset(&g_custom, 0, sizeof(g_custom));
    g_rounded_play_tex = NULL;
    g_rounded_play_rad = 0;
}

static Texture *preload_theme_texture(const char *folder, const char *rel_path)
{
    char clean_rel[128];
    char full_path[512];
    const char *p;
    int i;
    Texture *t;

    if (!folder || !folder[0] || !rel_path || !rel_path[0])
        return NULL;

    p = rel_path;
    while (*p == ' ' || *p == '\t') p++;
    if (p[0] == '.' && p[1] == '/') p += 2;
    while (*p == '/') p++;
    if (!*p || strstr(p, "..") != NULL)
        return NULL;

    strncpy(clean_rel, p, sizeof(clean_rel) - 1);
    clean_rel[sizeof(clean_rel) - 1] = '\0';

    /* Deduplicate: return existing texture if already loaded in this theme */
    for (i = 0; i < g_tex_count; i++) {
        if (strcasecmp(g_tex_pool[i].rel_path, clean_rel) == 0)
            return g_tex_pool[i].tex;
    }

    /* Enforce strict 24-texture RAM safety limit */
    if (g_tex_count >= THEME_MAX_TEXTURES)
        return NULL;

    snprintf(full_path, sizeof(full_path), "%s/%s/%s",
             g_themes_root, folder, clean_rel);

    t = image_load_rgba_file(full_path);
    if (!t) return NULL;

    snprintf(g_tex_pool[g_tex_count].rel_path,
             sizeof(g_tex_pool[g_tex_count].rel_path), "%s", clean_rel);
    g_tex_pool[g_tex_count].tex = t;
    g_tex_count++;
    return t;
}

/* -------------------------------------------------------------------------
 * Theme Directory Discovery
 * ------------------------------------------------------------------------- */

static int file_exists_io(const char *path)
{
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        sceIoClose(fd);
        return 1;
    }
    return 0;
}

void theme_json_init(const char *eboot_argv0)
{
    const char *slash;
    int dirlen;

    if (eboot_argv0 && eboot_argv0[0]) {
        slash = strrchr(eboot_argv0, '/');
        if (slash) {
            dirlen = (int)(slash - eboot_argv0);
            if (dirlen > 0 && dirlen < (int)sizeof(g_themes_root) - 16) {
                memcpy(g_themes_root, eboot_argv0, (size_t)dirlen);
                strcpy(g_themes_root + dirlen, "/themes");
            }
        }
    }

    free_all_theme_resources();
    g_json_active = 0;
    theme_json_scan();
}

void theme_json_shutdown(void)
{
    theme_json_unload();
}

void theme_json_scan(void)
{
    SceUID dfd;
    SceIoDirent ent;

    g_folder_count = 0;
    dfd = sceIoDopen(g_themes_root);
    if (dfd < 0) {
        /* Fallback relative directory check for emulators */
        dfd = sceIoDopen("themes");
        if (dfd >= 0)
            strcpy(g_themes_root, "themes");
        else
            return;
    }

    memset(&ent, 0, sizeof(ent));
    while (sceIoDread(dfd, &ent) > 0) {
        if (FIO_S_ISDIR(ent.d_stat.st_mode) && ent.d_name[0] != '.') {
            char jpath[512];
            snprintf(jpath, sizeof(jpath), "%s/%s/theme.json",
                     g_themes_root, ent.d_name);
            if (file_exists_io(jpath) && g_folder_count < THEME_MAX_FOLDERS) {
                snprintf(g_folders[g_folder_count],
                         sizeof(g_folders[0]), "%s", ent.d_name);
                g_folder_count++;
            }
        }
        memset(&ent, 0, sizeof(ent));
    }
    sceIoDclose(dfd);
}

/* -------------------------------------------------------------------------
 * Palette & Screen Configuration Parsing
 * ------------------------------------------------------------------------- */

static void init_screen_cfg_defaults(ThemeScreenCfg *cfg, const Theme *base,
                                     const char *display_name)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->bg_color     = base->bg;
    cfg->bg_tex       = NULL;
    cfg->dither_covers = 0;
    cfg->mapped_theme = *base;
    snprintf(cfg->theme_name, sizeof(cfg->theme_name), "%s",
             display_name ? display_name : "");
    cfg->mapped_theme.name = cfg->theme_name;
}

static void parse_screen_palette(const char *folder, const cJSON *scr_obj,
                                 ThemeScreenCfg *cfg, const ThemeScreenCfg *inherit_from)
{
    char bg_img[128];
    const cJSON *pal;
    int found = 0;
    unsigned int col;

    if (inherit_from && inherit_from->present) {
        int saved_present = cfg->present;
        *cfg = *inherit_from;
        cfg->present = saved_present;
        cfg->mapped_theme.name = cfg->theme_name;
    }

    if (!cJSON_IsObject(scr_obj))
        return;

    cfg->present = 1;

    col = json_color(scr_obj, "bg_color", cfg->bg_color, &found);
    if (found) {
        cfg->bg_color              = col;
        cfg->mapped_theme.bg       = col;
        cfg->mapped_theme.cover_bg = col;
    }

    json_str(scr_obj, "bg_image", bg_img, sizeof(bg_img), "");
    if (bg_img[0])
        cfg->bg_tex = preload_theme_texture(folder, bg_img);

    cfg->dither_covers = json_bool(scr_obj, "dither_covers", cfg->dither_covers, NULL);

    pal = cJSON_GetObjectItem(scr_obj, "palette");
    if (cJSON_IsObject(pal)) {
        col = json_color(pal, "text", cfg->mapped_theme.ink, &found);
        if (found) cfg->mapped_theme.ink = col;

        col = json_color(pal, "text_dim", cfg->mapped_theme.ink_dim, &found);
        if (found) {
            cfg->mapped_theme.ink_dim  = col;
            cfg->mapped_theme.ink_mute = col;
        }

        col = json_color(pal, "accent", cfg->mapped_theme.accent, &found);
        if (found) {
            cfg->mapped_theme.accent     = col;
            cfg->mapped_theme.meter_on   = col;
            cfg->mapped_theme.cover_ink  = col;
            cfg->mapped_theme.accent_ink = cfg->bg_color;
        }

        col = json_color(pal, "highlight_bg", cfg->mapped_theme.sel_fill, &found);
        if (found) cfg->mapped_theme.sel_fill = col;

        col = json_color(pal, "highlight_text", cfg->mapped_theme.sel_ink, &found);
        if (found) cfg->mapped_theme.sel_ink = col;

        col = json_color(pal, "border", cfg->mapped_theme.rule, &found);
        if (found) {
            cfg->mapped_theme.rule      = col;
            cfg->mapped_theme.meter_off = col;
        }

        col = json_color(pal, "header_bg", cfg->mapped_theme.panel, &found);
        if (found) {
            cfg->has_header_bg      = 1;
            cfg->header_bg          = col;
            cfg->mapped_theme.panel = col;
        }

        col = json_color(pal, "header_text", cfg->mapped_theme.ink, &found);
        if (found) {
            cfg->has_header_text = 1;
            cfg->header_text     = col;
        }
    }

    /* Hide default background grid when custom JSON theme is active */
    cfg->mapped_theme.grid = RGBA(0, 0, 0, 0);
}

static TextAlign parse_align_str(const char *s)
{
    if (!s) return ALIGN_LEFT;
    if (strcasecmp(s, "center") == 0 || strcasecmp(s, "middle") == 0)
        return ALIGN_CENTER;
    if (strcasecmp(s, "right") == 0)
        return ALIGN_RIGHT;
    return ALIGN_LEFT;
}

static ElemView parse_view_str(const char *s)
{
    if (!s || !s[0]) return EVIEW_ALL;
    if (strcasecmp(s, "cover") == 0 || strcasecmp(s, "main") == 0 ||
        strcasecmp(s, "info") == 0)
        return EVIEW_COVER;
    if (strcasecmp(s, "lyrics") == 0 || strcasecmp(s, "lyric") == 0)
        return EVIEW_LYRICS;
    if (strcasecmp(s, "viz") == 0 || strcasecmp(s, "visualizer") == 0)
        return EVIEW_VIZ;
    return EVIEW_ALL;
}

static void parse_nowplaying_elements(const char *folder, const cJSON *elems_arr)
{
    const cJSON *el;

    if (!cJSON_IsArray(elems_arr)) return;

    cJSON_ArrayForEach(el, elems_arr) {
        char type_str[32];
        char tmp_str[128];
        ThemeElement *dst;
        int found = 0;

        if (!cJSON_IsObject(el)) continue;
        if (g_custom.np_elem_count >= THEME_MAX_ELEMENTS) break;

        json_str(el, "type", type_str, sizeof(type_str), "");
        if (!type_str[0]) continue;

        dst = &g_custom.np_elems[g_custom.np_elem_count];
        memset(dst, 0, sizeof(*dst));

        dst->x = json_int(el, "x", 0, NULL);
        dst->y = json_int(el, "y", 0, NULL);
        dst->w = json_int(el, "w", 0, NULL);
        dst->h = json_int(el, "h", 0, NULL);

        json_str(el, "view", tmp_str, sizeof(tmp_str), "all");
        dst->view = parse_view_str(tmp_str);

        if (strcasecmp(type_str, "image") == 0) {
            dst->type  = ELEM_IMAGE;
            dst->alpha = json_int(el, "alpha", 255, NULL);
            if (dst->alpha < 0)   dst->alpha = 0;
            if (dst->alpha > 255) dst->alpha = 255;
            dst->spin_rpm          = json_float(el, "spin_rpm", 0.0f);
            dst->spin_when_playing = json_bool(el, "spin_when_playing", 1, NULL);
            dst->spin_angle        = 0.0f;
            json_str(el, "src", tmp_str, sizeof(tmp_str), "");
            if (tmp_str[0])
                dst->tex = preload_theme_texture(folder, tmp_str);
            if (dst->tex) {
                if (dst->w <= 0) dst->w = dst->tex->w;
                if (dst->h <= 0) dst->h = dst->tex->h;
            }
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "rect") == 0) {
            int has_bc = 0, has_bw = 0, has_r = 0;
            dst->type         = ELEM_RECT;
            dst->color        = json_color(el, "color", RGBA(0, 0, 0, 0), NULL);
            dst->border_color = json_color(el, "border_color", RGBA(0, 0, 0, 0), &has_bc);
            dst->border_width = json_int(el, "border_width", has_bc ? 1 : 0, &has_bw);
            dst->has_border   = (has_bc && dst->border_width > 0);
            dst->radius       = json_int(el, "radius", 0, &has_r);
            if (!has_r)
                dst->radius   = json_int(el, "border_radius", 0, NULL);
            if (dst->radius < 0) dst->radius = 0;
            dst->shadow       = json_bool(el, "shadow", 0, NULL);
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "album_art") == 0) {
            int has_dith = 0, has_r = 0;
            dst->type   = ELEM_ALBUM_ART;
            if (dst->w <= 0) dst->w = 156;
            if (dst->h <= 0) dst->h = 156;
            dst->dither = json_bool(el, "dither", 0, &has_dith);
            if (has_dith)
                g_custom.np_album_dither = dst->dither;
            dst->radius = json_int(el, "radius", 0, &has_r);
            if (!has_r)
                dst->radius = json_int(el, "border_radius", 0, &has_r);
            if (!has_r)
                dst->radius = json_int(el, "corner_radius", 0, NULL);
            if (dst->radius < 0) dst->radius = 0;
            if (dst->radius > 0) {
                /* Scale screen radius to COVER_TEX resolution */
                int scaled_r = (dst->w > 0)
                               ? ((dst->radius * COVER_TEX + dst->w / 2) / dst->w)
                               : dst->radius;
                if (scaled_r < 1) scaled_r = 1;
                g_custom.np_album_radius = scaled_r;
            }
            dst->shadow = json_bool(el, "shadow", dst->radius > 0 ? 1 : 0, NULL);
            dst->gloss  = json_bool(el, "gloss",  dst->radius > 0 ? 1 : 0, NULL);
            json_str(el, "fallback", tmp_str, sizeof(tmp_str), "");
            if (tmp_str[0]) {
                dst->fallback_tex = preload_theme_texture(folder, tmp_str);
                if (dst->fallback_tex && dst->radius > 0 && !dst->dither) {
                    int fb_r = (dst->w > 0)
                               ? ((dst->radius * dst->fallback_tex->w + dst->w / 2) / dst->w)
                               : dst->radius;
                    image_apply_rounded_corners(dst->fallback_tex, fb_r);
                }
            }
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "text") == 0) {
            dst->type  = ELEM_TEXT;
            json_str(el, "content", dst->content, sizeof(dst->content), "");
            json_str(el, "font", tmp_str, sizeof(tmp_str), "sm");
            if (strcasecmp(tmp_str, "lg") == 0 ||
                strcasecmp(tmp_str, "large") == 0 ||
                strcasecmp(tmp_str, "big") == 0 ||
                strcasecmp(tmp_str, "bold") == 0)
                dst->font = F_LG;
            else
                dst->font = F_SM;
            json_str(el, "face", tmp_str, sizeof(tmp_str), "");
            if (strcasecmp(tmp_str, "sans") == 0 ||
                strcasecmp(tmp_str, "sans-serif") == 0 ||
                strcasecmp(tmp_str, "helvetica") == 0)
                dst->face_override = FACE_SANS;
            else if (strcasecmp(tmp_str, "mono") == 0 ||
                     strcasecmp(tmp_str, "plex") == 0)
                dst->face_override = FACE_PLEX;
            else if (strcasecmp(tmp_str, "pixel") == 0)
                dst->face_override = FACE_PIXEL;
            else if (strcasecmp(tmp_str, "win95") == 0 ||
                     strcasecmp(tmp_str, "tahoma") == 0 ||
                     strcasecmp(tmp_str, "ms_sans") == 0)
                dst->face_override = FACE_WIN95;
            else
                dst->face_override = -1;
            dst->show_on_select = json_bool(el, "show_on_select", 0, NULL);
            dst->max_w = json_int(el, "max_w", 0, &dst->has_max_w);
            dst->color = json_color(el, "color", RGB(255, 255, 255), NULL);
            dst->scale = json_float(el, "scale", 1.0f);
            if (dst->scale <= 0.1f) dst->scale = 1.0f;
            if (dst->scale > 4.0f)  dst->scale = 4.0f;
            json_str(el, "align", tmp_str, sizeof(tmp_str), "left");
            dst->align  = parse_align_str(tmp_str);
            dst->scroll = json_bool(el, "scroll", 0, NULL);
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "progress_bar") == 0) {
            dst->type         = ELEM_PROGRESS_BAR;
            if (dst->w <= 0) dst->w = 200;
            if (dst->h <= 0) dst->h = 8;
            dst->track_only   = json_bool(el, "track_only", 0, NULL);
            dst->bg_color     = json_color(el, "bg_color",
                                           dst->track_only ? RGBA(0, 0, 0, 0) : RGBA(255, 255, 255, 51), NULL);
            dst->fill_color   = json_color(el, "fill_color",
                                           dst->track_only ? RGBA(0, 0, 0, 0) : RGB(0, 229, 255), NULL);
            dst->border_color = json_color(el, "border_color", RGBA(0, 0, 0, 0), &dst->has_border);
            dst->rounded      = json_bool(el, "rounded", 0, NULL);
            json_str(el, "thumb_image", tmp_str, sizeof(tmp_str), "");
            if (tmp_str[0])
                dst->thumb_tex = preload_theme_texture(folder, tmp_str);
            dst->thumb_w      = json_int(el, "thumb_w", dst->thumb_tex ? dst->thumb_tex->w : 0, NULL);
            dst->thumb_h      = json_int(el, "thumb_h", dst->thumb_tex ? dst->thumb_tex->h : 0, NULL);
            dst->thumb_radius = json_int(el, "thumb_radius", 0, NULL);
            dst->thumb_color  = json_color(el, "thumb_color", dst->fill_color, NULL);
            dst->halo_radius  = json_int(el, "halo_radius", 0, NULL);
            dst->halo_color   = json_color(el, "halo_color", RGBA(0, 0, 0, 56), NULL);
            json_str(el, "style", tmp_str, sizeof(tmp_str), "solid");
            if (strcasecmp(tmp_str, "segmented") == 0 || strcasecmp(tmp_str, "blocks") == 0)
                dst->pbar_style = PBAR_SEGMENTED;
            else if (strcasecmp(tmp_str, "ascii") == 0 || strcasecmp(tmp_str, "meter") == 0)
                dst->pbar_style = PBAR_ASCII;
            else
                dst->pbar_style = PBAR_SOLID;
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "visualizer") == 0) {
            dst->type       = ELEM_VISUALIZER;
            if (dst->w <= 0) dst->w = 200;
            if (dst->h <= 0) dst->h = 48;
            dst->bars       = json_int(el, "bars", 16, NULL);
            if (dst->bars < 1)            dst->bars = 1;
            if (dst->bars > MAX_VIZ_BARS) dst->bars = MAX_VIZ_BARS;
            dst->gap        = json_int(el, "gap", 2, NULL);
            if (dst->gap < 0) dst->gap = 0;
            dst->color      = json_color(el, "color", RGB(0, 229, 255), NULL);
            dst->peak_color = json_color(el, "peak_color", RGB(255, 255, 255), &dst->has_peak);
            json_str(el, "style", tmp_str, sizeof(tmp_str), "bars");
            if (strcasecmp(tmp_str, "field") == 0)
                dst->viz_style = TVIZ_FIELD;
            else if (strcasecmp(tmp_str, "blobs") == 0)
                dst->viz_style = TVIZ_BLOBS;
            else if (strcasecmp(tmp_str, "ascii") == 0)
                dst->viz_style = TVIZ_ASCII;
            else if (strcasecmp(tmp_str, "wave") == 0)
                dst->viz_style = TVIZ_WAVE;
            else if (strcasecmp(tmp_str, "segmented") == 0 ||
                     strcasecmp(tmp_str, "led") == 0 ||
                     strcasecmp(tmp_str, "winamp") == 0)
                dst->viz_style = TVIZ_SEGMENTED;
            else
                dst->viz_style = TVIZ_BARS;
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "state_icon") == 0) {
            const cJSON *st_obj;
            dst->type = ELEM_STATE_ICON;
            if (dst->w <= 0) dst->w = 24;
            if (dst->h <= 0) dst->h = 24;
            json_str(el, "bind", tmp_str, sizeof(tmp_str), "playback");
            if (strcasecmp(tmp_str, "shuffle") == 0)
                dst->bind = BIND_SHUFFLE;
            else if (strcasecmp(tmp_str, "favorite") == 0)
                dst->bind = BIND_FAVORITE;
            else
                dst->bind = BIND_PLAYBACK;

            st_obj = cJSON_GetObjectItem(el, "states");
            if (cJSON_IsObject(st_obj)) {
                json_str(st_obj, "playing", tmp_str, sizeof(tmp_str), "");
                if (!tmp_str[0]) json_str(st_obj, "on", tmp_str, sizeof(tmp_str), "");
                if (tmp_str[0]) dst->tex_playing = preload_theme_texture(folder, tmp_str);

                json_str(st_obj, "paused", tmp_str, sizeof(tmp_str), "");
                if (tmp_str[0]) dst->tex_paused = preload_theme_texture(folder, tmp_str);

                json_str(st_obj, "stopped", tmp_str, sizeof(tmp_str), "");
                if (!tmp_str[0]) json_str(st_obj, "off", tmp_str, sizeof(tmp_str), "");
                if (tmp_str[0]) dst->tex_stopped = preload_theme_texture(folder, tmp_str);
            }
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "lyrics") == 0) {
            dst->type         = ELEM_LYRICS;
            if (dst->w <= 0) dst->w = 240;
            if (dst->h <= 0) dst->h = 42;
            dst->color        = json_color(el, "color", RGBA(255, 255, 255, 136), NULL);
            dst->active_color = json_color(el, "active_color", RGB(255, 255, 255), NULL);
            json_str(el, "align", tmp_str, sizeof(tmp_str), "left");
            dst->align        = parse_align_str(tmp_str);
            json_str(el, "empty_text", dst->empty_text, sizeof(dst->empty_text), "");
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "page_dots") == 0) {
            dst->type         = ELEM_PAGE_DOTS;
            dst->radius       = json_int(el, "radius", 3, NULL);
            if (dst->radius < 1) dst->radius = 3;
            dst->gap          = json_int(el, "gap", 10, NULL);
            if (dst->gap < 2)    dst->gap = 10;
            dst->dot_count    = json_int(el, "count", 3, NULL);
            if (dst->dot_count < 2) dst->dot_count = 3;
            if (dst->dot_count > 5) dst->dot_count = 5;
            dst->color        = json_color(el, "color", RGB(204, 204, 204), NULL);
            dst->active_color = json_color(el, "active_color", RGB(17, 17, 17), NULL);
            g_custom.np_elem_count++;
        }
        (void)found;
    }
}

/* -------------------------------------------------------------------------
 * Load / Unload / Hot-Reload Theme
 * ------------------------------------------------------------------------- */

static void refresh_app_covers(void)
{
    int saved_dither = image_dither();
    int saved_radius = image_corner_radius();

    g_rounded_play_tex = NULL;
    g_rounded_play_rad = 0;

    if (g_app.preview_tex) {
        tex_free(g_app.preview_tex);
        g_app.preview_tex = NULL;
    }
    g_app.preview_for = -1;

    if (g_app.rec && g_app.rec_thumb_tex) {
        if (g_json_active)
            image_set_dither(g_custom.rec_cfg.dither_covers);
        image_set_corner_radius(0);
        tex_free(g_app.rec_thumb_tex);
        g_app.rec_thumb_tex = app_load_cover(g_app.rec, REC_ART);
    }

    if (g_app.play_rec) {
        if (g_json_active) {
            image_set_dither(g_custom.np_album_dither);
            image_set_corner_radius(g_custom.np_album_radius);
        } else {
            image_set_corner_radius(0);
        }
        if (g_app.play_tex) {
            tex_free(g_app.play_tex);
            g_app.play_tex = NULL;
        }
        if (g_app.play_rec->is_playlist &&
            g_app.np_index >= 0 && g_app.np_index < g_app.play_rec->track_count) {
            g_app.play_tex = app_load_track_cover(&g_app.play_rec->tracks[g_app.np_index],
                                                  COVER_TEX);
        } else {
            g_app.play_tex = app_load_cover(g_app.play_rec, COVER_TEX);
        }
    }

    image_set_corner_radius(saved_radius);
    image_set_dither(saved_dither);
}

void theme_json_unload(void)
{
    free_all_theme_resources();
    g_json_active = 0;
    g_theme = &THEME_TABLE[theme_current()];
}

int theme_json_load(const char *folder_name, int is_hot_reload)
{
    char path[512];
    SceUID fd;
    SceOff sz;
    char *json_buf = NULL;
    int rd;
    const cJSON *meta, *screens, *np_obj, *lib_obj, *rec_obj;
    const Theme *base_th = &THEME_TABLE[1]; /* dark base default for custom themes */

    /* Always release 100% of old textures + cJSON tree before loading */
    free_all_theme_resources();

    if (!folder_name || !folder_name[0] ||
        strcasecmp(folder_name, "Default") == 0 ||
        strcasecmp(folder_name, "DEFAULT") == 0) {
        g_json_active = 0;
        g_theme = &THEME_TABLE[theme_current()];
        refresh_app_covers();
        if (is_hot_reload)
            theme_json_set_toast("THEME: DEFAULT", 0);
        return 0;
    }

    snprintf(path, sizeof(path), "%s/%s/theme.json", g_themes_root, folder_name);
    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
        theme_json_set_toast("THEME NOT FOUND -> DEFAULT", 1);
        return -1;
    }

    sz = sceIoLseek(fd, 0, PSP_SEEK_END);
    sceIoLseek(fd, 0, PSP_SEEK_SET);
    if (sz <= 0 || sz > 256 * 1024) {
        sceIoClose(fd);
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
        theme_json_set_toast("THEME SIZE ERR -> DEFAULT", 1);
        return -1;
    }

    json_buf = (char *)malloc((size_t)sz + 1);
    if (!json_buf) {
        sceIoClose(fd);
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
        theme_json_set_toast("THEME MEM ERR -> DEFAULT", 1);
        return -1;
    }

    rd = sceIoRead(fd, json_buf, (SceSize)sz);
    sceIoClose(fd);
    if (rd <= 0) {
        free(json_buf);
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
        theme_json_set_toast("THEME READ ERR -> DEFAULT", 1);
        return -1;
    }
    json_buf[rd] = '\0';

    g_cjson_root = cJSON_ParseWithLength(json_buf, (size_t)rd);
    free(json_buf);

    if (!g_cjson_root || !cJSON_IsObject(g_cjson_root)) {
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
        theme_json_set_toast("THEME JSON SYNTAX ERR -> DEFAULT", 1);
        return -1;
    }

    strncpy(g_custom.folder, folder_name, sizeof(g_custom.folder) - 1);
    g_custom.folder[sizeof(g_custom.folder) - 1] = '\0';

    meta = cJSON_GetObjectItem(g_cjson_root, "meta");
    if (cJSON_IsObject(meta)) {
        json_str(meta, "name",    g_custom.name,    sizeof(g_custom.name),    folder_name);
        json_str(meta, "author",  g_custom.author,  sizeof(g_custom.author),  "");
        json_str(meta, "version", g_custom.version, sizeof(g_custom.version), "1.0");
    } else {
        strncpy(g_custom.name, folder_name, sizeof(g_custom.name) - 1);
        g_custom.name[sizeof(g_custom.name) - 1] = '\0';
        strcpy(g_custom.version, "1.0");
    }

    init_screen_cfg_defaults(&g_custom.lib_cfg, base_th, g_custom.name);
    init_screen_cfg_defaults(&g_custom.rec_cfg, base_th, g_custom.name);
    init_screen_cfg_defaults(&g_custom.np_cfg,  base_th, g_custom.name);
    g_custom.np_album_dither = 0;

    screens = cJSON_GetObjectItem(g_cjson_root, "screens");
    if (!cJSON_IsObject(screens)) {
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
        theme_json_set_toast("THEME MISSING SCREENS -> DEFAULT", 1);
        return -1;
    }

    lib_obj = cJSON_GetObjectItem(screens, "library");
    rec_obj = cJSON_GetObjectItem(screens, "record");
    np_obj  = cJSON_GetObjectItem(screens, "now_playing");

    parse_screen_palette(folder_name, lib_obj, &g_custom.lib_cfg, NULL);
    parse_screen_palette(folder_name, rec_obj, &g_custom.rec_cfg, &g_custom.lib_cfg);
    parse_screen_palette(folder_name, np_obj,  &g_custom.np_cfg,  &g_custom.lib_cfg);

    g_custom.np_album_dither = g_custom.lib_cfg.dither_covers;

    if (cJSON_IsObject(np_obj)) {
        const cJSON *elems = cJSON_GetObjectItem(np_obj, "elements");
        parse_nowplaying_elements(folder_name, elems);
    }

    /* Free cJSON AST immediately after parsing to save PSP RAM */
    cJSON_Delete(g_cjson_root);
    g_cjson_root = NULL;

    g_json_active = 1;
    image_set_dither(g_custom.lib_cfg.dither_covers);
    theme_json_apply_screen((int)g_app.screen);
    refresh_app_covers();

    if (is_hot_reload) {
        char msg[96];
        snprintf(msg, sizeof(msg), "RELOADED: %s (%d TEX)",
                 g_custom.name, g_tex_count);
        theme_json_set_toast(msg, 0);
    }
    return 0;
}

int theme_json_reload(void)
{
    char active_folder[64];
    active_folder[0] = '\0';
    if (g_json_active && g_custom.folder[0]) {
        strncpy(active_folder, g_custom.folder, sizeof(active_folder) - 1);
        active_folder[sizeof(active_folder) - 1] = '\0';
    }

    theme_json_scan();

    if (active_folder[0])
        return theme_json_load(active_folder, 1);

    if (g_folder_count > 0)
        return theme_json_load(g_folders[0], 1);

    theme_json_set_toast("NO CUSTOM THEMES IN /THEMES", 1);
    return -1;
}

int theme_json_is_active(void)
{
    return g_json_active;
}

const char *theme_json_active_folder(void)
{
    return (g_json_active && g_custom.folder[0]) ? g_custom.folder : "Default";
}

const char *theme_json_display_name(void)
{
    if (g_json_active && g_custom.name[0])
        return g_custom.name;
    if (theme_current() == THEME_PAPER)
        return "DEFAULT";
    return TH.name;
}

void theme_json_cycle(int dir)
{
    /* Unified cycle order:
     *   0                      : DEFAULT (built-in THEME_PAPER)
     *   1 .. g_folder_count    : Custom JSON themes in themes/<folder>/theme.json
     *   g_folder_count + 1 ..  : Remaining built-in themes (1 .. THEME_COUNT - 1)
     */
    int total, cur, next;

    theme_json_scan();
    total = THEME_COUNT + g_folder_count;
    if (total <= 1) return;

    if (g_json_active) {
        int i, found = -1;
        for (i = 0; i < g_folder_count; i++) {
            if (strcasecmp(g_folders[i], g_custom.folder) == 0) {
                found = i;
                break;
            }
        }
        cur = (found >= 0) ? (1 + found) : 0;
    } else {
        int b = (int)theme_current();
        if (b == 0) cur = 0;
        else        cur = g_folder_count + b;
    }

    if (dir == 0) dir = 1;
    next = (cur + dir) % total;
    if (next < 0) next += total;

    if (next == 0) {
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
    } else if (next <= g_folder_count) {
        theme_json_load(g_folders[next - 1], 0);
    } else {
        int b = next - g_folder_count;
        theme_json_unload();
        theme_set((ThemeId)b);
        refresh_app_covers();
    }
}

/* -------------------------------------------------------------------------
 * Per-Screen Background & Palette Application
 * ------------------------------------------------------------------------- */

static const ThemeScreenCfg *cfg_for_screen(int screen_id)
{
    if (screen_id == SCREEN_RECORD)     return &g_custom.rec_cfg;
    if (screen_id == SCREEN_NOWPLAYING) return &g_custom.np_cfg;
    return &g_custom.lib_cfg;
}

void theme_json_apply_screen(int screen_id)
{
    const ThemeScreenCfg *cfg;
    g_cur_screen = screen_id;
    if (!g_json_active) return;

    cfg = cfg_for_screen(screen_id);
    g_theme = &cfg->mapped_theme;
    if (screen_id == SCREEN_NOWPLAYING)
        image_set_dither(g_custom.np_album_dither);
    else
        image_set_dither(cfg->dither_covers);
}

int theme_json_draw_background(int screen_id)
{
    const ThemeScreenCfg *cfg;
    if (!g_json_active) return 0;

    cfg = cfg_for_screen(screen_id);
    gfx_quad(0, 0, SCR_W, SCR_H, cfg->bg_color);
    if (cfg->bg_tex)
        gfx_blit(cfg->bg_tex, 0, 0, SCR_W, SCR_H, 0xFFFFFFFFu);
    return 1;
}

int theme_json_header_colors(unsigned int *out_bg, unsigned int *out_text)
{
    const ThemeScreenCfg *cfg;
    if (!g_json_active) return 0;

    cfg = cfg_for_screen(g_cur_screen);
    if (out_bg)
        *out_bg = cfg->has_header_bg ? cfg->header_bg : 0u;
    if (out_text)
        *out_text = cfg->has_header_text ? cfg->header_text : cfg->mapped_theme.ink;
    return cfg->has_header_bg || cfg->has_header_text;
}

int theme_json_has_nowplaying(void)
{
    return g_json_active && g_custom.np_elem_count > 0;
}

int theme_json_np_dither(void)
{
    return g_json_active ? g_custom.np_album_dither : image_dither();
}

int theme_json_np_radius(void)
{
    return (g_json_active && !g_custom.np_album_dither) ? g_custom.np_album_radius : 0;
}

/* -------------------------------------------------------------------------
 * Dynamic Text Placeholder Formatter
 * ------------------------------------------------------------------------- */

static void expand_text_placeholders(const char *tmpl, char *out, int outsz)
{
    Record *r = g_app.play_rec;
    Track  *t = (r && g_app.np_index >= 0 && g_app.np_index < r->track_count)
                ? &r->tracks[g_app.np_index] : NULL;
    int disp_ms, total_sec, rem_sec;
    char el[16], to[16], rm[16], clk[16];
    const char *p = tmpl;
    int o = 0;

    if (!out || outsz <= 0) return;
    out[0] = '\0';
    if (!tmpl) return;

    total_sec = audio_total_sec();
    disp_ms   = (g_app.scrub_dir != 0) ? (int)g_app.scrub_ms : (audio_elapsed_sec() * 1000);
    rem_sec   = total_sec - (disp_ms / 1000);
    if (rem_sec < 0) rem_sec = 0;

    fmt_time(el, sizeof(el), disp_ms / 1000);
    fmt_time(to, sizeof(to), total_sec);
    snprintf(rm, sizeof(rm), "-%d:%02d", rem_sec / 60, rem_sec % 60);
    audio_clock_str(clk, sizeof(clk));

    while (*p && o < outsz - 1) {
        if (*p == '{') {
            const char *end = strchr(p + 1, '}');
            if (end && (end - (p + 1)) < 32) {
                char key[32];
                char val[128];
                int klen = (int)(end - (p + 1));
                int vlen;

                memcpy(key, p + 1, (size_t)klen);
                key[klen] = '\0';
                val[0] = '\0';

                if (strcasecmp(key, "title") == 0) {
                    strncpy(val, t ? t->title : "", sizeof(val) - 1);
                } else if (strcasecmp(key, "artist") == 0) {
                    const char *ar = (t && t->artist[0]) ? t->artist
                                   : (r ? r->artist : "");
                    strncpy(val, ar, sizeof(val) - 1);
                } else if (strcasecmp(key, "album") == 0) {
                    strncpy(val, r ? r->name : "", sizeof(val) - 1);
                } else if (strcasecmp(key, "year") == 0) {
                    if (r && r->year > 0) snprintf(val, sizeof(val), "%d", r->year);
                } else if (strcasecmp(key, "track") == 0 ||
                           strcasecmp(key, "track_no") == 0 ||
                           strcasecmp(key, "track_num") == 0) {
                    snprintf(val, sizeof(val), "%02d", g_app.np_index + 1);
                } else if (strcasecmp(key, "track_total") == 0 ||
                           strcasecmp(key, "total_tracks") == 0 ||
                           strcasecmp(key, "track_count") == 0) {
                    snprintf(val, sizeof(val), "%02d", r ? r->track_count : 0);
                } else if (strcasecmp(key, "elapsed") == 0 ||
                           strcasecmp(key, "time_elapsed") == 0) {
                    strncpy(val, el, sizeof(val) - 1);
                } else if (strcasecmp(key, "duration") == 0 ||
                           strcasecmp(key, "total") == 0 ||
                           strcasecmp(key, "time_total") == 0) {
                    strncpy(val, to, sizeof(val) - 1);
                } else if (strcasecmp(key, "remaining") == 0 ||
                           strcasecmp(key, "time_remaining") == 0) {
                    strncpy(val, rm, sizeof(val) - 1);
                } else if (strcasecmp(key, "codec") == 0 ||
                           strcasecmp(key, "format") == 0) {
                    strncpy(val, audio_codec(), sizeof(val) - 1);
                } else if (strcasecmp(key, "sample_rate") == 0 ||
                           strcasecmp(key, "samplerate") == 0 ||
                           strcasecmp(key, "rate") == 0) {
                    snprintf(val, sizeof(val), "%d", audio_sample_rate());
                } else if (strcasecmp(key, "sample_rate_khz") == 0 ||
                           strcasecmp(key, "khz") == 0) {
                    int sr = audio_sample_rate();
                    snprintf(val, sizeof(val), "%d", sr / 1000);
                } else if (strcasecmp(key, "sample_rate_khz_tag") == 0 ||
                           strcasecmp(key, "khz_tag") == 0) {
                    int sr = audio_sample_rate();
                    if (sr % 1000 == 0)
                        snprintf(val, sizeof(val), "%dK", sr / 1000);
                    else
                        snprintf(val, sizeof(val), "%.1fK", (float)sr / 1000.0f);
                } else if (strcasecmp(key, "bitrate") == 0 ||
                           strcasecmp(key, "kbps") == 0) {
                    snprintf(val, sizeof(val), "%d", audio_bitrate_kbps());
                } else if (strcasecmp(key, "channels") == 0 ||
                           strcasecmp(key, "channel_mode") == 0) {
                    strcpy(val, (audio_channels() == 1) ? "MONO" : "STEREO");
                } else if (strcasecmp(key, "bit_depth") == 0 ||
                           strcasecmp(key, "bits") == 0 ||
                           strcasecmp(key, "bps") == 0) {
                    snprintf(val, sizeof(val), "%d", audio_bit_depth());
                } else if (strcasecmp(key, "source") == 0) {
                    if (r && r->is_playlist) {
                        if ((g_app.lib.has_fav && r == &g_app.lib.playlists[0]) ||
                            strcasecmp(r->name, "FAVORITES") == 0)
                            strcpy(val, "FAVORITES");
                        else
                            strcpy(val, "PLAYLIST");
                    } else {
                        strcpy(val, "ALBUM");
                    }
                } else if (strcasecmp(key, "hi_res") == 0 ||
                           strcasecmp(key, "audio_info") == 0) {
                    const char *cdc = audio_codec();
                    int sr = audio_sample_rate();
                    int bd = audio_bit_depth();
                    char sr_buf[16];
                    if (sr % 1000 == 0)
                        snprintf(sr_buf, sizeof(sr_buf), "%dK", sr / 1000);
                    else
                        snprintf(sr_buf, sizeof(sr_buf), "%.1fK", (float)sr / 1000.0f);
                    if (bd > 0 && (strcasecmp(cdc, "FLAC") == 0 ||
                                   strcasecmp(cdc, "WAV") == 0 || bd >= 24))
                        snprintf(val, sizeof(val), "%s %dB/%s", cdc, bd, sr_buf);
                    else
                        snprintf(val, sizeof(val), "%s %s", cdc, sr_buf);
                } else if (strcasecmp(key, "state") == 0 ||
                           strcasecmp(key, "status") == 0) {
                    if (g_app.scrub_dir > 0)      strcpy(val, "SKIM >>");
                    else if (g_app.scrub_dir < 0) strcpy(val, "<< SKIM");
                    else {
                        AudioState st = audio_state();
                        if (st == AUDIO_PLAYING)     strcpy(val, "PLAYING");
                        else if (st == AUDIO_PAUSED) strcpy(val, "PAUSED");
                        else                         strcpy(val, "STOPPED");
                    }
                } else if (strcasecmp(key, "battery") == 0 ||
                           strcasecmp(key, "bat") == 0) {
                    if (end[1] == '%')
                        snprintf(val, sizeof(val), "%d", audio_battery_percent());
                    else
                        snprintf(val, sizeof(val), "%d%%", audio_battery_percent());
                } else if (strcasecmp(key, "clock") == 0 ||
                           strcasecmp(key, "time") == 0) {
                    strncpy(val, clk, sizeof(val) - 1);
                } else if (strcasecmp(key, "shuffle") == 0) {
                    strcpy(val, g_app.shuffle ? "SHUF" : "");
                } else if (strcasecmp(key, "favorite") == 0 ||
                           strcasecmp(key, "fav") == 0 ||
                           strcasecmp(key, "fav_icon") == 0) {
                    strcpy(val, (t && favorites_contains(t->path)) ? "*" : "");
                } else {
                    /* Unknown placeholder: keep literal */
                    snprintf(val, sizeof(val), "{%s}", key);
                }

                val[sizeof(val) - 1] = '\0';
                vlen = (int)strlen(val);
                if (o + vlen >= outsz) vlen = (outsz - 1) - o;
                if (vlen > 0) {
                    memcpy(out + o, val, (size_t)vlen);
                    o += vlen;
                }
                p = end + 1;
                continue;
            }
        }
        out[o++] = *p++;
    }
    out[o] = '\0';
}

/* -------------------------------------------------------------------------
 * Anti-Aliased Rounded Primitives (Disc, Rounded Rect, Capsule, Outline)
 * ------------------------------------------------------------------------- */

static inline unsigned int tj_scale_alpha(unsigned int col, float factor)
{
    unsigned int a = (col >> 24) & 0xFFu;
    unsigned int na = (unsigned int)((float)a * factor + 0.5f);
    if (na > 255u) na = 255u;
    return (col & 0x00FFFFFFu) | (na << 24);
}

static void tj_disc(float cx, float cy, float r, unsigned int col)
{
    int dy, ir;
    if (r <= 0.0f || (col >> 24) == 0) return;
    ir = (int)(r + 1.0f);
    for (dy = -ir; dy <= ir; dy++) {
        float ry = (float)dy;
        float v  = (r + 0.5f) * (r + 0.5f) - ry * ry;
        if (v <= 0.0f) continue;
        {
            float hw   = sqrtf(v);
            int   ihw  = (int)hw;
            float frac = hw - (float)ihw;
            float py   = floorf(cy) + (float)dy;
            float pcx  = floorf(cx);
            if (ihw > 0)
                gfx_quad(pcx - (float)ihw, py, (float)(ihw * 2), 1.0f, col);
            if (frac > 0.05f) {
                unsigned int ecol = tj_scale_alpha(col, frac);
                gfx_quad(pcx - (float)ihw - 1.0f, py, 1.0f, 1.0f, ecol);
                gfx_quad(pcx + (float)ihw,        py, 1.0f, 1.0f, ecol);
            }
        }
    }
}

static void tj_rrect(float x, float y, float w, float h, float r, unsigned int col)
{
    int i, ir;
    if (w <= 0.0f || h <= 0.0f || (col >> 24) == 0) return;
    if (r <= 0.5f) {
        gfx_quad(x, y, w, h, col);
        return;
    }
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;
    ir = (int)(r + 0.5f);
    if (ir < 1) {
        gfx_quad(x, y, w, h, col);
        return;
    }

    /* Non-overlapping top and bottom rounded caps with sub-pixel edge AA */
    for (i = 0; i < ir; i++) {
        float dy   = (float)ir - 0.5f - (float)i;
        float v    = (float)ir * (float)ir - dy * dy;
        float hw   = (v > 0.0f) ? sqrtf(v) : 0.0f;
        int   ihw  = (int)hw;
        float frac = hw - (float)ihw;
        float lx   = x + (float)ir - (float)ihw;
        float span = w - 2.0f * (float)ir + 2.0f * (float)ihw;
        float ty   = y + (float)i;
        float by   = y + h - 1.0f - (float)i;

        if (span > 0.0f) {
            gfx_quad(lx, ty, span, 1.0f, col);
            if (by > ty + 0.5f)
                gfx_quad(lx, by, span, 1.0f, col);
        }
        if (frac > 0.05f) {
            unsigned int ecol = tj_scale_alpha(col, frac);
            gfx_quad(lx - 1.0f, ty, 1.0f, 1.0f, ecol);
            gfx_quad(lx + span, ty, 1.0f, 1.0f, ecol);
            if (by > ty + 0.5f) {
                gfx_quad(lx - 1.0f, by, 1.0f, 1.0f, ecol);
                gfx_quad(lx + span, by, 1.0f, 1.0f, ecol);
            }
        }
    }

    /* Center rectangular body */
    if (h > 2.0f * (float)ir)
        gfx_quad(x, y + (float)ir, w, h - 2.0f * (float)ir, col);
}

static void tj_rrect_outline(float x, float y, float w, float h,
                             float r, float bw, unsigned int col)
{
    int i, ir;
    if (w <= 0.0f || h <= 0.0f || bw <= 0.0f || (col >> 24) == 0) return;
    if (r <= 0.5f) {
        gfx_rect_outline(x, y, w, h, bw, col);
        return;
    }
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;
    ir = (int)(r + 0.5f);

    for (i = 0; i < ir; i++) {
        float dy    = (float)ir - 0.5f - (float)i;
        float vo    = (float)ir * (float)ir - dy * dy;
        float hwo   = (vo > 0.0f) ? sqrtf(vo) : 0.0f;
        float ri    = (float)ir - bw;
        float vi    = (ri > 0.0f) ? (ri * ri - dy * dy) : -1.0f;
        float ty    = y + (float)i;
        float by    = y + h - 1.0f - (float)i;
        float lxo   = x + (float)ir - hwo;
        float rxo   = x + w - (float)ir + hwo;

        if (vi <= 0.0f) {
            gfx_quad(lxo, ty, rxo - lxo, 1.0f, col);
            if (by > ty + 0.5f)
                gfx_quad(lxo, by, rxo - lxo, 1.0f, col);
        } else {
            float hwi = sqrtf(vi);
            float lxi = x + (float)ir - hwi;
            float rxi = x + w - (float)ir + hwi;
            gfx_quad(lxo, ty, lxi - lxo, 1.0f, col);
            gfx_quad(rxi, ty, rxo - rxi, 1.0f, col);
            if (by > ty + 0.5f) {
                gfx_quad(lxo, by, lxi - lxo, 1.0f, col);
                gfx_quad(rxi, by, rxo - rxi, 1.0f, col);
            }
        }
    }

    if (h > 2.0f * (float)ir) {
        float mid_h = h - 2.0f * (float)ir;
        gfx_quad(x,          y + (float)ir, bw, mid_h, col);
        gfx_quad(x + w - bw, y + (float)ir, bw, mid_h, col);
    }
}

/* -------------------------------------------------------------------------
 * Custom Now Playing Element Renderers
 * ------------------------------------------------------------------------- */

static void draw_text_at_scale(Font f, int x, int y, unsigned int col,
                               const char *s, float scale)
{
    if (fabsf(scale - 1.0f) < 0.01f)
        text_put(f, x, y, col, s);
    else
        text_put_scaled(f, x, y, col, s, scale);
}

static int text_w_at_scale(Font f, const char *s, float scale)
{
    if (fabsf(scale - 1.0f) < 0.01f)
        return text_w(f, s);
    return (int)(text_w(f, s) * scale + 0.5f);
}

static int text_h_at_scale(Font f, float scale)
{
    if (fabsf(scale - 1.0f) < 0.01f)
        return font_ch(f);
    return (int)(font_ch(f) * scale + 0.5f);
}

static void render_elem_text(ThemeElement *el, float dt)
{
    char expanded[160];
    int tw, ch, maxw, box_x, draw_x;
    FontFace saved_face = text_current_face();

    if (el->show_on_select && !HELD(PSP_CTRL_SELECT))
        return;

    if (el->face_override >= 0)
        text_set_face((FontFace)el->face_override);

    expand_text_placeholders(el->content, expanded, sizeof(expanded));
    if (!expanded[0]) {
        text_set_face(saved_face);
        return;
    }

    if (strcmp(expanded, el->last_rendered) != 0) {
        snprintf(el->last_rendered, sizeof(el->last_rendered), "%s", expanded);
        el->scroll_t = 0.0f;
    } else {
        el->scroll_t += dt;
    }

    tw = text_w_at_scale(el->font, expanded, el->scale);
    ch = text_h_at_scale(el->font, el->scale);

    maxw = (el->has_max_w && el->max_w > 0) ? el->max_w : (SCR_W - el->x);
    if (maxw <= 0) maxw = SCR_W;

    if (el->align == ALIGN_RIGHT) {
        if (!el->has_max_w || el->x + maxw > SCR_W) {
            box_x  = el->x - maxw;
            draw_x = el->x - tw;
        } else {
            box_x  = el->x;
            draw_x = el->x + maxw - tw;
        }
    } else if (el->align == ALIGN_CENTER) {
        if (!el->has_max_w || el->x + maxw > SCR_W) {
            box_x  = el->x - maxw / 2;
            draw_x = el->x - tw / 2;
        } else {
            box_x  = el->x;
            draw_x = el->x + (maxw - tw) / 2;
        }
    } else {
        box_x  = el->x;
        draw_x = el->x;
    }

    if (box_x < 0) box_x = 0;

    if (tw <= maxw) {
        draw_text_at_scale(el->font, draw_x, el->y, el->color, expanded, el->scale);
        text_set_face(saved_face);
        return;
    }

    if (el->scroll) {
        int overflow = tw - maxw;
        float speed  = 28.0f;
        float hold   = 1.0f;
        float travel = (float)overflow / speed;
        float period = 2.0f * (hold + travel);
        float t      = fmodf(el->scroll_t, period);
        int   off    = 0;

        if (t < hold)               off = 0;
        else if (t < hold + travel) off = (int)((t - hold) * speed);
        else if (t < 2.0f * hold + travel) off = overflow;
        else                        off = overflow - (int)((t - 2.0f * hold - travel) * speed);

        gfx_clip(box_x, el->y, maxw, ch + 2);
        draw_text_at_scale(el->font, box_x - off, el->y, el->color, expanded, el->scale);
        gfx_clip_reset();
    } else {
        if (fabsf(el->scale - 1.0f) < 0.01f && el->align == ALIGN_LEFT) {
            text_put_clip(el->font, box_x, el->y, el->color, expanded, maxw);
        } else {
            gfx_clip(box_x, el->y, maxw, ch + 2);
            draw_text_at_scale(el->font, box_x, el->y, el->color, expanded, el->scale);
            gfx_clip_reset();
        }
    }
    text_set_face(saved_face);
}

static void render_elem_progress(const ThemeElement *el)
{
    int total_ms = audio_total_sec() * 1000;
    float prog, cx, cy;

    if (g_app.scrub_dir != 0)
        prog = (total_ms > 0) ? (g_app.scrub_ms / (float)total_ms) : 0.0f;
    else
        prog = audio_progress();

    if (prog < 0.0f) prog = 0.0f;
    if (prog > 1.0f) prog = 1.0f;

    if (!el->track_only) {
        if (el->pbar_style == PBAR_ASCII) {
            int cells = el->w / font_cw(F_SM);
            if (cells > 0)
                ui_meter(F_SM, el->x, el->y, cells, prog, el->fill_color, el->bg_color);
            return;
        }

        if (el->pbar_style == PBAR_SEGMENTED) {
            int segs = el->w / 6;
            int i, active;
            if (segs < 1) segs = 1;
            active = (int)(prog * segs + 0.5f);
            for (i = 0; i < segs; i++) {
                int sx = el->x + i * 6;
                int sw = (sx + 4 <= el->x + el->w) ? 4 : (el->x + el->w - sx);
                if (sw > 0)
                    gfx_quad((float)sx, (float)el->y, (float)sw, (float)el->h,
                             (i < active) ? el->fill_color : el->bg_color);
            }
        } else if (el->rounded) {
            float r  = (float)el->h * 0.5f;
            float fw = (float)el->w * prog;
            if ((el->bg_color >> 24) > 0)
                tj_rrect((float)el->x, (float)el->y, (float)el->w, (float)el->h,
                         r, el->bg_color);
            if (fw > 0.5f && (el->fill_color >> 24) > 0) {
                if (fw >= (float)el->h) {
                    tj_rrect((float)el->x, (float)el->y, fw, (float)el->h,
                             r, el->fill_color);
                } else {
                    gfx_clip(el->x, el->y, (int)(fw + 0.5f), el->h);
                    tj_rrect((float)el->x, (float)el->y, (float)el->h, (float)el->h,
                             r, el->fill_color);
                    gfx_clip_reset();
                }
            }
        } else {
            float fw = (float)el->w * prog;
            if ((el->bg_color >> 24) > 0)
                gfx_quad((float)el->x, (float)el->y, (float)el->w, (float)el->h, el->bg_color);
            if (fw > 0.5f && (el->fill_color >> 24) > 0)
                gfx_quad((float)el->x, (float)el->y, fw, (float)el->h, el->fill_color);
        }

        if (el->has_border && (el->border_color >> 24) > 0) {
            if (el->rounded)
                tj_rrect_outline((float)el->x, (float)el->y, (float)el->w, (float)el->h,
                                 (float)el->h * 0.5f, 1.0f, el->border_color);
            else
                gfx_rect_outline((float)el->x, (float)el->y, (float)el->w, (float)el->h,
                                 1.0f, el->border_color);
        }
    }

    /* Draw Halo, Thumb Image, or Thumb Disc Knob */
    cx = (float)el->x + (float)el->w * prog;
    cy = (float)el->y + (float)el->h * 0.5f;
    if (el->halo_radius > 0 && (el->halo_color >> 24) > 0)
        tj_disc(cx, cy, (float)el->halo_radius, el->halo_color);
    if (el->thumb_tex) {
        int tw = (el->thumb_w > 0) ? el->thumb_w : el->thumb_tex->w;
        int th = (el->thumb_h > 0) ? el->thumb_h : el->thumb_tex->h;
        float tx = floorf(cx - (float)tw * 0.5f + 0.5f);
        float ty = floorf(cy - (float)th * 0.5f + 0.5f);
        gfx_blit(el->thumb_tex, tx, ty, (float)tw, (float)th, 0xFFFFFFFFu);
    } else if (el->thumb_radius > 0 && (el->thumb_color >> 24) > 0) {
        tj_disc(cx, cy, (float)el->thumb_radius, el->thumb_color);
    }
}

static void render_elem_visualizer(ThemeElement *el, float dt)
{
    float bands[AUDIO_BANDS];
    int nb, i, nbars, gap, avail_w;
    float bar_w, step_x;
    int playing = (audio_state() == AUDIO_PLAYING);

    if (el->viz_style == TVIZ_FIELD) {
        viz_render(el->x, el->y, el->w, el->h, dt,
                   audio_level(), audio_bass(), 1.0f, VIZ_STYLE_FIELD);
        return;
    }
    if (el->viz_style == TVIZ_BLOBS) {
        viz_render(el->x, el->y, el->w, el->h, dt,
                   audio_level(), audio_bass(), 1.0f, VIZ_STYLE_BLOBS);
        return;
    }
    if (el->viz_style == TVIZ_ASCII) {
        viz_render(el->x, el->y, el->w, el->h, dt,
                   audio_level(), audio_bass(), 1.0f, VIZ_STYLE_ASCII);
        return;
    }

    nb = audio_bands(bands, AUDIO_BANDS);
    if (nb < 1) {
        for (i = 0; i < AUDIO_BANDS; i++) bands[i] = 0.0f;
        nb = AUDIO_BANDS;
    }

    nbars = el->bars;
    if (nbars < 1) nbars = 16;
    if (nbars > MAX_VIZ_BARS) nbars = MAX_VIZ_BARS;

    gap = el->gap;
    if (gap * (nbars - 1) >= el->w) gap = 0;
    avail_w = el->w - gap * (nbars - 1);
    bar_w   = (float)avail_w / (float)nbars;
    if (bar_w < 1.0f) bar_w = 1.0f;
    step_x  = (nbars > 1) ? ((float)(el->w - bar_w) / (float)(nbars - 1)) : 0.0f;

    for (i = 0; i < nbars; i++) {
        float pos = (nbars > 1) ? ((float)i / (float)(nbars - 1)) * (float)(nb - 1) : 0.0f;
        int   idx = (int)pos;
        float frc = pos - (float)idx;
        float target = (idx + 1 < nb)
                       ? (bands[idx] * (1.0f - frc) + bands[idx + 1] * frc)
                       : bands[idx];
        float cur = el->bar_val[i];
        float bx, bh, by;

        if (!playing) target = 0.0f;
        if (target > 1.0f) target = 1.0f;
        if (target < 0.0f) target = 0.0f;

        if (target > cur)
            cur += (target - cur) * 0.62f;
        else
            cur -= (cur - target) * (1.0f - expf(-dt * 9.5f));
        if (cur < 0.01f) cur = 0.0f;
        el->bar_val[i] = cur;

        if (cur >= el->peak_val[i]) {
            el->peak_val[i]  = cur;
            el->peak_hold[i] = 0.18f;
        } else {
            if (el->peak_hold[i] > 0.0f) {
                el->peak_hold[i] -= dt;
            } else {
                el->peak_val[i] -= dt * 0.75f;
                if (el->peak_val[i] < cur) el->peak_val[i] = cur;
            }
        }

        bx = (float)el->x + (float)i * step_x;
        bh = cur * (float)el->h;
        if (playing && bh < 2.0f) bh = 2.0f;
        by = (float)(el->y + el->h) - bh;

        if (el->viz_style == TVIZ_WAVE) {
            float cy = (float)el->y + (float)el->h * 0.5f;
            float hh = bh * 0.5f;
            if (hh < 1.0f) hh = 1.0f;
            gfx_quad(bx, cy - hh, bar_w, hh * 2.0f, el->color);
        } else if (el->viz_style == TVIZ_SEGMENTED) {
            /* Segmented LED column: 2px high blocks with 1px horizontal spacing */
            int seg_pitch = 3;
            int seg_h     = 2;
            int total_seg = el->h / seg_pitch;
            int lit_seg   = (int)(cur * (float)total_seg + 0.5f);
            int s;
            if (playing && lit_seg < 1) lit_seg = 1;
            if (lit_seg > total_seg)    lit_seg = total_seg;
            for (s = 0; s < lit_seg; s++) {
                float sy = (float)(el->y + el->h) - (float)(s + 1) * (float)seg_pitch + 1.0f;
                gfx_quad(bx, sy, bar_w, (float)seg_h, el->color);
            }
            if (el->has_peak && el->peak_val[i] > 0.02f) {
                int p_seg = (int)(el->peak_val[i] * (float)total_seg + 0.5f);
                if (p_seg >= total_seg) p_seg = total_seg;
                if (p_seg > 0) {
                    float py = (float)(el->y + el->h) - (float)p_seg * (float)seg_pitch + 1.0f;
                    if (py < (float)el->y) py = (float)el->y;
                    gfx_quad(bx, py, bar_w, (float)seg_h, el->peak_color);
                }
            }
        } else {
            if (bh >= 1.0f)
                gfx_quad(bx, by, bar_w, bh, el->color);
            if (el->has_peak && el->peak_val[i] > 0.02f) {
                float py = (float)(el->y + el->h) - el->peak_val[i] * (float)el->h - 2.0f;
                if (py < (float)el->y) py = (float)el->y;
                gfx_quad(bx, py, bar_w, 2.0f, el->peak_color);
            }
        }
    }
}

static void render_elem_state_icon(const ThemeElement *el)
{
    Texture *t = NULL;
    AudioState st = audio_state();

    if (el->bind == BIND_SHUFFLE) {
        t = g_app.shuffle ? el->tex_playing : el->tex_stopped;
    } else if (el->bind == BIND_FAVORITE) {
        Record *r = g_app.play_rec;
        int fav = (r && g_app.np_index >= 0 && g_app.np_index < r->track_count)
                  ? favorites_contains(r->tracks[g_app.np_index].path) : 0;
        t = fav ? el->tex_playing : el->tex_stopped;
    } else {
        if (st == AUDIO_PLAYING)     t = el->tex_playing;
        else if (st == AUDIO_PAUSED) t = el->tex_paused;
        else                         t = el->tex_stopped;
    }

    if (t) {
        gfx_blit(t, (float)el->x, (float)el->y, (float)el->w, (float)el->h, 0xFFFFFFFFu);
        return;
    }

    /* Clean vector fallback if icon PNG was not supplied */
    if (el->bind == BIND_PLAYBACK) {
        unsigned int col = TH.accent;
        int x = el->x, y = el->y, w = el->w, h = el->h;
        if (st == AUDIO_PLAYING) {
            int i;
            for (i = 0; i < h; i++) {
                float d = fabsf((float)i - (float)(h - 1) * 0.5f);
                float f = 1.0f - d / ((float)(h > 1 ? h - 1 : 1) * 0.5f);
                gfx_quad((float)x, (float)(y + i), (float)w * f, 1.0f, col);
            }
        } else if (st == AUDIO_PAUSED) {
            int bw = w / 3;
            if (bw < 2) bw = 2;
            gfx_quad((float)x, (float)y, (float)bw, (float)h, col);
            gfx_quad((float)(x + w - bw), (float)y, (float)bw, (float)h, col);
        } else {
            gfx_quad((float)x, (float)y, (float)w, (float)h, TH.ink_mute);
        }
    }
}

static void put_lyric_aligned(int x, int y, int w, TextAlign align,
                              unsigned int col, const char *s)
{
    int tw;
    if (!s || !s[0]) return;
    tw = text_w(F_SM, s);

    if (tw > w) {
        text_put_clip(F_SM, x, y, col, s, w);
        return;
    }
    if (align == ALIGN_CENTER)
        text_put(F_SM, x + (w - tw) / 2, y, col, s);
    else if (align == ALIGN_RIGHT)
        text_put(F_SM, x + w - tw, y, col, s);
    else
        text_put(F_SM, x, y, col, s);
}

static int wrap_lyric_line(const char *s, int maxw, char rows[2][128])
{
    int nr = 0;
    while (*s && nr < 2) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (nr == 1) {
            snprintf(rows[nr], sizeof(rows[nr]), "%s", s);
            nr++;
            break;
        }
        {
            char line[128];
            int len = 0;
            line[0] = '\0';
            while (*s) {
                const char *we = s;
                char cand[160];
                int wl;
                while (*we && *we != ' ') we++;
                wl = (int)(we - s);
                if (len) snprintf(cand, sizeof(cand), "%s %.*s", line, wl, s);
                else     snprintf(cand, sizeof(cand), "%.*s", wl, s);
                if (len > 0 && text_w(F_SM, cand) > maxw) break;
                snprintf(line, sizeof(line), "%s", cand);
                len = (int)strlen(line);
                s = we;
                while (*s == ' ') s++;
            }
            snprintf(rows[nr], sizeof(rows[nr]), "%s", line);
            nr++;
        }
    }
    if (nr == 0) { rows[0][0] = '\0'; nr = 1; }
    return nr;
}

static void render_elem_lyrics(const ThemeElement *el)
{
#if LYRICS_ENABLED
    int line_h = font_ch(F_SM) + 2;
    int ms, active, ar, k, i, cur_y;
    char rows[2][128];

    if (el->w <= 0 || el->h <= 0) return;

    if (g_app.lyrics.count == 0) {
        if (el->empty_text[0]) {
            gfx_clip(el->x, el->y, el->w, el->h);
            put_lyric_aligned(el->x, el->y + (el->h - font_ch(F_SM)) / 2,
                              el->w, el->align, el->color, el->empty_text);
            gfx_clip_reset();
        }
        return;
    }

    ms     = (g_app.scrub_dir != 0) ? (int)g_app.scrub_ms : audio_elapsed_ms();
    active = lyrics_index_at(&g_app.lyrics, ms);
    if (active < 0) active = 0;

    gfx_clip(el->x, el->y, el->w, el->h);

    ar = wrap_lyric_line(g_app.lyrics.lines[active].text, el->w, rows);
    cur_y = el->y;
    for (k = 0; k < ar; k++) {
        if (cur_y + font_ch(F_SM) <= el->y + el->h)
            put_lyric_aligned(el->x, cur_y, el->w, el->align,
                              el->active_color, rows[k]);
        cur_y += line_h;
    }

    for (i = active + 1; i < g_app.lyrics.count && cur_y + font_ch(F_SM) <= el->y + el->h; i++) {
        int nr = wrap_lyric_line(g_app.lyrics.lines[i].text, el->w, rows);
        for (k = 0; k < nr; k++) {
            if (cur_y + font_ch(F_SM) <= el->y + el->h)
                put_lyric_aligned(el->x, cur_y, el->w, el->align,
                                  el->color, rows[k]);
            cur_y += line_h;
        }
    }

    gfx_clip_reset();
#else
    (void)el;
#endif
}

static void render_elem_page_dots(const ThemeElement *el)
{
    int active = 0;
    int i, n = (el->dot_count > 0) ? el->dot_count : 3;
    float r = (float)(el->radius > 0 ? el->radius : 3);

    if (g_app.np_view == NP_VIEW_LYRICS)   active = 1;
    else if (g_app.np_view == NP_VIEW_VIZ) active = (n >= 3) ? 2 : 1;
    else                                   active = 0;

    for (i = 0; i < n; i++) {
        float cx = (float)(el->x + i * el->gap);
        float cy = (float)el->y;
        if (i == active) {
            /* Active dot (•): subtle outer ring + solid dark core */
            tj_disc(cx, cy, r + 0.8f, el->color);
            tj_disc(cx, cy, r - 0.3f, el->active_color);
        } else {
            /* Inactive dot (o): ring in el->color with light inner hole */
            tj_disc(cx, cy, r + 0.4f, el->color);
            if (r >= 2.0f)
                tj_disc(cx, cy, r * 0.45f, RGBA(255, 255, 255, 235));
        }
    }
}

void theme_json_render_nowplaying(float dt)
{
    int i;
    char err[48];

    for (i = 0; i < g_custom.np_elem_count; i++) {
        ThemeElement *el = &g_custom.np_elems[i];

        /* View filter: hide view-specific elements when user switches pages */
        if (el->view == EVIEW_COVER  && g_app.np_view != NP_VIEW_COVER)  continue;
        if (el->view == EVIEW_LYRICS && g_app.np_view != NP_VIEW_LYRICS) continue;
        if (el->view == EVIEW_VIZ    && g_app.np_view != NP_VIEW_VIZ)    continue;

        switch (el->type) {
        case ELEM_IMAGE:
            if (el->tex && el->alpha > 0) {
                unsigned int tint = RGBA(255, 255, 255, el->alpha);
                if (el->spin_rpm > 0.0f) {
                    AudioState st = audio_state();
                    if (el->spin_when_playing) {
                        if (st == AUDIO_PLAYING)
                            el->spin_angle += (el->spin_rpm / 60.0f) * 6.2831853f * dt;
                        else if (st == AUDIO_STOPPED)
                            el->spin_angle = 0.0f;
                    } else {
                        el->spin_angle += (el->spin_rpm / 60.0f) * 6.2831853f * dt;
                    }
                    if (el->spin_angle >= 6.2831853f)
                        el->spin_angle = fmodf(el->spin_angle, 6.2831853f);

                    gfx_blit_rot(el->tex,
                                 (float)el->x + (float)el->w * 0.5f,
                                 (float)el->y + (float)el->h * 0.5f,
                                 (float)el->w, (float)el->h,
                                 el->spin_angle, tint);
                } else {
                    gfx_blit(el->tex, (float)el->x, (float)el->y,
                             (float)el->w, (float)el->h, tint);
                }
            }
            break;

        case ELEM_RECT:
            if (el->w > 0 && el->h > 0) {
                if (el->shadow) {
                    float sr = (float)(el->radius > 0 ? el->radius : 0);
                    tj_rrect((float)el->x - 1.0f, (float)el->y + 6.0f,
                             (float)el->w + 2.0f, (float)el->h + 2.0f,
                             sr > 0 ? sr + 3.0f : 0.0f, RGBA(15, 23, 42, 12));
                    tj_rrect((float)el->x, (float)el->y + 4.0f,
                             (float)el->w + 1.0f, (float)el->h + 1.0f,
                             sr > 0 ? sr + 2.0f : 0.0f, RGBA(15, 23, 42, 20));
                    tj_rrect((float)el->x, (float)el->y + 2.0f,
                             (float)el->w, (float)el->h,
                             sr > 0 ? sr + 1.0f : 0.0f, RGBA(15, 23, 42, 28));
                }
                if ((el->color >> 24) > 0) {
                    if (el->radius > 0)
                        tj_rrect((float)el->x, (float)el->y,
                                 (float)el->w, (float)el->h,
                                 (float)el->radius, el->color);
                    else
                        gfx_quad((float)el->x, (float)el->y,
                                 (float)el->w, (float)el->h, el->color);
                }
                if (el->has_border && el->border_width > 0 && (el->border_color >> 24) > 0) {
                    if (el->radius > 0)
                        tj_rrect_outline((float)el->x, (float)el->y,
                                         (float)el->w, (float)el->h,
                                         (float)el->radius,
                                         (float)el->border_width, el->border_color);
                    else
                        gfx_rect_outline((float)el->x, (float)el->y,
                                         (float)el->w, (float)el->h,
                                         (float)el->border_width, el->border_color);
                }
            }
            break;

        case ELEM_ALBUM_ART: {
            Texture *art = g_app.play_tex;
            if ((g_app.play_tex_is_placeholder || !art) && el->fallback_tex)
                art = el->fallback_tex;
            if (art) {
                if (!el->dither && el->radius > 0 && art == g_app.play_tex) {
                    int tex_r = (el->w > 0)
                                ? ((el->radius * art->w + el->w / 2) / el->w)
                                : el->radius;
                    if (tex_r < 1) tex_r = 1;
                    if (g_rounded_play_tex != art || g_rounded_play_rad != tex_r) {
                        image_apply_rounded_corners(art, tex_r);
                        g_rounded_play_tex = art;
                        g_rounded_play_rad = tex_r;
                    }
                }
                if (el->shadow) {
                    if (el->radius > 0) {
                        float sr = (float)(el->radius + 2);
                        tj_rrect((float)el->x + 5.0f, (float)el->y + 4.0f,
                                 (float)el->w + 2.0f, (float)el->h + 2.0f,
                                 sr, RGBA(0, 0, 0, 26));
                        tj_rrect((float)el->x + 3.0f, (float)el->y + 2.0f,
                                 (float)el->w + 1.0f, (float)el->h + 1.0f,
                                 sr, RGBA(0, 0, 0, 44));
                        tj_rrect((float)el->x + 1.0f, (float)el->y + 1.0f,
                                 (float)el->w, (float)el->h,
                                 sr, RGBA(0, 0, 0, 56));
                    } else {
                        /* Crisp 90-degree sleeve shadow cast onto the vinyl & background */
                        gfx_quad((float)el->x + 6.0f, (float)el->y + 5.0f,
                                 (float)el->w + 2.0f, (float)el->h + 2.0f,
                                 RGBA(0, 0, 0, 18));
                        gfx_quad((float)el->x + 4.0f, (float)el->y + 3.0f,
                                 (float)el->w + 1.0f, (float)el->h + 1.0f,
                                 RGBA(0, 0, 0, 34));
                        gfx_quad((float)el->x + 2.0f, (float)el->y + 2.0f,
                                 (float)el->w, (float)el->h,
                                 RGBA(0, 0, 0, 52));
                        gfx_quad((float)el->x + 1.0f, (float)el->y + 1.0f,
                                 (float)el->w, (float)el->h,
                                 RGBA(0, 0, 0, 68));
                    }
                }
                if (el->dither)
                    gfx_blit_nn(art, (float)el->x, (float)el->y,
                                (float)el->w, (float)el->h, 0xFFFFFFFFu);
                else
                    gfx_blit(art, (float)el->x, (float)el->y,
                             (float)el->w, (float)el->h, 0xFFFFFFFFu);
                if (el->gloss && !el->dither) {
                    int inset = (el->radius > 2) ? el->radius : 2;
                    if (el->w > inset * 2) {
                        gfx_quad((float)(el->x + inset), (float)el->y,
                                 (float)(el->w - inset * 2), 1.0f,
                                 RGBA(255, 255, 255, 42));
                        gfx_quad_grad_v((float)(el->x + inset / 2),
                                        (float)(el->y + 1),
                                        (float)(el->w - inset),
                                        (float)(el->h / 3),
                                        RGBA(255, 255, 255, 18),
                                        RGBA(255, 255, 255, 0));
                    }
                }
            }
            break;
        }

        case ELEM_TEXT:
            render_elem_text(el, dt);
            break;

        case ELEM_PROGRESS_BAR:
            render_elem_progress(el);
            break;

        case ELEM_VISUALIZER:
            render_elem_visualizer(el, dt);
            break;

        case ELEM_STATE_ICON:
            render_elem_state_icon(el);
            break;

        case ELEM_LYRICS:
            render_elem_lyrics(el);
            break;

        case ELEM_PAGE_DOTS:
            render_elem_page_dots(el);
            break;

        default:
            break;
        }
    }

    if (audio_last_error(err, sizeof(err)))
        text_put(F_SM, PAD, 4, TH.accent, err);
}
