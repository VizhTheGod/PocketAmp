#include <pspiofilemgr.h>
#include <pspctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>

#include "theme_json.h"
#include "wsz.h"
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
    ELEM_PAGE_DOTS,
    ELEM_TRACK_LIST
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
    int          circle;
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
    int          has_vis_grad;
    unsigned int vis_grad[16];
    TVizStyle    viz_style;
    float        bar_val[MAX_VIZ_BARS];
    float        peak_val[MAX_VIZ_BARS];
    float        peak_hold[MAX_VIZ_BARS];

    /* state_icon */
    IconBind     bind;
    Texture     *tex_playing;
    Texture     *tex_paused;
    Texture     *tex_stopped;

    /* lyrics & page_dots & track_list */
    unsigned int active_color;
    unsigned int sel_color;
    unsigned int dim_color;
    char         empty_text[64];
    int          dot_count;
    int          rows;
    Font         title_font;
    Font         sub_font;
    Font         num_font;
    Font         dur_font;
    int          highlight_none;
    int          heart_size;
    int          floating_notes;
    int          fade_bottom;
    int          scrollbar;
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
    int            is_wsz;
    Texture       *wsz_numbers_tex;
    Texture       *wsz_eq_tex;
    int            wsz_eq_has_window;
    int            wsz_eq_has_on_led;
    int            wsz_eq_has_sliders;
    int            wsz_eq_has_thumb;
    int            wsz_eq_has_thumb_pressed;
    unsigned int   wsz_sel_bg;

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

static char            g_themes_root[256] = "ms0:/PSP/GAME/PocketAmp/themes";
static char            g_folders[THEME_MAX_FOLDERS][64];
static char            g_folder_names[THEME_MAX_FOLDERS][64];
static int             g_folder_count = 0;

static TexCacheSlot    g_tex_pool[THEME_MAX_TEXTURES];
static int             g_tex_count = 0;
static cJSON          *g_cjson_root = NULL;

static CustomThemeData g_custom;
static int             g_json_active = 0;
static int             g_wsz_active  = 0;
static int             g_cur_screen  = 0;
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
    g_wsz_active       = 0;
    g_rounded_play_tex = NULL;
    g_rounded_play_rad = 0;
    text_set_force_win95(0);
}

static Texture *register_generated_texture(const char *tag, Texture *t)
{
    if (!t) return NULL;
    if (g_tex_count >= THEME_MAX_TEXTURES) {
        tex_free(t);
        return NULL;
    }
    snprintf(g_tex_pool[g_tex_count].rel_path,
             sizeof(g_tex_pool[g_tex_count].rel_path), "%s",
             tag ? tag : "_gen");
    g_tex_pool[g_tex_count].tex = t;
    g_tex_count++;
    return t;
}

static int is_wsz_file(const char *name)
{
    const char *dot;
    if (!name || !name[0]) return 0;
    dot = strrchr(name, '.');
    if (!dot) return 0;
    return (strcasecmp(dot, ".wsz") == 0);
}

static void format_wsz_display_name(const char *filename, char *out, int outsz)
{
    int i = 0;
    const char *dot;
    int max_len;

    if (!out || outsz <= 0) return;
    out[0] = '\0';
    if (!filename) return;

    dot = strrchr(filename, '.');
    max_len = dot ? (int)(dot - filename) : (int)strlen(filename);
    if (max_len >= outsz) max_len = outsz - 1;

    for (i = 0; i < max_len; i++) {
        char c = filename[i];
        if (c == '_') c = ' ';
        out[i] = (char)toupper((unsigned char)c);
    }
    out[i] = '\0';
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

static void probe_theme_display_name(const char *jpath, const char *folder,
                                     char *out, int outsz)
{
    SceUID fd;
    char buf[1024];
    int rd;

    if (!out || outsz <= 0) return;
    snprintf(out, (size_t)outsz, "%s", folder ? folder : "");

    fd = sceIoOpen(jpath, PSP_O_RDONLY, 0777);
    if (fd < 0) return;
    rd = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (rd <= 0) return;
    buf[rd] = '\0';

    {
        const char *p = strstr(buf, "\"name\"");
        if (p) {
            p = strchr(p + 6, ':');
            if (p) {
                p = strchr(p + 1, '"');
                if (p) {
                    int i = 0;
                    p++;
                    while (p[i] && p[i] != '"' && p[i] != '\r' && p[i] != '\n' && i < outsz - 1) {
                        out[i] = p[i];
                        i++;
                    }
                    if (i > 0) out[i] = '\0';
                }
            }
        }
    }
}

void theme_json_scan(void)
{
    SceUID dfd;
    SceIoDirent ent;

    g_folder_count = 0;
    dfd = sceIoDopen(g_themes_root);
    if (dfd < 0) {
        dfd = sceIoDopen("ms0:/PSP/GAME/2TUFFwav/themes");
        if (dfd >= 0) {
            strcpy(g_themes_root, "ms0:/PSP/GAME/2TUFFwav/themes");
        } else {
            /* Fallback relative directory check for emulators */
            dfd = sceIoDopen("themes");
            if (dfd >= 0)
                strcpy(g_themes_root, "themes");
            else
                return;
        }
    }

    memset(&ent, 0, sizeof(ent));
    while (sceIoDread(dfd, &ent) > 0) {
        if (ent.d_name[0] != '.') {
            if (FIO_S_ISDIR(ent.d_stat.st_mode)) {
                char jpath[512];
                snprintf(jpath, sizeof(jpath), "%s/%s/theme.json",
                         g_themes_root, ent.d_name);
                if (file_exists_io(jpath) && g_folder_count < THEME_MAX_FOLDERS) {
                    snprintf(g_folders[g_folder_count],
                             sizeof(g_folders[0]), "%s", ent.d_name);
                    probe_theme_display_name(jpath, ent.d_name,
                                             g_folder_names[g_folder_count],
                                             (int)sizeof(g_folder_names[0]));
                    g_folder_count++;
                }
            } else if (is_wsz_file(ent.d_name) && g_folder_count < THEME_MAX_FOLDERS) {
                snprintf(g_folders[g_folder_count],
                         sizeof(g_folders[0]), "%s", ent.d_name);
                format_wsz_display_name(ent.d_name,
                                        g_folder_names[g_folder_count],
                                        (int)sizeof(g_folder_names[0]));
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

static Font parse_font_str(const char *s, Font def_f)
{
    if (!s || !s[0]) return def_f;
    if (strcasecmp(s, "lg") == 0 || strcasecmp(s, "large") == 0 ||
        strcasecmp(s, "big") == 0 || strcasecmp(s, "bold") == 0)
        return F_LG;
    if (strcasecmp(s, "md") == 0 || strcasecmp(s, "medium") == 0 ||
        strcasecmp(s, "mid") == 0)
        return F_MD;
    if (strcasecmp(s, "sm") == 0 || strcasecmp(s, "small") == 0)
        return F_SM;
    return def_f;
}

static int parse_face_str(const char *s)
{
    if (!s || !s[0]) return -1;
    if (strcasecmp(s, "sans") == 0 ||
        strcasecmp(s, "sans-serif") == 0 ||
        strcasecmp(s, "helvetica") == 0)
        return FACE_SANS;
    if (strcasecmp(s, "mono") == 0 ||
        strcasecmp(s, "plex") == 0)
        return FACE_PLEX;
    if (strcasecmp(s, "pixel") == 0)
        return FACE_PIXEL;
    if (strcasecmp(s, "win95") == 0 ||
        strcasecmp(s, "tahoma") == 0 ||
        strcasecmp(s, "ms_sans") == 0)
        return FACE_WIN95;
    if (strcasecmp(s, "gramo") == 0 ||
        strcasecmp(s, "gramophone") == 0 ||
        strcasecmp(s, "barlow") == 0)
        return FACE_GRAMO;
    return -1;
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
            int has_dith = 0, has_r = 0, min_dim;
            dst->type   = ELEM_ALBUM_ART;
            if (dst->w <= 0) dst->w = 156;
            if (dst->h <= 0) dst->h = 156;
            dst->dither = json_bool(el, "dither", 0, &has_dith);
            if (has_dith)
                g_custom.np_album_dither = dst->dither;
            dst->circle = json_bool(el, "circle", 0, NULL);
            dst->radius = json_int(el, "radius", 0, &has_r);
            if (!has_r)
                dst->radius = json_int(el, "border_radius", 0, &has_r);
            if (!has_r)
                dst->radius = json_int(el, "corner_radius", 0, NULL);
            if (dst->radius < 0) dst->radius = 0;
            min_dim = (dst->w < dst->h) ? dst->w : dst->h;
            if (dst->circle || (dst->radius > 0 && dst->radius >= min_dim / 2)) {
                dst->circle = 1;
                dst->radius = min_dim / 2;
            }
            if (dst->radius > 0) {
                /* Scale screen radius to COVER_TEX resolution */
                int scaled_r = dst->circle
                               ? (COVER_TEX / 2)
                               : ((dst->w > 0)
                                  ? ((dst->radius * COVER_TEX + dst->w / 2) / dst->w)
                                  : dst->radius);
                if (scaled_r < 1) scaled_r = 1;
                g_custom.np_album_radius = scaled_r;
            }
            dst->shadow = json_bool(el, "shadow", (dst->radius > 0 && !dst->circle) ? 1 : 0, NULL);
            dst->gloss  = json_bool(el, "gloss",  (dst->radius > 0 && !dst->circle) ? 1 : 0, NULL);
            dst->spin_rpm          = json_float(el, "spin_rpm", 0.0f);
            dst->spin_when_playing = json_bool(el, "spin_when_playing", 1, NULL);
            dst->spin_angle        = 0.0f;
            json_str(el, "fallback", tmp_str, sizeof(tmp_str), "");
            if (tmp_str[0]) {
                dst->fallback_tex = preload_theme_texture(folder, tmp_str);
                if (dst->fallback_tex && dst->radius > 0 && !dst->dither) {
                    int fb_min = (dst->fallback_tex->w < dst->fallback_tex->h)
                                 ? dst->fallback_tex->w : dst->fallback_tex->h;
                    int fb_r = dst->circle
                               ? (fb_min / 2)
                               : ((dst->w > 0)
                                  ? ((dst->radius * dst->fallback_tex->w + dst->w / 2) / dst->w)
                                  : dst->radius);
                    image_apply_rounded_corners(dst->fallback_tex, fb_r);
                }
            }
            g_custom.np_elem_count++;
        } else if (strcasecmp(type_str, "text") == 0) {
            dst->type  = ELEM_TEXT;
            json_str(el, "content", dst->content, sizeof(dst->content), "");
            json_str(el, "font", tmp_str, sizeof(tmp_str), "sm");
            dst->font = parse_font_str(tmp_str, F_SM);
            json_str(el, "face", tmp_str, sizeof(tmp_str), "");
            dst->face_override = parse_face_str(tmp_str);
            dst->show_on_select = json_bool(el, "show_on_select", 0, NULL);
            dst->max_w = json_int(el, "max_w", 0, &dst->has_max_w);
            dst->color = json_color(el, "color", RGB(255, 255, 255), NULL);
            dst->scale = json_float(el, "scale", 1.0f);
            if (dst->scale <= 0.1f) dst->scale = 1.0f;
            if (dst->scale > 4.0f)  dst->scale = 4.0f;
            json_str(el, "align", tmp_str, sizeof(tmp_str), "left");
            dst->align  = parse_align_str(tmp_str);
            dst->scroll = json_bool(el, "scroll", 0, NULL);
            dst->shadow = json_bool(el, "shadow", 0, NULL);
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
        } else if (strcasecmp(type_str, "track_list") == 0) {
            dst->type         = ELEM_TRACK_LIST;
            if (dst->w <= 0) dst->w = 194;
            if (dst->h <= 0) dst->h = 214;
            dst->rows         = json_int(el, "rows", 7, NULL);
            if (dst->rows < 1)  dst->rows = 1;
            if (dst->rows > 16) dst->rows = 16;
            dst->color        = json_color(el, "color",        RGB(0xB5, 0xA0, 0x82), NULL);
            dst->active_color = json_color(el, "active_color", RGB(0xF7, 0xD4, 0x88), NULL);
            dst->sel_color    = json_color(el, "sel_color",    dst->active_color, NULL);
            dst->dim_color    = json_color(el, "dim_color",    RGB(0x7E, 0x6B, 0x52), NULL);
            json_str(el, "face", tmp_str, sizeof(tmp_str), "");
            dst->face_override = parse_face_str(tmp_str);
            json_str(el, "title_font", tmp_str, sizeof(tmp_str), "sm");
            dst->title_font   = parse_font_str(tmp_str, F_SM);
            json_str(el, "sub_font", tmp_str, sizeof(tmp_str), "sm");
            dst->sub_font     = parse_font_str(tmp_str, F_SM);
            json_str(el, "num_font", tmp_str, sizeof(tmp_str), "sm");
            dst->num_font     = parse_font_str(tmp_str, F_SM);
            json_str(el, "dur_font", tmp_str, sizeof(tmp_str), "sm");
            dst->dur_font     = parse_font_str(tmp_str, F_SM);
            json_str(el, "highlight", tmp_str, sizeof(tmp_str), "box");
            dst->highlight_none = (strcasecmp(tmp_str, "none") == 0);
            dst->heart_size     = json_int(el, "heart_size", 8, NULL);
            if (dst->heart_size < 6)  dst->heart_size = 6;
            if (dst->heart_size > 16) dst->heart_size = 16;
            dst->floating_notes = json_bool(el, "floating_notes", dst->highlight_none, NULL);
            dst->fade_bottom    = json_bool(el, "fade_bottom", dst->highlight_none, NULL);
            dst->scrollbar      = json_bool(el, "scrollbar", dst->highlight_none, NULL);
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

/* -------------------------------------------------------------------------
 * Full-Screen 480x272 Winamp 2.x Desktop (Main + Equalizer + Playlist)
 *   - Main Window:      (ox = 0,   oy = 0,   312 x 136) (zero gap)
 *   - Equalizer Window: (ox = 0,   oy = 136, 312 x 136) (flush, 136+136=272)
 *   - Playlist Window:  (px = 312, py = 0,   168 x 272) (flush, 312+168=480)
 * ------------------------------------------------------------------------- */

#define WSZ_MAIN_X  0
#define WSZ_MAIN_Y  0
#define WSZ_MAIN_W  312
#define WSZ_MAIN_H  136

#define WSZ_EQ_X    0
#define WSZ_EQ_Y    136
#define WSZ_EQ_W    312
#define WSZ_EQ_H    136

#define WSZ_PL_X    312
#define WSZ_PL_Y    0
#define WSZ_PL_W    168
#define WSZ_PL_H    272

#define WSZ_SX(x)   (((x) * WSZ_MAIN_W + 137) / 275)
#define WSZ_SY(y)   (((y) * WSZ_MAIN_H + 58) / 116)

static void wsz_blit_linear(WszSurface *dst, int dx, int dy, int dw, int dh,
                            const WszSurface *src, int sx, int sy, int sw, int sh)
{
    int x, y;
    if (!dst || !dst->px || !src || !src->px) return;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;

    for (y = 0; y < dh; y++) {
        int py = dy + y;
        float fy = (float)sy + (((float)y + 0.5f) * (float)sh) / (float)dh - 0.5f;
        int y0, y1, wy;
        const uint32_t *r0, *r1;
        uint32_t *drow;

        if (py < 0 || py >= dst->h) continue;
        if (fy < (float)sy) fy = (float)sy;
        y0 = (int)fy;
        wy = (int)((fy - (float)y0) * 256.0f);
        y1 = (y0 + 1 < sy + sh) ? (y0 + 1) : y0;
        if (y0 < 0) y0 = 0; else if (y0 >= src->h) y0 = src->h - 1;
        if (y1 < 0) y1 = 0; else if (y1 >= src->h) y1 = src->h - 1;

        r0 = src->px + (size_t)y0 * src->w;
        r1 = src->px + (size_t)y1 * src->w;
        drow = dst->px + (size_t)py * dst->w;

        for (x = 0; x < dw; x++) {
            int px = dx + x;
            float fx = (float)sx + (((float)x + 0.5f) * (float)sw) / (float)dw - 0.5f;
            int x0, x1, wx;
            uint32_t c00, c10, c01, c11;
            unsigned int w00, w10, w01, w11, r, g, b;

            if (px < 0 || px >= dst->w) continue;
            if (fx < (float)sx) fx = (float)sx;
            x0 = (int)fx;
            wx = (int)((fx - (float)x0) * 256.0f);
            x1 = (x0 + 1 < sx + sw) ? (x0 + 1) : x0;
            if (x0 < 0) x0 = 0; else if (x0 >= src->w) x0 = src->w - 1;
            if (x1 < 0) x1 = 0; else if (x1 >= src->w) x1 = src->w - 1;

            c00 = r0[x0]; c10 = r0[x1];
            c01 = r1[x0]; c11 = r1[x1];
            w00 = (unsigned int)(256 - wx) * (unsigned int)(256 - wy);
            w10 = (unsigned int)wx         * (unsigned int)(256 - wy);
            w01 = (unsigned int)(256 - wx) * (unsigned int)wy;
            w11 = (unsigned int)wx         * (unsigned int)wy;

            r = ((c00 & 0xFFu) * w00 + (c10 & 0xFFu) * w10 +
                 (c01 & 0xFFu) * w01 + (c11 & 0xFFu) * w11 + 32768u) >> 16;
            g = (((c00 >> 8) & 0xFFu) * w00 + (((c10 >> 8) & 0xFFu) * w10) +
                 (((c01 >> 8) & 0xFFu) * w01) + (((c11 >> 8) & 0xFFu) * w11) + 32768u) >> 16;
            b = (((c00 >> 16) & 0xFFu) * w00 + (((c10 >> 16) & 0xFFu) * w10) +
                 (((c01 >> 16) & 0xFFu) * w01) + (((c11 >> 16) & 0xFFu) * w11) + 32768u) >> 16;
            drow[px] = RGBA(r, g, b, 255);
        }
    }
}

static uint32_t dim_rgba(uint32_t col, int num, int den)
{
    unsigned int r = ((col & 0xFFu) * (unsigned int)num) / (unsigned int)den;
    unsigned int g = (((col >> 8) & 0xFFu) * (unsigned int)num) / (unsigned int)den;
    unsigned int b = (((col >> 16) & 0xFFu) * (unsigned int)num) / (unsigned int)den;
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    return RGBA(r, g, b, 255);
}

static uint32_t brighten_rgba(uint32_t col, int delta)
{
    int r = (int)(col & 0xFFu) + delta;
    int g = (int)((col >> 8) & 0xFFu) + delta;
    int b = (int)((col >> 16) & 0xFFu) + delta;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return RGBA(r, g, b, 255);
}

static int color_luma(uint32_t col)
{
    int r = (int)(col & 0xFFu);
    int g = (int)((col >> 8) & 0xFFu);
    int b = (int)((col >> 16) & 0xFFu);
    return (r * 77 + g * 150 + b * 29) >> 8;
}

static void compose_wsz_header(WszSurface *dst,
                               const WszSurface *pledit,
                               const WszSurface *titlebar,
                               const WszSurface *main_bmp,
                               uint32_t base_col)
{
    if (pledit && pledit->px && pledit->w >= 178 && pledit->h >= 20) {
        wsz_blit_nn(dst, 0,   0, 25,  20, pledit, 0,   0, 25,  20);
        wsz_tile_nn(dst, 25,  0, 165, 20, pledit, 127, 0, 25,  20);
        wsz_blit_nn(dst, 190, 0, 100, 20, pledit, 26,  0, 100, 20);
        wsz_tile_nn(dst, 290, 0, 165, 20, pledit, 127, 0, 25,  20);
        wsz_blit_nn(dst, 455, 0, 25,  20, pledit, 153, 0, 25,  20);
        return;
    }

    wsz_fill_rect(dst, 0, 0, 480, 20, dim_rgba(base_col, 3, 4));
    wsz_bevel_rect(dst, 0, 0, 480, 20,
                   brighten_rgba(base_col, 48),
                   dim_rgba(base_col, 1, 3));

    if (titlebar && titlebar->px && titlebar->w >= 275 && titlebar->h >= 14) {
        int ox = (titlebar->w >= 302) ? 27 : 0;
        wsz_blit_nn(dst, 0,   3, 25,  14, titlebar, ox + 0,   0, 25,  14);
        wsz_tile_nn(dst, 25,  3, 165, 14, titlebar, ox + 25,  0, 25,  14);
        wsz_blit_nn(dst, 190, 3, 100, 14, titlebar, ox + 87,  0, 100, 14);
        wsz_tile_nn(dst, 290, 3, 165, 14, titlebar, ox + 200, 0, 25,  14);
        wsz_blit_nn(dst, 455, 3, 25,  14, titlebar, ox + 250, 0, 25,  14);
    } else if (main_bmp && main_bmp->px && main_bmp->w >= 275 && main_bmp->h >= 14) {
        wsz_blit_nn(dst, 0,   3, 25,  14, main_bmp, 0,   0, 25,  14);
        wsz_tile_nn(dst, 25,  3, 165, 14, main_bmp, 25,  0, 25,  14);
        wsz_blit_nn(dst, 190, 3, 100, 14, main_bmp, 87,  0, 100, 14);
        wsz_tile_nn(dst, 290, 3, 165, 14, main_bmp, 200, 0, 25,  14);
        wsz_blit_nn(dst, 455, 3, 25,  14, main_bmp, 250, 0, 25,  14);
    }
}

static void compose_wsz_panel_frame(WszSurface *dst,
                                    int x, int y, int w, int h,
                                    const WszSurface *pledit,
                                    const WszSurface *main_bmp,
                                    uint32_t base_col,
                                    uint32_t inner_bg)
{
    uint32_t hi  = brighten_rgba(base_col, 58);
    uint32_t mid = dim_rgba(base_col, 4, 5);
    uint32_t lo  = dim_rgba(base_col, 1, 3);

    wsz_fill_rect(dst, x, y, w, h, mid);
    wsz_bevel_rect(dst, x, y, w, h, hi, lo);

    if (pledit && pledit->px && pledit->w >= 43 && pledit->h >= 71) {
        wsz_tile_nn(dst, x + 1,     y + 2, 4, h - 4, pledit, 0,  42, 4, 29);
        wsz_tile_nn(dst, x + w - 5, y + 2, 4, h - 4, pledit, 39, 42, 4, 29);
    } else if (main_bmp && main_bmp->px && main_bmp->w >= 275 && main_bmp->h >= 116) {
        wsz_tile_nn(dst, x + 1,     y + 2, 4, h - 4, main_bmp, 0,   20, 4, 60);
        wsz_tile_nn(dst, x + w - 5, y + 2, 4, h - 4, main_bmp, 271, 20, 4, 60);
    }

    wsz_bevel_rect(dst, x + 4, y + 4, w - 8, h - 8, lo, hi);
    wsz_bevel_rect(dst, x + 5, y + 5, w - 10, h - 10,
                   dim_rgba(lo, 1, 2), dim_rgba(hi, 3, 4));
    wsz_fill_rect(dst, x + 6, y + 6, w - 12, h - 12, inner_bg);
}

static void build_wsz_playpaus_icons(const WszSurface *playpaus,
                                     const WszPalette *pal,
                                     Texture **out_play,
                                     Texture **out_pause,
                                     Texture **out_stop)
{
    /* 1:1 original 9x9 Play / Pause / Stop icons from playpaus.bmp:
     *   - Playing: (0,  0, 9x9)
     *   - Paused:  (9,  0, 9x9)
     *   - Stopped: (18, 0, 9x9) */
    int k;
    Texture **outs[3];
    const char *tags[3] = { "_wsz_pp_play", "_wsz_pp_pause", "_wsz_pp_stop" };

    outs[0] = out_play;
    outs[1] = out_pause;
    outs[2] = out_stop;

    for (k = 0; k < 3; k++) {
        WszSurface s;
        if (!wsz_surface_create(&s, 9, 9, pal->viscolor[0])) {
            *outs[k] = NULL;
            continue;
        }
        if (playpaus && playpaus->px && playpaus->w >= 27 && playpaus->h >= 9) {
            wsz_blit_nn(&s, 0, 0, 9, 9, playpaus, k * 9, 0, 9, 9);
        } else {
            uint32_t fg = pal->pl_normal;
            if (k == 0) {
                int r;
                for (r = 0; r < 7; r++) {
                    int w = (r < 4) ? (r + 1) : (7 - r);
                    wsz_fill_rect(&s, 2, 1 + r, w, 1, fg);
                }
            } else if (k == 1) {
                wsz_fill_rect(&s, 1, 1, 2, 7, fg);
                wsz_fill_rect(&s, 5, 1, 2, 7, fg);
            } else {
                wsz_fill_rect(&s, 1, 1, 7, 7, fg);
            }
        }
        *outs[k] = register_generated_texture(tags[k], wsz_surface_to_texture(&s));
        wsz_free_surface(&s);
    }
}

static Texture *build_wsz_cbuttons_state(const WszSurface *cbuttons,
                                         uint32_t base_col,
                                         int pressed_btn_idx,
                                         const char *tag)
{
    /* 1:1 original 114x18 transport strip from cbuttons.bmp:
     *   Prev  (0,  0, 23x18)
     *   Play  (23, 0, 23x18)
     *   Pause (46, 0, 23x18)
     *   Stop  (69, 0, 23x18)
     *   Next  (92, 0, 22x18)
     * Pressed row is at y = 18..35. */
    static const int btn_x[5] = { 0, 23, 46, 69, 92 };
    static const int btn_w[5] = { 23, 23, 23, 23, 22 };
    WszSurface s;
    Texture *t;
    int i;

    if (!wsz_surface_create(&s, 114, 18, dim_rgba(base_col, 2, 3)))
        return NULL;

    if (cbuttons && cbuttons->px && cbuttons->w >= 114 && cbuttons->h >= 18) {
        int has_pressed_row = (cbuttons->h >= 36);
        for (i = 0; i < 5; i++) {
            int sy = (i == pressed_btn_idx && has_pressed_row) ? 18 : 0;
            wsz_blit_nn(&s,
                        btn_x[i], 0,
                        btn_w[i], 18,
                        cbuttons,
                        btn_x[i], sy,
                        btn_w[i], 18);
        }
    } else {
        uint32_t hi = brighten_rgba(base_col, 65);
        uint32_t lo = dim_rgba(base_col, 1, 3);
        for (i = 0; i < 5; i++) {
            int dx = btn_x[i];
            int dw = btn_w[i];
            int pressed = (i == pressed_btn_idx);
            wsz_fill_rect(&s, dx, 0, dw, 18,
                          pressed ? dim_rgba(base_col, 1, 2) : base_col);
            wsz_bevel_rect(&s, dx, 0, dw, 18, pressed ? lo : hi, pressed ? hi : lo);
        }
    }

    t = wsz_surface_to_texture(&s);
    wsz_free_surface(&s);
    return register_generated_texture(tag, t);
}

static void build_wsz_shuffle_icons(const WszSurface *shufrep,
                                    uint32_t base_col,
                                    uint32_t led_on_col,
                                    Texture **out_on,
                                    Texture **out_off)
{
    /* 1:1 original 47x15 Shuffle button from shufrep.bmp:
     *   - Shuffle OFF: (28, 0,  47x15)
     *   - Shuffle ON:  (28, 30, 47x15) */
    int k;
    Texture **outs[2];
    const char *tags[2] = { "_wsz_shuf_off", "_wsz_shuf_on" };

    outs[0] = out_off;
    outs[1] = out_on;

    for (k = 0; k < 2; k++) {
        WszSurface s;
        if (!wsz_surface_create(&s, 47, 15, base_col)) {
            *outs[k] = NULL;
            continue;
        }
        if (shufrep && shufrep->px && shufrep->w >= 74 && shufrep->h >= 45) {
            int sw = (shufrep->w >= 75) ? 47 : 46;
            int sy = (k == 1) ? 30 : 0;
            wsz_blit_nn(&s, 0, 0, sw, 15, shufrep, 28, sy, sw, 15);
        } else {
            uint32_t hi = brighten_rgba(base_col, 60);
            uint32_t lo = dim_rgba(base_col, 1, 3);
            wsz_bevel_rect(&s, 0, 0, 47, 15, k ? lo : hi, k ? hi : lo);
            wsz_fill_rect(&s, 36, 5, 6, 5, k ? led_on_col : RGBA(20, 40, 20, 255));
        }
        *outs[k] = register_generated_texture(tags[k], wsz_surface_to_texture(&s));
        wsz_free_surface(&s);
    }
}

static Texture *build_wsz_seek_thumb(const WszSurface *posbar,
                                     uint32_t base_col)
{
    /* 1:1 original 29x10 seekbar thumb from posbar.bmp (248, 0, 29x10) */
    WszSurface s;
    Texture *t;
    int i;

    if (!wsz_surface_create(&s, 29, 10, base_col))
        return NULL;

    if (posbar && posbar->px && posbar->w >= 277 && posbar->h >= 10) {
        wsz_blit_nn(&s, 0, 0, 29, 10, posbar, 248, 0, 29, 10);
        /* Support transparent color-key for #FF00FF magenta if present */
        for (i = 0; i < 29 * 10; i++) {
            uint32_t px = s.px[i];
            unsigned int r = px & 0xFFu;
            unsigned int g = (px >> 8) & 0xFFu;
            unsigned int b = (px >> 16) & 0xFFu;
            if (r >= 240u && g <= 16u && b >= 240u)
                s.px[i] = RGBA(0, 0, 0, 0);
        }
    } else {
        uint32_t hi = brighten_rgba(base_col, 70);
        uint32_t lo = dim_rgba(base_col, 1, 3);
        wsz_bevel_rect(&s, 0, 0, 29, 10, hi, lo);
        wsz_fill_rect(&s, 13, 2, 3, 6, hi);
    }

    t = wsz_surface_to_texture(&s);
    wsz_free_surface(&s);
    return register_generated_texture("_wsz_thumb", t);
}

static int surface_rect_avg_luma(const WszSurface *s, int sx, int sy, int sw, int sh,
                                 int def_luma)
{
    uint64_t sum = 0, cnt = 0;
    int x, y, x1, y1;
    if (!s || !s->px || s->w <= 0 || s->h <= 0)
        return def_luma;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    x1 = (sx + sw > s->w) ? s->w : (sx + sw);
    y1 = (sy + sh > s->h) ? s->h : (sy + sh);
    for (y = sy; y < y1; y++) {
        for (x = sx; x < x1; x++) {
            sum += (uint64_t)color_luma(s->px[y * s->w + x]);
            cnt++;
        }
    }
    return (cnt > 0) ? (int)(sum / cnt) : def_luma;
}

static uint32_t pick_wsz_text_color(const WszSurface *s, int sx, int sy, int sw, int sh,
                                    uint32_t preferred, const WszPalette *pal)
{
    int bg_luma = surface_rect_avg_luma(s, sx, sy, sw, sh, 0);
    if (abs(color_luma(preferred) - bg_luma) >= 75)
        return preferred;
    {
        int c_curr = abs(color_luma(pal->pl_current) - bg_luma);
        int c_norm = abs(color_luma(pal->pl_normal)  - bg_luma);
        uint32_t alt = (c_curr >= c_norm) ? pal->pl_current : pal->pl_normal;
        if (abs(color_luma(alt) - bg_luma) >= 75)
            return alt;
    }
    return (bg_luma > 140) ? RGBA(24, 20, 48, 255) : RGBA(255, 255, 255, 255);
}

static int surface_rect_has_content(const WszSurface *s, int sx, int sy, int sw, int sh)
{
    int x, y;
    uint32_t first;
    if (!s || !s->px || sx < 0 || sy < 0 || sx + sw > s->w || sy + sh > s->h)
        return 0;
    first = s->px[sy * s->w + sx] & 0x00FFFFFFu;
    for (y = sy; y < sy + sh; y++) {
        for (x = sx; x < sx + sw; x++) {
            if ((s->px[y * s->w + x] & 0x00FFFFFFu) != first)
                return 1;
        }
    }
    return (first != 0);
}

static void compose_wsz_main_window(WszSurface *bg,
                                    int ox, int oy,
                                    const WszSurface *main_bmp,
                                    const WszSurface *titlebar,
                                    const WszSurface *monoster,
                                    const WszSurface *volume,
                                    const WszSurface *balance,
                                    const WszSurface *shufrep,
                                    const WszSurface *posbar,
                                    const WszSurface *cbuttons,
                                    const WszPalette *pal)
{
    uint32_t base = pal->mb_avg_color;
    WszSurface win;

    if (!wsz_surface_create(&win, 275, 116, base))
        return;

    /* 1. Full 1:1 main.bmp (0, 0, 275 x 116), tolerating slightly cropped vintage sheets */
    if (main_bmp && main_bmp->px && main_bmp->w >= 260 && main_bmp->h >= 110) {
        int mw = (main_bmp->w < 275) ? main_bmp->w : 275;
        int mh = (main_bmp->h < 116) ? main_bmp->h : 116;
        wsz_blit_nn(&win, 0, 0, 275, 116, main_bmp, 0, 0, mw, mh);
    } else {
        wsz_fill_rect(&win, 0, 0, 275, 116, base);
        wsz_bevel_rect(&win, 0, 0, 275, 116,
                       brighten_rgba(base, 50), dim_rgba(base, 1, 3));
        wsz_fill_rect(&win, 10, 22, 100, 42, pal->viscolor[0]);
    }

    /* 2. Active Titlebar from titlebar.bmp (27, 0, 275 x 14) -> (0, 0, 275 x 14) */
    if (titlebar && titlebar->px && titlebar->w >= 260 && titlebar->h >= 12) {
        int tx = (titlebar->w >= 302) ? 27 : 0;
        int tw = titlebar->w - tx;
        int th = (titlebar->h < 14) ? titlebar->h : 14;
        if (tw > 275) tw = 275;
        wsz_blit_nn(&win, 0, 0, 275, 14, titlebar, tx, 0, tw, th);
    }

    /* 7. MONO (212, 41, 29x12) & STEREO (239, 41, 29x12) from monoster.bmp */
    if (monoster && monoster->px && monoster->w >= 56 && monoster->h >= 24) {
        int mw = (monoster->w >= 58) ? 29 : (monoster->w / 2);
        wsz_blit_nn(&win, 212, 41, mw, 12, monoster, mw, 12, mw, 12);
        wsz_blit_nn(&win, 239, 41, mw, 12, monoster, 0,  0,  mw, 12);
    }

    /* 8. Volume (107, 57, 68x13) & Balance (177, 57, 38x13) */
    if (volume && volume->px && volume->w >= 68 && volume->h >= 13) {
        int vy = 0;
        if (volume->h >= 433)      vy = 405;
        else if (volume->h >= 420) vy = 405;
        else if (volume->h >= 28)  vy = ((volume->h - 13) / 15) * 15;
        wsz_blit_nn(&win, 107, 57, 68, 13, volume, 0, vy, 68, 13);
        if (volume->h >= 433) {
            int vtx = (volume->w >= 29) ? 15 : 0;
            wsz_blit_nn(&win, 107 + 51, 58, 14, 11, volume, vtx, 422, 14, 11);
        }
    }
    if (balance && balance->px && balance->w >= 38 && balance->h >= 13) {
        int bx = (balance->w >= 47) ? 9 : 0;
        wsz_blit_nn(&win, 177, 57, 38, 13, balance, bx, 0, 38, 13);
        if (balance->h >= 433) {
            int btx = (balance->w >= 29) ? 15 : 0;
            wsz_blit_nn(&win, 177 + 12, 58, 14, 11, balance, btx, 422, 14, 11);
        } else if (volume && volume->px && volume->h >= 433) {
            int vtx = (volume->w >= 29) ? 15 : 0;
            wsz_blit_nn(&win, 177 + 12, 58, 14, 11, volume, vtx, 422, 14, 11);
        }
    } else if (volume && volume->px && volume->w >= 68 && volume->h >= 13) {
        wsz_blit_nn(&win, 177, 57, 38, 13, volume, 15, 0, 38, 13);
        if (volume->h >= 433) {
            int vtx = (volume->w >= 29) ? 15 : 0;
            wsz_blit_nn(&win, 177 + 12, 58, 14, 11, volume, vtx, 422, 14, 11);
        }
    }

    /* 9. Small EQ (219, 58, 23x12) and PL (242, 58, 23x12) buttons from shufrep.bmp */
    if (shufrep && shufrep->px && shufrep->w >= 46 && shufrep->h >= 73) {
        int eq_sy = (shufrep->h >= 85) ? 73 : 61;
        wsz_blit_nn(&win, 219, 58, 23, 12, shufrep, 0,  eq_sy, 23, 12);
        wsz_blit_nn(&win, 242, 58, 23, 12, shufrep, 23, eq_sy, 23, 12);
    }

    /* 10. Seekbar trough (16, 72, 248x10): keep main.bmp artwork intact when main_bmp exists;
     *     only blit posbar.bmp trough if main_bmp is missing. */
    if (!(main_bmp && main_bmp->px && main_bmp->w >= 260 && main_bmp->h >= 110)) {
        if (posbar && posbar->px && posbar->w >= 248 && posbar->h >= 10) {
            if (surface_rect_has_content(posbar, 0, 0, 248, 10))
                wsz_blit_nn(&win, 16, 72, 248, 10, posbar, 0, 0, 248, 10);
        }
    }

    /* 11. Eject button (136, 89, 22x16) from cbuttons.bmp (114, 0, 22x16) */
    if (cbuttons && cbuttons->px && cbuttons->w >= 136 && cbuttons->h >= 16) {
        wsz_blit_nn(&win, 136, 89, 22, 16, cbuttons, 114, 0, 22, 16);
    }

    /* 12. REPEAT button (210, 89, 28x15) from shufrep.bmp (0, 30, 28x15 or 0, 0, 28x15) */
    if (shufrep && shufrep->px && shufrep->w >= 28 && shufrep->h >= 15) {
        int r_sy = (shufrep->h >= 45) ? 30 : 0;
        wsz_blit_nn(&win, 210, 89, 28, 15, shufrep, 0, r_sy, 28, 15);
    }

    wsz_blit_linear(bg, ox, oy, WSZ_MAIN_W, WSZ_MAIN_H, &win, 0, 0, 275, 116);
    wsz_free_surface(&win);
}

static void compose_wsz_eq_window(WszSurface *bg,
                                  int ox, int oy,
                                  const WszSurface *eqmain,
                                  const WszSurface *pledit,
                                  const WszSurface *main_bmp,
                                  const WszPalette *pal,
                                  int *out_has_eq_bmp)
{
    WszSurface win;

    if (out_has_eq_bmp) *out_has_eq_bmp = 0;

    if (eqmain && eqmain->px && eqmain->w >= 260 && eqmain->h >= 110) {
        int ew = (eqmain->w < 275) ? eqmain->w : 275;
        int eh = (eqmain->h < 116) ? eqmain->h : 116;
        if (!wsz_surface_create(&win, 275, 116, pal->mb_avg_color))
            return;
        if (out_has_eq_bmp) *out_has_eq_bmp = 1;

        /* 1. Base EQ window (0, 0, 275 x 116), clamped for vintage sheets */
        wsz_blit_nn(&win, 0, 0, 275, 116, eqmain, 0, 0, ew, eh);

        /* 2. Active EQ titlebar at (0, 134, 275 x 14) pasted over (0, 0, 275 x 14) */
        if (eqmain->h >= 148 && surface_rect_has_content(eqmain, 0, 134, ew, 14)) {
            wsz_blit_nn(&win, 0, 0, 275, 14, eqmain, 0, 134, ew, 14);
        }

        /* 3. Static AUTO button at (40, 18, 32x12); ON LED and all 11 sliders are drawn live */
        if (eqmain->h >= 131) {
            int auto_sx = (eqmain->w >= 127 && surface_rect_has_content(eqmain, 95, 119, 32, 12)) ? 95 : 36;
            if (eqmain->w >= auto_sx + 32 && surface_rect_has_content(eqmain, auto_sx, 119, 32, 12))
                wsz_blit_nn(&win, 40, 18, 32, 12, eqmain, auto_sx, 119, 32, 12);
        }

        wsz_blit_linear(bg, ox, oy, WSZ_EQ_W, WSZ_EQ_H, &win, 0, 0, 275, 116);
        wsz_free_surface(&win);
        return;
    }

    /* Fallback when eqmain.bmp is absent: build a 312x136 frame at (0, 136) */
    compose_wsz_panel_frame(bg, ox, oy, WSZ_EQ_W, WSZ_EQ_H,
                            pledit, main_bmp, pal->mb_avg_color, pal->viscolor[0]);
}

/* Pack eqmain.bmp dynamic sprites (y=119..292, x=0..223) into a compact 224x174
 * (256x256 POT = 256 KB) texture so sliders and ON LED animate live at 60fps. */
static Texture *build_wsz_eq_sprites(const WszSurface *eqmain,
                                     int *out_has_on_led,
                                     int *out_has_sliders,
                                     int *out_has_thumb,
                                     int *out_has_thumb_pressed)
{
    WszSurface spr;
    Texture *t;
    int cw, ch;

    if (out_has_on_led)        *out_has_on_led = 0;
    if (out_has_sliders)       *out_has_sliders = 0;
    if (out_has_thumb)         *out_has_thumb = 0;
    if (out_has_thumb_pressed) *out_has_thumb_pressed = 0;

    if (!eqmain || !eqmain->px || eqmain->w < 100 || eqmain->h < 131)
        return NULL;

    if (!wsz_surface_create(&spr, 224, 174, RGBA(0, 0, 0, 0)))
        return NULL;

    cw = (eqmain->w < 224) ? eqmain->w : 224;
    ch = eqmain->h - 119;
    if (ch > 174) ch = 174;
    if (ch > 0)
        wsz_blit_nn(&spr, 0, 0, cw, ch, eqmain, 0, 119, cw, ch);

    if (out_has_on_led && eqmain->w >= 95 && eqmain->h >= 131 &&
        surface_rect_has_content(eqmain, 10, 119, 26, 12) &&
        surface_rect_has_content(eqmain, 69, 119, 26, 12))
        *out_has_on_led = 1;

    if (out_has_sliders && eqmain->w >= 222 && eqmain->h >= 292 &&
        surface_rect_has_content(eqmain, 13, 164, 14, 63))
        *out_has_sliders = 1;

    if (out_has_thumb && eqmain->w >= 11 && eqmain->h >= 175 &&
        surface_rect_has_content(eqmain, 0, 164, 11, 11))
        *out_has_thumb = 1;

    if (out_has_thumb_pressed && eqmain->w >= 11 && eqmain->h >= 187 &&
        surface_rect_has_content(eqmain, 0, 176, 11, 11))
        *out_has_thumb_pressed = 1;

    t = wsz_surface_to_texture(&spr);
    wsz_free_surface(&spr);
    return register_generated_texture("_wsz_eq_spr", t);
}

static void compose_wsz_playlist_window(WszSurface *bg,
                                        int px, int py, int pw, int ph,
                                        const WszSurface *pledit,
                                        const WszSurface *titlebar,
                                        const WszSurface *main_bmp,
                                        const WszPalette *pal)
{
    uint32_t base = pal->mb_avg_color;

    if (pledit && pledit->px && pledit->w >= 178 && pledit->h >= 110) {
        int r_bw = (pledit->w >= 51) ? 20 : 12;
        int r_sx = 31;
        int body_h = ph - 20 - 38; /* 272 - 58 = 214 */
        int left_bot_w   = (pw >= 150) ? 100 : (pw / 2);
        int right_bot_w  = (pw >= 150) ? 50  : (pw - left_bot_w);
        int mid_bot_w    = pw - left_bot_w - right_bot_w; /* 18 when pw == 168 */
        int right_bot_sx = (pledit->w >= 275) ? (275 - right_bot_w) : (pledit->w - right_bot_w);
        int fill_sx      = (pledit->w >= 204) ? 179 : 126;
        int fill_sy      = (pledit->w >= 204) ? 0   : 72;
        int mid_x = (pw - 100) / 2; /* 34 */
        int tile_l = mid_x - 25;    /* 9 */
        int tile_r = pw - 25 - (mid_x + 100); /* 9 */

        /* 1. Top Titlebar (h = 20):
         *    Left corner (0,0, 25x20), Tiled middle (127,0, 25x20),
         *    Center logo (26,0, 100x20), Right corner (153,0, 25x20) */
        wsz_blit_nn(bg, px,               py, 25,     20, pledit, 0,   0, 25,  20);
        if (tile_l > 0)
            wsz_tile_nn(bg, px + 25,      py, tile_l, 20, pledit, 127, 0, 25,  20);
        wsz_blit_nn(bg, px + mid_x,       py, 100,    20, pledit, 26,  0, 100, 20);
        if (tile_r > 0)
            wsz_tile_nn(bg, px + mid_x + 100, py, tile_r, 20, pledit, 127, 0, 25, 20);
        wsz_blit_nn(bg, px + pw - 25,     py, 25,     20, pledit, 153, 0, 25,  20);

        /* 2. Inner Playlist Background (NormalBG from pledit.txt) */
        wsz_fill_rect(bg, px + 12, py + 20, pw - 12 - r_bw, body_h, pal->pl_normal_bg);

        /* 3. Left Border (0, 42, 12x29) & Right Border (31, 42, 20x29) tiled y = 20..234 */
        wsz_tile_nn(bg, px,             py + 20, 12,   body_h, pledit, 0,    42, 12,   29);
        wsz_tile_nn(bg, px + pw - r_bw, py + 20, r_bw, body_h, pledit, r_sx, 42, r_bw, 29);

        /* 4. Bottom Control Bar (h = 38, at y = 234..272):
         *    Left (0, 72, 100x38: ADD/REM/SEL), Middle filler (179, 0, 25x38),
         *    Right (225, 72, 50x38: LIST + resize corner) */
        wsz_blit_nn(bg, px,                    py + ph - 38, left_bot_w,  38,
                    pledit, 0,                 72, left_bot_w,  38);
        if (mid_bot_w > 0)
            wsz_tile_nn(bg, px + left_bot_w,   py + ph - 38, mid_bot_w,   38,
                        pledit, fill_sx,       fill_sy, 25, 38);
        wsz_blit_nn(bg, px + pw - right_bot_w, py + ph - 38, right_bot_w, 38,
                    pledit, right_bot_sx,      72, right_bot_w, 38);
        return;
    }

    /* Fallback if pledit.bmp is missing: slice frame from titlebar.bmp + main.bmp */
    compose_wsz_panel_frame(bg, px, py, pw, ph, pledit, main_bmp, base, pal->pl_normal_bg);
    if (titlebar && titlebar->px && titlebar->w >= 275 && titlebar->h >= 14) {
        int ox = (titlebar->w >= 302) ? 27 : 0;
        int mid_x = (pw - 100) / 2;
        wsz_blit_nn(bg, px,           py, 25,  14, titlebar, ox + 0,   0, 25,  14);
        wsz_tile_nn(bg, px + 25,      py, 9,   14, titlebar, ox + 25,  0, 25,  14);
        wsz_blit_nn(bg, px + mid_x,   py, 100, 14, titlebar, ox + 87,  0, 100, 14);
        wsz_tile_nn(bg, px + 134,     py, 9,   14, titlebar, ox + 200, 0, 25,  14);
        wsz_blit_nn(bg, px + pw - 25, py, 25,  14, titlebar, ox + 250, 0, 25,  14);
    }
}

static Texture *build_wsz_nowplaying_bg(const WszSurface *main_bmp,
                                        const WszSurface *titlebar,
                                        const WszSurface *eqmain,
                                        const WszSurface *pledit,
                                        const WszSurface *posbar,
                                        const WszSurface *monoster,
                                        const WszSurface *volume,
                                        const WszSurface *balance,
                                        const WszSurface *shufrep,
                                        const WszSurface *cbuttons,
                                        const WszPalette *pal,
                                        int *out_has_eq_bmp)
{
    WszSurface bg;
    Texture *t;
    uint32_t desk_col = dim_rgba(pal->mb_avg_color, 1, 3);

    if (!wsz_surface_create(&bg, SCR_W, SCR_H, desk_col))
        return NULL;

    /* 1. Left Top: Winamp Main Window (ox = 3, oy = 20, 275 x 116) @ 1:1 */
    compose_wsz_main_window(&bg, WSZ_MAIN_X, WSZ_MAIN_Y,
                            main_bmp, titlebar, monoster, volume, balance,
                            shufrep, posbar, cbuttons, pal);

    /* 2. Left Bottom: Winamp Equalizer Window (ox = 3, oy = 136, 275 x 116) @ 1:1 FLUSH */
    compose_wsz_eq_window(&bg, WSZ_EQ_X, WSZ_EQ_Y,
                          eqmain, pledit, main_bmp, pal, out_has_eq_bmp);

    /* 3. Right Column: Winamp Playlist Editor (px = 280, py = 20, 197 x 232) @ 1:1 */
    compose_wsz_playlist_window(&bg, WSZ_PL_X, WSZ_PL_Y, WSZ_PL_W, WSZ_PL_H,
                                pledit, titlebar, main_bmp, pal);

    t = wsz_surface_to_texture(&bg);
    wsz_free_surface(&bg);
    return register_generated_texture("_wsz_np_bg", t);
}

static Texture *build_wsz_library_bg(const WszSurface *main_bmp,
                                     const WszSurface *titlebar,
                                     const WszSurface *pledit,
                                     const WszPalette *pal)
{
    WszSurface bg;
    Texture *t;
    uint32_t base = pal->mb_avg_color;

    if (!wsz_surface_create(&bg, SCR_W, SCR_H, pal->pl_normal_bg))
        return NULL;

    compose_wsz_header(&bg, pledit, titlebar, main_bmp, base);
    compose_wsz_panel_frame(&bg, 0, 20, SCR_W, SCR_H - 20,
                            pledit, main_bmp, base, pal->pl_normal_bg);
    if (main_bmp && main_bmp->px && main_bmp->w >= 260 && main_bmp->h >= 110) {
        wsz_tile_nn(&bg, 6, 26, SCR_W - 12, SCR_H - 32, main_bmp, 8, 20, 120, 68);
        wsz_fill_rect(&bg, 6, 26, SCR_W - 12, SCR_H - 32,
                      (pal->pl_normal_bg & 0x00FFFFFFu) | (218u << 24));
    }

    if (pledit && pledit->px && pledit->w >= 275 && pledit->h >= 72) {
        wsz_blit_nn(&bg, 0,   SCR_H - 20, 125, 20, pledit, 0,   72, 125, 20);
        wsz_tile_nn(&bg, 125, SCR_H - 20, 205, 20, pledit, 179, 0,  25,  20);
        wsz_blit_nn(&bg, 330, SCR_H - 20, 150, 20, pledit, 126, 72, 150, 20);
        wsz_fill_rect(&bg, 0, SCR_H - 20, SCR_W, 20, RGBA(0, 0, 0, 120));
    }

    t = wsz_surface_to_texture(&bg);
    wsz_free_surface(&bg);
    return register_generated_texture("_wsz_lib_bg", t);
}

static ThemeElement *wsz_push_elem(ElemType type, ElemView view,
                                   int x, int y, int w, int h)
{
    ThemeElement *el;
    if (g_custom.np_elem_count >= THEME_MAX_ELEMENTS)
        return NULL;
    el = &g_custom.np_elems[g_custom.np_elem_count++];
    memset(el, 0, sizeof(*el));
    el->type          = type;
    el->view          = view;
    el->x             = x;
    el->y             = y;
    el->w             = w;
    el->h             = h;
    el->scale         = 1.0f;
    el->face_override = FACE_WIN95;
    return el;
}

static ThemeElement *wsz_add_text_elem_scaled(ElemView view, int x, int y, int max_w,
                                              Font font, float scale, TextAlign align,
                                              uint32_t col, int scroll, const char *content)
{
    ThemeElement *el = wsz_push_elem(ELEM_TEXT, view, x, y, max_w, font_ch(font));
    if (!el) return NULL;
    strncpy(el->content, content, sizeof(el->content) - 1);
    el->font          = font;
    el->face_override = FACE_WIN95;
    el->has_max_w     = (max_w > 0);
    el->max_w         = max_w;
    el->color         = col;
    el->scale         = scale;
    el->align         = align;
    el->scroll        = scroll;
    el->shadow        = 0;
    return el;
}

static void apply_wsz_screen_palette(ThemeScreenCfg *cfg,
                                     const WszPalette *pal,
                                     Texture *bg_tex)
{
    uint32_t norm = pal->pl_normal;
    uint32_t curr = pal->pl_current;
    uint32_t nbg  = pal->pl_normal_bg;
    uint32_t sbg  = pal->pl_selected_bg;

    if (abs(color_luma(norm) - color_luma(nbg)) < 60)
        norm = (color_luma(nbg) < 128) ? RGBA(0, 255, 0, 255) : RGBA(16, 24, 32, 255);
    if (abs(color_luma(curr) - color_luma(nbg)) < 60)
        curr = (color_luma(nbg) < 128) ? RGBA(255, 255, 255, 255) : RGBA(0, 0, 128, 255);
    if (abs(color_luma(curr) - color_luma(sbg)) < 50)
        sbg = (color_luma(curr) > 128) ? RGBA(0, 0, 160, 255) : RGBA(200, 220, 255, 255);

    cfg->present                = 1;
    cfg->bg_color               = nbg;
    cfg->bg_tex                 = bg_tex;
    cfg->dither_covers          = 0;
    cfg->mapped_theme.bg        = nbg;
    cfg->mapped_theme.cover_bg  = nbg;
    cfg->mapped_theme.panel     = dim_rgba(pal->mb_avg_color, 2, 3);
    cfg->mapped_theme.ink       = curr;
    cfg->mapped_theme.ink_dim   = norm;
    cfg->mapped_theme.ink_mute  = dim_rgba(norm, 3, 4);
    cfg->mapped_theme.rule      = brighten_rgba(pal->mb_avg_color, 35);
    cfg->mapped_theme.accent    = norm;
    cfg->mapped_theme.accent_ink = nbg;
    cfg->mapped_theme.sel_fill  = sbg;
    cfg->mapped_theme.sel_ink   = curr;
    cfg->mapped_theme.meter_on  = norm;
    cfg->mapped_theme.meter_off = dim_rgba(pal->mb_avg_color, 1, 2);
    cfg->mapped_theme.cover_ink = norm;
    cfg->mapped_theme.grid      = RGBA(0, 0, 0, 0);
    cfg->has_header_bg          = 0;
    cfg->has_header_text        = 1;
    cfg->header_text            = curr;
}

static int theme_wsz_load(const char *wsz_name, int is_hot_reload)
{
    char wsz_path[512];
    const Theme *base_th = &THEME_TABLE[1];
    WszArchive *arc;
    WszSurface main_bmp = {0}, titlebar = {0}, eqmain = {0}, pledit = {0};
    WszSurface cbuttons = {0}, posbar = {0}, monoster = {0};
    WszSurface playpaus = {0}, shufrep = {0}, volume = {0}, balance = {0};
    WszSurface numbers  = {0};
    WszPalette pal;
    Texture *np_bg, *lib_bg, *thumb_tex, *numbers_tex = NULL, *eq_tex = NULL;
    Texture *pp_play = NULL, *pp_pause = NULL, *pp_stop = NULL;
    Texture *cb_play = NULL, *cb_pause = NULL, *cb_stop = NULL;
    Texture *shuf_on = NULL, *shuf_off = NULL;
    ThemeElement *el;
    uint32_t marquee_col, kbps_col, khz_col;
    int has_eq_bmp = 0;
    int eq_has_on = 0, eq_has_sliders = 0, eq_has_thumb = 0, eq_has_thumb_pr = 0;
    int ox = WSZ_MAIN_X;
    int oy = WSZ_MAIN_Y;
    int i;

    snprintf(wsz_path, sizeof(wsz_path), "%s/%s", g_themes_root, wsz_name);
    arc = wsz_archive_open(wsz_path);
    if (!arc) {
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
        theme_json_set_toast("WSZ NOT FOUND -> DEFAULT", 1);
        return -1;
    }

    /* Extract and decode Winamp 2.x sheets from the single open archive (by stem) */
    wsz_archive_load_image(arc, "main",     &main_bmp);
    wsz_archive_load_image(arc, "titlebar", &titlebar);
    wsz_archive_load_image(arc, "eqmain",   &eqmain);
    wsz_archive_load_image(arc, "pledit",   &pledit);
    wsz_archive_load_image(arc, "cbuttons", &cbuttons);
    wsz_archive_load_image(arc, "posbar",   &posbar);
    wsz_archive_load_image(arc, "monoster", &monoster);
    wsz_archive_load_image(arc, "playpaus", &playpaus);
    wsz_archive_load_image(arc, "shufrep",  &shufrep);
    wsz_archive_load_image(arc, "volume",   &volume);
    wsz_archive_load_image(arc, "balance",  &balance);
    if (!wsz_archive_load_image(arc, "numbers", &numbers))
        wsz_archive_load_image(arc, "nums_ex", &numbers);

    if (!main_bmp.px && !cbuttons.px && !pledit.px && !titlebar.px) {
        wsz_archive_close(arc);
        wsz_free_surface(&main_bmp);
        wsz_free_surface(&titlebar);
        wsz_free_surface(&eqmain);
        wsz_free_surface(&pledit);
        wsz_free_surface(&cbuttons);
        wsz_free_surface(&posbar);
        wsz_free_surface(&monoster);
        wsz_free_surface(&playpaus);
        wsz_free_surface(&shufrep);
        wsz_free_surface(&volume);
        wsz_free_surface(&balance);
        wsz_free_surface(&numbers);
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
        theme_json_set_toast("INVALID WSZ SKIN -> DEFAULT", 1);
        return -1;
    }

    /* Load viscolor.txt, pledit.txt & text image color, then close archive */
    wsz_archive_load_palette(arc, &main_bmp, &pal);
    wsz_archive_close(arc);

    /* Ensure >= 75 luminance contrast for Marquee, kbps & kHz */
    marquee_col = pick_wsz_text_color(&main_bmp, 111, 24, 152, 13, pal.text_color, &pal);
    kbps_col    = pick_wsz_text_color(&main_bmp, 111, 42, 24,  10, pal.text_color, &pal);
    khz_col     = pick_wsz_text_color(&main_bmp, 156, 42, 18,  10, pal.text_color, &pal);

    /* Composite 1:1 480x272 3-window desktop (Main + EQ + Playlist) */
    np_bg     = build_wsz_nowplaying_bg(&main_bmp, &titlebar, &eqmain, &pledit,
                                        &posbar, &monoster, &volume, &balance,
                                        &shufrep, &cbuttons, &pal, &has_eq_bmp);
    lib_bg    = build_wsz_library_bg(&main_bmp, &titlebar, &pledit, &pal);
    thumb_tex = build_wsz_seek_thumb(&posbar, pal.mb_avg_color);

    if (has_eq_bmp) {
        eq_tex = build_wsz_eq_sprites(&eqmain, &eq_has_on, &eq_has_sliders,
                                      &eq_has_thumb, &eq_has_thumb_pr);
    }

    if (numbers.px && numbers.w >= 85 && numbers.h >= 11) {
        numbers_tex = register_generated_texture("_wsz_numbers",
                                                 wsz_surface_to_texture(&numbers));
    }

    build_wsz_playpaus_icons(&playpaus, &pal, &pp_play, &pp_pause, &pp_stop);

    cb_play  = build_wsz_cbuttons_state(&cbuttons, pal.mb_avg_color, 1, "_wsz_cb_play");
    cb_pause = build_wsz_cbuttons_state(&cbuttons, pal.mb_avg_color, 2, "_wsz_cb_pause");
    cb_stop  = build_wsz_cbuttons_state(&cbuttons, pal.mb_avg_color, 3, "_wsz_cb_stop");

    build_wsz_shuffle_icons(&shufrep, pal.mb_avg_color, pal.pl_normal,
                            &shuf_on, &shuf_off);

    /* Free all temporary BMP surfaces immediately to keep PSP-1000 RAM clean */
    wsz_free_surface(&main_bmp);
    wsz_free_surface(&titlebar);
    wsz_free_surface(&eqmain);
    wsz_free_surface(&pledit);
    wsz_free_surface(&cbuttons);
    wsz_free_surface(&posbar);
    wsz_free_surface(&monoster);
    wsz_free_surface(&playpaus);
    wsz_free_surface(&shufrep);
    wsz_free_surface(&volume);
    wsz_free_surface(&balance);
    wsz_free_surface(&numbers);

    /* Populate CustomThemeData metadata and per-screen palettes */
    strncpy(g_custom.folder, wsz_name, sizeof(g_custom.folder) - 1);
    g_custom.folder[sizeof(g_custom.folder) - 1] = '\0';
    format_wsz_display_name(wsz_name, g_custom.name, (int)sizeof(g_custom.name));
    strcpy(g_custom.author, "Winamp Classic");
    strcpy(g_custom.version, "2.x");
    g_custom.is_wsz                   = 1;
    g_custom.wsz_numbers_tex          = numbers_tex;
    g_custom.wsz_eq_tex               = eq_tex;
    g_custom.wsz_eq_has_window        = has_eq_bmp;
    g_custom.wsz_eq_has_on_led        = eq_has_on;
    g_custom.wsz_eq_has_sliders       = eq_has_sliders;
    g_custom.wsz_eq_has_thumb         = eq_has_thumb;
    g_custom.wsz_eq_has_thumb_pressed = eq_has_thumb_pr;
    g_custom.wsz_sel_bg               = pal.pl_selected_bg;

    init_screen_cfg_defaults(&g_custom.lib_cfg, base_th, g_custom.name);
    init_screen_cfg_defaults(&g_custom.rec_cfg, base_th, g_custom.name);
    init_screen_cfg_defaults(&g_custom.np_cfg,  base_th, g_custom.name);

    apply_wsz_screen_palette(&g_custom.lib_cfg, &pal, lib_bg);
    apply_wsz_screen_palette(&g_custom.rec_cfg, &pal, lib_bg);
    apply_wsz_screen_palette(&g_custom.np_cfg,  &pal, np_bg);

    g_custom.np_album_dither = 0;
    g_custom.np_album_radius = 0;
    g_custom.np_elem_count   = 0;

    /* ---------------------------------------------------------------------
     * Scaled Winamp 2.x Main Window Interactive Elements (312x136 at ox=0, oy=0)
     * --------------------------------------------------------------------- */

    /* 3. Play / Pause / Stop Icon (playpaus.bmp) at (24, 28, 9x9) */
    el = wsz_push_elem(ELEM_STATE_ICON, EVIEW_ALL,
                       ox + WSZ_SX(24), oy + WSZ_SY(28), WSZ_SX(9), WSZ_SY(9));
    if (el) {
        el->bind        = BIND_PLAYBACK;
        el->tex_playing = pp_play;
        el->tex_paused  = pp_pause;
        el->tex_stopped = pp_stop;
    }

    /* 4. Fallback Digital Clock text if numbers.bmp / nums_ex.bmp is missing */
    if (!numbers_tex) {
        wsz_add_text_elem_scaled(EVIEW_ALL,
                                 ox + WSZ_SX(48), oy + WSZ_SY(26), WSZ_SX(54),
                                 F_SM, 1.0f, ALIGN_LEFT, marquee_col, 0, "{elapsed}");
    }

    /* 5. Original 76x16 Visualizer Box at (24, 43, 76x16) */
    el = wsz_push_elem(ELEM_VISUALIZER, EVIEW_ALL,
                       ox + WSZ_SX(24), oy + WSZ_SY(43), WSZ_SX(76), WSZ_SY(16));
    if (el) {
        el->bars         = 16;
        el->gap          = 1;
        el->viz_style    = TVIZ_SEGMENTED;
        el->color        = pal.viscolor[10];
        el->peak_color   = pal.viscolor[23];
        el->has_peak     = 1;
        el->has_vis_grad = 1;
        for (i = 0; i < 16; i++)
            el->vis_grad[i] = pal.viscolor[2 + i];
    }

    /* 6. Song Title Marquee (111, 25, max_w = 152) + kbps (111, 42) + kHz (156, 42) */
    el = wsz_add_text_elem_scaled(EVIEW_ALL,
                                  ox + WSZ_SX(111), oy + WSZ_SY(25), WSZ_SX(152),
                                  F_MD, 1.0f, ALIGN_LEFT, marquee_col, 1,
                                  "{track}. {artist} - {title}");
    if (el) el->shadow = 0;
    el = wsz_add_text_elem_scaled(EVIEW_ALL,
                                  ox + WSZ_SX(111), oy + WSZ_SY(42), WSZ_SX(24),
                                  F_MD, 1.0f, ALIGN_LEFT, kbps_col, 0,
                                  "{bitrate}");
    if (el) el->shadow = 0;
    el = wsz_add_text_elem_scaled(EVIEW_ALL,
                                  ox + WSZ_SX(156), oy + WSZ_SY(42), WSZ_SX(18),
                                  F_MD, 1.0f, ALIGN_LEFT, khz_col, 0,
                                  "{khz}");
    if (el) el->shadow = 0;

    /* 10. Seekbar (posbar.bmp) at (16, 72, w = 248, h = 10) with 29x10 thumb */
    el = wsz_push_elem(ELEM_PROGRESS_BAR, EVIEW_ALL,
                       ox + WSZ_SX(16), oy + WSZ_SY(72), WSZ_SX(248), WSZ_SY(10));
    if (el) {
        el->track_only = 1;
        el->bg_color   = RGBA(0, 0, 0, 0);
        el->fill_color = RGBA(0, 0, 0, 0);
        el->thumb_tex  = thumb_tex;
        el->thumb_w    = WSZ_SX(29);
        el->thumb_h    = WSZ_SY(10);
    }

    /* 11. 5 Transport Buttons (cbuttons.bmp) at (16, 88, 114x18) */
    el = wsz_push_elem(ELEM_STATE_ICON, EVIEW_ALL,
                       ox + WSZ_SX(16), oy + WSZ_SY(88), WSZ_SX(114), WSZ_SY(18));
    if (el) {
        el->bind        = BIND_PLAYBACK;
        el->tex_playing = cb_play;
        el->tex_paused  = cb_pause;
        el->tex_stopped = cb_stop;
    }

    /* 12. SHUFFLE button (shufrep.bmp) at (164, 89, 47x15) */
    el = wsz_push_elem(ELEM_STATE_ICON, EVIEW_ALL,
                       ox + WSZ_SX(164), oy + WSZ_SY(89), WSZ_SX(47), WSZ_SY(15));
    if (el) {
        el->bind        = BIND_SHUFFLE;
        el->tex_playing = shuf_on;
        el->tex_stopped = shuf_off;
    }

    /* Fallback large Spectrum Analyzer in Equalizer slot if eqmain.bmp was absent */
    if (!has_eq_bmp) {
        el = wsz_push_elem(ELEM_VISUALIZER, EVIEW_ALL,
                           WSZ_EQ_X + 12, WSZ_EQ_Y + 16, WSZ_EQ_W - 24, WSZ_EQ_H - 30);
        if (el) {
            el->bars         = 24;
            el->gap          = 2;
            el->viz_style    = TVIZ_SEGMENTED;
            el->color        = pal.viscolor[10];
            el->peak_color   = pal.viscolor[23];
            el->has_peak     = 1;
            el->has_vis_grad = 1;
            for (i = 0; i < 16; i++)
                el->vis_grad[i] = pal.viscolor[2 + i];
        }
    }

    /* ---------------------------------------------------------------------
     * Playlist Editor Window Inner Area (x = WSZ_PL_X + 12, y = 20, w = WSZ_PL_W - 28, h = 214)
     * --------------------------------------------------------------------- */

    /* View 1 (EVIEW_COVER): Authentic Winamp Playlist Editor track list */
    el = wsz_push_elem(ELEM_TRACK_LIST, EVIEW_COVER,
                       WSZ_PL_X + 12, 20, WSZ_PL_W - 28, 214);
    if (el) {
        el->rows           = 11;
        el->face_override  = FACE_WIN95;
        el->title_font     = F_SM;
        el->sub_font       = F_SM;
        el->num_font       = F_SM;
        el->dur_font       = F_SM;
        el->color          = pal.pl_normal;
        el->active_color   = pal.pl_current;
        el->sel_color      = pal.pl_current;
        el->dim_color      = pal.pl_normal;
        el->highlight_none = 0;
        el->heart_size     = 8;
        el->floating_notes = 0;
        el->fade_bottom    = 0;
        el->scrollbar      = 0;
    }

    /* View 2 (EVIEW_LYRICS): Synchronized .lrc lyrics inside Playlist Editor window */
    el = wsz_push_elem(ELEM_LYRICS, EVIEW_LYRICS,
                       WSZ_PL_X + 12, 20, WSZ_PL_W - 28, 214);
    if (el) {
        el->color        = pal.pl_normal;
        el->active_color = pal.pl_current;
        el->align        = ALIGN_LEFT;
        strcpy(el->empty_text, "NO LYRICS (.LRC)");
    }

    /* View 3 (EVIEW_VIZ): Large Spectrum Visualizer inside Playlist Editor window */
    el = wsz_push_elem(ELEM_VISUALIZER, EVIEW_VIZ,
                       WSZ_PL_X + 12, 20, WSZ_PL_W - 28, 214);
    if (el) {
        el->bars         = 20;
        el->gap          = 1;
        el->viz_style    = TVIZ_SEGMENTED;
        el->color        = pal.viscolor[10];
        el->peak_color   = pal.viscolor[23];
        el->has_peak     = 1;
        el->has_vis_grad = 1;
        for (i = 0; i < 16; i++)
            el->vis_grad[i] = pal.viscolor[2 + i];
    }

    g_json_active = 1;
    g_wsz_active  = 1;
    text_set_force_win95(1);
    image_set_dither(0);
    theme_json_apply_screen((int)g_app.screen);
    refresh_app_covers();

    if (is_hot_reload) {
        char msg[96];
        snprintf(msg, sizeof(msg), "WSZ SKIN: %s (%d TEX)",
                 g_custom.name, g_tex_count);
        theme_json_set_toast(msg, 0);
    }
    return 0;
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
        theme_json_apply_screen((int)g_app.screen);
        refresh_app_covers();
        if (is_hot_reload)
            theme_json_set_toast("THEME: DEFAULT", 0);
        return 0;
    }

    if (is_wsz_file(folder_name))
        return theme_wsz_load(folder_name, is_hot_reload);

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

int theme_json_is_wsz(void)
{
    return g_json_active && g_custom.is_wsz;
}

int theme_json_wsz_has_eq(void)
{
    return g_json_active && g_custom.is_wsz && g_custom.wsz_eq_has_window;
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

int theme_json_list_count(void)
{
    return THEME_COUNT + g_folder_count;
}

int theme_json_list_current(void)
{
    if (g_json_active) {
        int i, found = -1;
        for (i = 0; i < g_folder_count; i++) {
            if (strcasecmp(g_folders[i], g_custom.folder) == 0) {
                found = i;
                break;
            }
        }
        return (found >= 0) ? (1 + found) : 0;
    } else {
        int b = (int)theme_current();
        if (b == 0) return 0;
        return g_folder_count + b;
    }
}

void theme_json_list_item(int idx, char *out_name, int namesz, int *out_is_custom)
{
    int total = THEME_COUNT + g_folder_count;
    if (out_name && namesz > 0) out_name[0] = '\0';
    if (out_is_custom) *out_is_custom = 0;
    if (idx < 0 || idx >= total) return;

    if (idx == 0) {
        if (out_name && namesz > 0)
            snprintf(out_name, (size_t)namesz, "DEFAULT (%s)", THEME_TABLE[0].name);
    } else if (idx <= g_folder_count) {
        int f = idx - 1;
        if (out_is_custom)
            *out_is_custom = is_wsz_file(g_folders[f]) ? 2 : 1;
        if (out_name && namesz > 0)
            snprintf(out_name, (size_t)namesz, "%s",
                     g_folder_names[f][0] ? g_folder_names[f] : g_folders[f]);
    } else {
        int b = idx - g_folder_count;
        if (out_name && namesz > 0)
            snprintf(out_name, (size_t)namesz, "%s", THEME_TABLE[b].name);
    }
}

void theme_json_list_select(int idx)
{
    int total = THEME_COUNT + g_folder_count;
    if (idx < 0 || idx >= total) return;

    if (idx == 0) {
        theme_json_unload();
        theme_set(THEME_PAPER);
        refresh_app_covers();
    } else if (idx <= g_folder_count) {
        theme_json_load(g_folders[idx - 1], 0);
    } else {
        int b = idx - g_folder_count;
        theme_json_unload();
        theme_set((ThemeId)b);
        refresh_app_covers();
    }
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
    total = theme_json_list_count();
    if (total <= 1) return;

    cur = theme_json_list_current();
    if (dir == 0) dir = 1;
    next = (cur + dir) % total;
    if (next < 0) next += total;

    theme_json_list_select(next);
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

static const Texture *g_auto_acc_tex   = NULL;
static unsigned int   g_auto_acc_sig   = 0;
static unsigned int   g_auto_acc_bg    = 0;
static unsigned int   g_auto_acc_color = 0;
static int            g_auto_acc_valid = 0;

void theme_json_apply_screen(int screen_id)
{
    const Theme *base;
    g_cur_screen = screen_id;

    if (g_json_active) {
        const ThemeScreenCfg *cfg = cfg_for_screen(screen_id);
        base = &cfg->mapped_theme;
        if (screen_id == SCREEN_NOWPLAYING)
            image_set_dither(g_custom.np_album_dither);
        else
            image_set_dither(cfg->dither_covers);
    } else {
        base = &THEME_TABLE[theme_current()];
    }

    if (theme_accent_mode() == ACCENT_AUTO_COVER) {
        Texture *cov = app_active_cover_for_screen(screen_id);
        if (cov) {
            unsigned int sig = image_texture_sig(cov);
            if (cov != g_auto_acc_tex || sig != g_auto_acc_sig || base->bg != g_auto_acc_bg) {
                g_auto_acc_color = image_extract_accent_color(cov, base->bg, base->accent);
                g_auto_acc_tex   = cov;
                g_auto_acc_sig   = sig;
                g_auto_acc_bg    = base->bg;
                g_auto_acc_valid = 1;
            }
        }
        theme_apply_override(base, g_auto_acc_color, g_auto_acc_valid);
    } else {
        theme_apply_override(base, 0u, 0);
    }
}

int theme_json_draw_background(int screen_id)
{
    const ThemeScreenCfg *cfg;
    if (!g_json_active) return 0;

    cfg = cfg_for_screen(screen_id);
    gfx_quad(0, 0, SCR_W, SCR_H, cfg->bg_color);
    if (cfg->bg_tex) {
        if (g_wsz_active)
            gfx_blit_nn(cfg->bg_tex, 0, 0, SCR_W, SCR_H, 0xFFFFFFFFu);
        else
            gfx_blit(cfg->bg_tex, 0, 0, SCR_W, SCR_H, 0xFFFFFFFFu);
    }
    return 1;
}

int theme_json_screen_has_bg_tex(int screen_id)
{
    const ThemeScreenCfg *cfg;
    if (!g_json_active) return 0;
    cfg = cfg_for_screen(screen_id);
    return (cfg && cfg->bg_tex != NULL) ? 1 : 0;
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

int theme_json_has_track_list(void)
{
    int i;
    if (!g_json_active) return 0;
    for (i = 0; i < g_custom.np_elem_count; i++) {
        const ThemeElement *el = &g_custom.np_elems[i];
        if (el->type != ELEM_TRACK_LIST) continue;
        if (el->view == EVIEW_COVER  && g_app.np_view != NP_VIEW_COVER)  continue;
        if (el->view == EVIEW_LYRICS && g_app.np_view != NP_VIEW_LYRICS) continue;
        if (el->view == EVIEW_VIZ    && g_app.np_view != NP_VIEW_VIZ)    continue;
        return 1;
    }
    return 0;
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
                    if (g_app.repeat_mode != REPEAT_OFF &&
                        !strstr(tmpl, "{repeat") && !strstr(tmpl, "{rep}")) {
                        snprintf(val, sizeof(val), "%02d %s",
                                 r ? r->track_count : 0,
                                 g_app.repeat_mode == REPEAT_ONE ? "REP 1" : "REP");
                    } else {
                        snprintf(val, sizeof(val), "%02d", r ? r->track_count : 0);
                    }
                } else if (strcasecmp(key, " elapsed") == 0 ||
                           strcasecmp(key, "elapsed") == 0 ||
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
                                   strcasecmp(cdc, "ALAC") == 0 ||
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
                } else if (strcasecmp(key, "repeat") == 0 ||
                           strcasecmp(key, "rep") == 0) {
                    if (g_app.repeat_mode == REPEAT_ONE)
                        strcpy(val, "REP 1");
                    else if (g_app.repeat_mode == REPEAT_ALL)
                        strcpy(val, "REP");
                    else
                        val[0] = '\0';
                } else if (strcasecmp(key, "eq") == 0 ||
                           strcasecmp(key, "sound") == 0) {
                    strncpy(val, audio_eq_name(), sizeof(val) - 1);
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
        if (el->shadow) {
            unsigned int scol = RGBA(0, 0, 0, (int)(((el->color >> 24) & 0xFFu) * 0.65f));
            draw_text_at_scale(el->font, draw_x + 1, el->y + 1, scol, expanded, el->scale);
        }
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

        gfx_clip(box_x, el->y, maxw, ch + 3);
        if (el->shadow) {
            unsigned int scol = RGBA(0, 0, 0, (int)(((el->color >> 24) & 0xFFu) * 0.65f));
            draw_text_at_scale(el->font, box_x - off + 1, el->y + 1, scol, expanded, el->scale);
        }
        draw_text_at_scale(el->font, box_x - off, el->y, el->color, expanded, el->scale);
        gfx_clip_reset();
    } else {
        if (fabsf(el->scale - 1.0f) < 0.01f && el->align == ALIGN_LEFT) {
            if (el->shadow) {
                unsigned int scol = RGBA(0, 0, 0, (int)(((el->color >> 24) & 0xFFu) * 0.65f));
                text_put_clip(el->font, box_x + 1, el->y + 1, scol, expanded, maxw);
            }
            text_put_clip(el->font, box_x, el->y, el->color, expanded, maxw);
        } else {
            gfx_clip(box_x, el->y, maxw, ch + 3);
            if (el->shadow) {
                unsigned int scol = RGBA(0, 0, 0, (int)(((el->color >> 24) & 0xFFu) * 0.65f));
                draw_text_at_scale(el->font, box_x + 1, el->y + 1, scol, expanded, el->scale);
            }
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
    int ovr = (theme_accent_mode() != ACCENT_DEFAULT);
    unsigned int fill_col  = ovr ? TH.accent : el->fill_color;
    unsigned int thumb_col = ovr ? TH.accent : el->thumb_color;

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
                ui_meter(F_SM, el->x, el->y, cells, prog, fill_col, el->bg_color);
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
                             (i < active) ? fill_col : el->bg_color);
            }
        } else if (el->rounded) {
            float r  = (float)el->h * 0.5f;
            float fw = (float)el->w * prog;
            if ((el->bg_color >> 24) > 0)
                tj_rrect((float)el->x, (float)el->y, (float)el->w, (float)el->h,
                         r, el->bg_color);
            if (fw > 0.5f && (fill_col >> 24) > 0) {
                if (fw >= (float)el->h) {
                    tj_rrect((float)el->x, (float)el->y, fw, (float)el->h,
                             r, fill_col);
                } else {
                    gfx_clip(el->x, el->y, (int)(fw + 0.5f), el->h);
                    tj_rrect((float)el->x, (float)el->y, (float)el->h, (float)el->h,
                             r, fill_col);
                    gfx_clip_reset();
                }
            }
        } else {
            float fw = (float)el->w * prog;
            if ((el->bg_color >> 24) > 0)
                gfx_quad((float)el->x, (float)el->y, (float)el->w, (float)el->h, el->bg_color);
            if (fw > 0.5f && (fill_col >> 24) > 0)
                gfx_quad((float)el->x, (float)el->y, fw, (float)el->h, fill_col);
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
        if (g_wsz_active) {
            int span = (el->w > tw) ? (el->w - tw) : 0;
            float tx = floorf((float)el->x + (float)span * prog + 0.5f);
            float ty = (float)el->y;
            gfx_blit_nn(el->thumb_tex, tx, ty, (float)tw, (float)th, 0xFFFFFFFFu);
        } else {
            float tx = floorf(cx - (float)tw * 0.5f + 0.5f);
            float ty = floorf(cy - (float)th * 0.5f + 0.5f);
            gfx_blit(el->thumb_tex, tx, ty, (float)tw, (float)th, 0xFFFFFFFFu);
        }
    } else if (el->thumb_radius > 0 && (thumb_col >> 24) > 0) {
        tj_disc(cx, cy, (float)el->thumb_radius, thumb_col);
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
            unsigned int bcol = (theme_accent_mode() != ACCENT_DEFAULT) ? TH.accent : el->color;
            if (hh < 1.0f) hh = 1.0f;
            gfx_quad(bx, cy - hh, bar_w, hh * 2.0f, bcol);
        } else if (el->viz_style == TVIZ_SEGMENTED) {
            /* Segmented LED column: 1px pitch for compact 76x16 Winamp box, else 2px high blocks */
            int seg_pitch = (el->h <= 20) ? 1 : 3;
            int seg_h     = (el->h <= 20) ? 1 : 2;
            int total_seg = el->h / seg_pitch;
            int lit_seg   = (int)(cur * (float)total_seg + 0.5f);
            int s;
            int ovr = (theme_accent_mode() != ACCENT_DEFAULT);
            if (playing && lit_seg < 1) lit_seg = 1;
            if (lit_seg > total_seg)    lit_seg = total_seg;
            for (s = 0; s < lit_seg; s++) {
                float sy = (float)(el->y + el->h) - (float)(s + 1) * (float)seg_pitch +
                           ((seg_pitch > seg_h) ? 1.0f : 0.0f);
                unsigned int scol = ovr ? TH.accent : el->color;
                if (!ovr && el->has_vis_grad && total_seg > 0) {
                    int gi = 15 - (s * 15) / (total_seg > 1 ? (total_seg - 1) : 1);
                    if (gi < 0)  gi = 0;
                    if (gi > 15) gi = 15;
                    scol = el->vis_grad[gi];
                }
                gfx_quad(bx, sy, bar_w, (float)seg_h, scol);
            }
            if (el->has_peak && el->peak_val[i] > 0.02f) {
                int p_seg = (int)(el->peak_val[i] * (float)total_seg + 0.5f);
                if (p_seg >= total_seg) p_seg = total_seg;
                if (p_seg > 0) {
                    float py = (float)(el->y + el->h) - (float)p_seg * (float)seg_pitch +
                               ((seg_pitch > seg_h) ? 1.0f : 0.0f);
                    if (py < (float)el->y) py = (float)el->y;
                    gfx_quad(bx, py, bar_w, (float)seg_h, el->peak_color);
                }
            }
        } else {
            unsigned int bcol = (theme_accent_mode() != ACCENT_DEFAULT) ? TH.accent : el->color;
            if (bh >= 1.0f)
                gfx_quad(bx, by, bar_w, bh, bcol);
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
        if (g_wsz_active)
            gfx_blit_nn(t, (float)el->x, (float)el->y, (float)el->w, (float)el->h, 0xFFFFFFFFu);
        else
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
    {
        unsigned int act_col = (theme_accent_mode() != ACCENT_DEFAULT) ? TH.accent : el->active_color;
        for (k = 0; k < ar; k++) {
            if (cur_y + font_ch(F_SM) <= el->y + el->h)
                put_lyric_aligned(el->x, cur_y, el->w, el->align,
                                  act_col, rows[k]);
            cur_y += line_h;
        }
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
            unsigned int act_col = (theme_accent_mode() != ACCENT_DEFAULT) ? TH.accent : el->active_color;
            tj_disc(cx, cy, r + 0.8f, el->color);
            tj_disc(cx, cy, r - 0.3f, act_col);
        } else {
            /* Inactive dot (o): ring in el->color with light inner hole */
            tj_disc(cx, cy, r + 0.4f, el->color);
            if (r >= 2.0f)
                tj_disc(cx, cy, r * 0.45f, RGBA(255, 255, 255, 235));
        }
    }
}

static void update_spin_angle(ThemeElement *el, float dt)
{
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
}

static void draw_heart_icon(int x, int y, int sz, int filled, unsigned int col)
{
    static const unsigned short heart_fill_8[8] = {
        0x0C6, 0x1FF, 0x1FF, 0x1FF, 0x0FE, 0x07C, 0x038, 0x010
    };
    static const unsigned short heart_out_8[8] = {
        0x0C6, 0x129, 0x101, 0x101, 0x082, 0x044, 0x028, 0x010
    };
    static const unsigned short heart_fill_11[10] = {
        0x1CE, 0x3FF, 0x7FF, 0x7FF, 0x3FE, 0x3FE, 0x1FC, 0x0F8, 0x070, 0x020
    };
    static const unsigned short heart_out_11[10] = {
        0x1CE, 0x231, 0x401, 0x401, 0x202, 0x202, 0x104, 0x088, 0x050, 0x020
    };
    int r, c;
    if (sz >= 10) {
        const unsigned short *rows = filled ? heart_fill_11 : heart_out_11;
        for (r = 0; r < 10; r++) {
            for (c = 0; c < 11; c++) {
                if (rows[r] & (1u << (10 - c)))
                    gfx_quad((float)(x + c), (float)(y + r), 1.0f, 1.0f, col);
            }
        }
    } else {
        const unsigned short *rows = filled ? heart_fill_8 : heart_out_8;
        for (r = 0; r < 8; r++) {
            for (c = 0; c < 9; c++) {
                if (rows[r] & (1u << (8 - c)))
                    gfx_quad((float)(x + c), (float)(y + r), 1.0f, 1.0f, col);
            }
        }
    }
}

static void draw_speaker_icon(int x, int y, unsigned int col)
{
    static const unsigned short spk_rows[9] = {
        0x022, /* . . . # . . . # . */
        0x069, /* . . # # . # . . # */
        0x1EA, /* . # # # # . # . # */
        0x1EA, /* . # # # # . # . # */
        0x1EA, /* . # # # # . # . # */
        0x1EA, /* . # # # # . # . # */
        0x1EA, /* . # # # # . # . # */
        0x069, /* . . # # . # . . # */
        0x022  /* . . . # . . . # . */
    };
    int r, c;
    unsigned int glow_col = RGBA(247, 200, 115, (int)(((col >> 24) & 0xFFu) * 0.20f));
    tj_disc((float)(x + 4), (float)(y + 4), 5.0f, glow_col);
    for (r = 0; r < 9; r++) {
        for (c = 0; c < 9; c++) {
            if (spk_rows[r] & (1u << (8 - c)))
                gfx_quad((float)(x + c), (float)(y + r), 1.0f, 1.0f, col);
        }
    }
}

static void draw_floating_note_glyph(int x, int y, int kind, unsigned int col)
{
    unsigned int glow_col = RGBA(247, 200, 115, (int)(((col >> 24) & 0xFFu) * 0.22f));
    tj_disc((float)(x + 2), (float)(y + 4), 3.4f, glow_col);
    if (kind == 0) {
        /* Single eighth note ♪ */
        gfx_quad((float)x,       (float)(y + 5), 3.0f, 2.0f, col);
        gfx_quad((float)(x + 1), (float)(y + 4), 2.0f, 2.0f, col);
        gfx_quad((float)(x + 2), (float)y,       1.0f, 5.0f, col);
        gfx_quad((float)(x + 3), (float)(y + 1), 1.0f, 1.0f, col);
        gfx_quad((float)(x + 4), (float)(y + 2), 1.0f, 1.0f, col);
    } else {
        /* Small beamed / tilted note ♫ */
        gfx_quad((float)x,       (float)(y + 5), 2.0f, 2.0f, col);
        gfx_quad((float)(x + 1), (float)(y + 1), 1.0f, 5.0f, col);
        gfx_quad((float)(x + 1), (float)y,       4.0f, 1.0f, col);
        gfx_quad((float)(x + 4), (float)y,       1.0f, 5.0f, col);
        gfx_quad((float)(x + 3), (float)(y + 4), 2.0f, 2.0f, col);
    }
}

static void render_elem_track_list(const ThemeElement *el)
{
    Record *rec = g_app.play_rec;
    int rows, row_h, cur, play_idx, top, i;
    int num_w = 18;
    int h_sz  = (el->heart_size > 0) ? el->heart_size : 8;
    int sb_pad = (el->scrollbar && rec && rec->track_count > 0) ? 7 : 0;
    int heart_w = (h_sz >= 10) ? (18 + sb_pad) : (13 + sb_pad);
    int dur_w = 34;
    FontFace saved_face = text_current_face();
    Font tf = el->title_font;
    Font sf = el->sub_font;
    Font nf = el->num_font;
    Font df = el->dur_font;
    int playing_now = (audio_state() == AUDIO_PLAYING);

    if (!rec || rec->track_count <= 0 || el->w <= 0 || el->h <= 0)
        return;

    if (el->face_override >= 0)
        text_set_face((FontFace)el->face_override);

    rows = (el->rows > 0) ? el->rows : 7;
    row_h = el->h / rows;
    if (row_h < 14) row_h = 14;

    play_idx = g_app.np_index;
    if (play_idx < 0) play_idx = 0;
    if (play_idx >= rec->track_count) play_idx = rec->track_count - 1;

    cur = g_app.np_queue_open ? g_app.np_queue_sel : play_idx;
    if (cur < 0) cur = 0;
    if (cur >= rec->track_count) cur = rec->track_count - 1;

    top = 0;
    if (rec->track_count > rows) {
        top = cur - rows / 2;
        if (top < 0) top = 0;
        if (top + rows > rec->track_count)
            top = rec->track_count - rows;
    }

    gfx_clip(el->x, el->y, el->w, el->h);

    if (g_wsz_active) {
        /* Authentic Winamp 2.x Playlist Editor single-line rows (Normal, Current, SelectedBG) */
        for (i = 0; i < rows; i++) {
            int idx = top + i;
            int ry  = el->y + i * row_h;
            int is_playing = (idx == play_idx);
            int is_sel     = g_app.np_queue_open ? (idx == cur) : is_playing;
            const Track *t;
            char line_buf[160], dur_buf[12];
            unsigned int row_col;
            int ty = ry + (row_h - font_ch(F_SM)) / 2;
            int fav;

            if (idx >= rec->track_count) break;
            t = &rec->tracks[idx];

            if (is_sel) {
                unsigned int sbg = g_custom.wsz_sel_bg ? g_custom.wsz_sel_bg : RGBA(0, 0, 198, 255);
                gfx_quad((float)el->x, (float)ry, (float)el->w, (float)row_h, sbg);
            }

            row_col = is_playing ? el->active_color : el->color;
            fav     = favorites_contains(t->path);
            snprintf(line_buf, sizeof(line_buf), "%d.%s%s",
                     t->track_no > 0 ? t->track_no : (idx + 1),
                     fav ? "*" : " ",
                     t->title[0] ? t->title : "Unknown");
            fmt_time(dur_buf, sizeof(dur_buf), t->duration_sec);

            text_put_clip(F_SM, el->x + 3, ty, row_col, line_buf, el->w - 36);
            text_put_right(F_SM, el->x + el->w - 3, ty, row_col, dur_buf);
        }

        gfx_clip_reset();
        text_set_face(saved_face);
        return;
    }

    for (i = 0; i < rows; i++) {
        int idx = top + i;
        int ry = el->y + i * row_h;
        int is_playing = (idx == play_idx);
        int is_sel = (g_app.np_queue_open && idx == cur);
        const Track *t;
        char num_buf[12], dur_buf[12];
        float row_fade = (el->fade_bottom && i == rows - 1 && rec->track_count > rows) ? 0.42f : 1.0f;
        int ovr = (theme_accent_mode() != ACCENT_DEFAULT);
        unsigned int act_col   = ovr ? TH.accent : el->active_color;
        unsigned int sel_col   = ovr ? TH.accent : el->sel_color;
        unsigned int title_col = is_sel ? sel_col : (is_playing ? act_col : el->color);
        unsigned int sub_col   = is_sel ? sel_col : (is_playing ? act_col : el->dim_color);
        unsigned int dur_col   = is_sel ? sel_col : (is_playing ? act_col :
                                 (el->highlight_none ? el->color : el->dim_color));
        int title_x = el->x + num_w;
        int dur_x_right = el->x + el->w - heart_w - ((h_sz >= 10) ? 4 : 0);
        int title_max_w = dur_x_right - dur_w - title_x - 4;
        int fav;
        int title_y = ry + (el->highlight_none ? 1 : 2);
        int sub_y   = ry + (el->highlight_none ? 15 : 14);
        int mid_y   = ry + (row_h - font_ch(nf)) / 2;
        int dur_y   = el->highlight_none ? (ry + (row_h - font_ch(df)) / 2 - 1) : (ry + 2);
        int heart_y = (h_sz >= 10) ? (ry + (row_h - 10) / 2) : (ry + 4);
        int heart_x = el->x + el->w - sb_pad - ((h_sz >= 10) ? 13 : 10);

        if (idx >= rec->track_count) break;
        t = &rec->tracks[idx];

        if (row_fade < 0.99f) {
            title_col = tj_scale_alpha(title_col, row_fade);
            sub_col   = tj_scale_alpha(sub_col,   row_fade);
            dur_col   = tj_scale_alpha(dur_col,   row_fade);
        }

        if (!el->highlight_none) {
            if (is_sel) {
                unsigned int bg = (sel_col & 0x00FFFFFFu) | (46u << 24);
                gfx_quad((float)el->x, (float)ry, (float)el->w, (float)(row_h - 2), bg);
                gfx_quad((float)el->x, (float)ry, 2.0f, (float)(row_h - 2), sel_col);
            } else if (is_playing) {
                gfx_quad((float)el->x, (float)ry, (float)el->w, (float)(row_h - 2),
                         RGBA(0xF7, 0xD4, 0x88, 18));
            }
        } else if (is_sel && !is_playing) {
            gfx_quad((float)el->x, (float)(ry + 2), 1.5f, (float)(row_h - 6),
                     tj_scale_alpha(sel_col, 0.75f));
        }

        if (is_playing) {
            unsigned int pcol = is_sel ? sel_col : act_col;
            if (row_fade < 0.99f) pcol = tj_scale_alpha(pcol, row_fade);
            if (el->highlight_none) {
                draw_speaker_icon(el->x + 3, ry + (row_h - 9) / 2, pcol);
            } else {
                int px = el->x + 5;
                int py = ry + 4;
                gfx_quad((float)px,     (float)py,     2.0f, 7.0f, pcol);
                gfx_quad((float)(px+2), (float)(py+1), 2.0f, 5.0f, pcol);
                gfx_quad((float)(px+4), (float)(py+2), 2.0f, 3.0f, pcol);
                gfx_quad((float)(px+6), (float)(py+3), 1.0f, 1.0f, pcol);
            }
        } else {
            unsigned int ncol = is_sel ? sel_col : el->dim_color;
            if (row_fade < 0.99f) ncol = tj_scale_alpha(ncol, row_fade);
            snprintf(num_buf, sizeof(num_buf), "%d",
                     t->track_no > 0 ? t->track_no : (idx + 1));
            text_put(nf, el->x + 4, el->highlight_none ? mid_y : (ry + 2), ncol, num_buf);
        }

        if (title_max_w > 16) {
            const char *t_str = t->title[0] ? t->title : "Unknown";
            if (is_playing && el->highlight_none) {
                unsigned int gcol = tj_scale_alpha(act_col, 0.22f * row_fade);
                text_put_clip(tf, title_x + 1, title_y + 1, gcol, t_str, title_max_w);
            }
            text_put_clip(tf, title_x, title_y, title_col, t_str, title_max_w);
        }

        fmt_time(dur_buf, sizeof(dur_buf), t->duration_sec);
        text_put_right(df, dur_x_right, dur_y, dur_col, dur_buf);

        fav = favorites_contains(t->path);
        {
            unsigned int hcol = fav ? (is_sel ? sel_col : act_col) : el->dim_color;
            if (row_fade < 0.99f) hcol = tj_scale_alpha(hcol, row_fade);
            draw_heart_icon(heart_x, heart_y, h_sz, fav, hcol);
        }

        if (row_h >= 24) {
            int sub_max_w = dur_x_right - dur_w - title_x - 4;
            const char *artist = t->artist[0] ? t->artist : rec->artist;
            unsigned int acol = (is_playing && el->highlight_none)
                                ? tj_scale_alpha(act_col, 0.82f * row_fade)
                                : tj_scale_alpha(el->dim_color, row_fade);
            if (artist[0] && sub_max_w > 16)
                text_put_clip(sf, title_x, sub_y, acol, artist, sub_max_w);

            if (is_playing && el->floating_notes) {
                int aw = artist[0] ? text_w(sf, artist) : 0;
                if (aw > sub_max_w) aw = sub_max_w;
                {
                    int base_nx = title_x + aw + 8;
                    int max_nx  = dur_x_right - dur_w - 10;
                    int k;
                    float tm = playing_now ? g_app.time : 0.65f;
                    for (k = 0; k < 3; k++) {
                        int nx = base_nx + k * 14;
                        float phase, cyc, dy, wob, al;
                        unsigned int ncol;
                        if (nx > max_nx) break;
                        phase = tm * 0.95f + (float)k * 0.37f;
                        cyc   = phase - floorf(phase);
                        dy    = -cyc * 11.0f;
                        wob   = sinf(tm * 2.8f + (float)k * 2.1f) * 1.6f;
                        al    = sinf(cyc * 3.14159265f);
                        if (!playing_now) al = 0.55f;
                        ncol  = tj_scale_alpha(act_col, al * 0.92f * row_fade);
                        draw_floating_note_glyph(nx + (int)wob,
                                                 sub_y + 2 + (int)dy,
                                                 k & 1, ncol);
                    }
                }
            }
        }
    }

    if (el->scrollbar && rec->track_count > rows) {
        int sb_x = el->x + el->w - 2;
        int sb_y = el->y + 4;
        int sb_h = el->h - 8;
        int thumb_h = (sb_h * rows) / rec->track_count;
        int max_top = rec->track_count - rows;
        int thumb_y;
        if (thumb_h < 18) thumb_h = 18;
        if (thumb_h > sb_h) thumb_h = sb_h;
        thumb_y = sb_y + ((sb_h - thumb_h) * top) / (max_top > 0 ? max_top : 1);
        gfx_quad((float)sb_x, (float)sb_y, 1.0f, (float)sb_h,
                 tj_scale_alpha(el->dim_color, 0.28f));
        gfx_quad((float)sb_x, (float)thumb_y, 1.5f, (float)thumb_h,
                 tj_scale_alpha(el->color, 0.72f));
    }

    gfx_clip_reset();
    text_set_face(saved_face);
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
                    update_spin_angle(el, dt);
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
                    int art_min = (art->w < art->h) ? art->w : art->h;
                    int tex_r = el->circle
                                ? (art_min / 2)
                                : ((el->w > 0)
                                   ? ((el->radius * art->w + el->w / 2) / el->w)
                                   : el->radius);
                    if (tex_r < 1) tex_r = 1;
                    if (g_rounded_play_tex != art || g_rounded_play_rad != tex_r) {
                        image_apply_rounded_corners(art, tex_r);
                        g_rounded_play_tex = art;
                        g_rounded_play_rad = tex_r;
                    }
                }
                if (el->shadow) {
                    if (el->circle) {
                        float r = (float)(el->w < el->h ? el->w : el->h) * 0.5f;
                        tj_disc((float)el->x + r + 2.0f, (float)el->y + r + 2.0f,
                                r + 1.0f, RGBA(0, 0, 0, 48));
                    } else if (el->radius > 0) {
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
                if (el->spin_rpm > 0.0f) {
                    update_spin_angle(el, dt);
                    gfx_blit_rot(art,
                                 (float)el->x + (float)el->w * 0.5f,
                                 (float)el->y + (float)el->h * 0.5f,
                                 (float)el->w, (float)el->h,
                                 el->spin_angle, 0xFFFFFFFFu);
                } else if (el->dither) {
                    gfx_blit_nn(art, (float)el->x, (float)el->y,
                                (float)el->w, (float)el->h, 0xFFFFFFFFu);
                } else {
                    gfx_blit(art, (float)el->x, (float)el->y,
                             (float)el->w, (float)el->h, 0xFFFFFFFFu);
                }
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

        case ELEM_TRACK_LIST:
            render_elem_track_list(el);
            break;

        default:
            break;
        }
    }

    /* Render 1:1 9x13 digital clock digits from numbers.bmp / nums_ex.bmp on Winamp Main Window */
    if (g_custom.is_wsz && g_custom.wsz_numbers_tex) {
        static const int dig_rx[4] = { 48, 60, 78, 90 };
        int disp_sec = (g_app.scrub_dir != 0)
                       ? ((int)g_app.scrub_ms / 1000)
                       : audio_elapsed_sec();
        int mins, secs, digs[4], d;
        if (disp_sec < 0) disp_sec = 0;
        mins = (disp_sec / 60) % 100;
        secs = disp_sec % 60;
        digs[0] = mins / 10;
        digs[1] = mins % 10;
        digs[2] = secs / 10;
        digs[3] = secs % 10;
        for (d = 0; d < 4; d++) {
            int sx = digs[d] * 9;
            gfx_blit_sub_nn(g_custom.wsz_numbers_tex,
                            sx, 0, 9, 13,
                            (float)(WSZ_MAIN_X + WSZ_SX(dig_rx[d])),
                            (float)(WSZ_MAIN_Y + WSZ_SY(26)),
                            (float)WSZ_SX(9), (float)WSZ_SY(13), 0xFFFFFFFFu);
        }
    }

    /* Render live Winamp Equalizer sliders, ON LED, and EQ Focus highlight on eqmain.bmp */
    if (g_custom.is_wsz && g_custom.wsz_eq_has_window) {
        static const int band_x[11] = { 21, 78, 96, 114, 132, 150, 168, 186, 204, 222, 240 };
        int preamp = 0;
        int bands[AUDIO_EQ_BANDS];
        int eq_on = (audio_get_eq() != EQ_OFF);
        int c;

        audio_eq_get_effective(&preamp, bands);

        /* 1. Live ON LED at (14, 18, 26x12) */
        if (g_custom.wsz_eq_tex && g_custom.wsz_eq_has_on_led) {
            int on_sx = eq_on ? 69 : 10;
            gfx_blit_sub_nn(g_custom.wsz_eq_tex,
                            on_sx, 0, 26, 12,
                            (float)(WSZ_EQ_X + WSZ_SX(14)),
                            (float)(WSZ_EQ_Y + WSZ_SY(18)),
                            (float)WSZ_SX(26), (float)WSZ_SY(12), 0xFFFFFFFFu);
        }

        /* 2. Live Preamp + 10 Band Sliders (track frame + 11x11 thumb) */
        for (c = 0; c < 11; c++) {
            int db = (c == 0) ? preamp : bands[c - 1];
            int bx = band_x[c];
            int by = 38;
            int fr, ty;
            int is_sel = (g_app.eq_edit_mode && g_app.eq_edit_col == c);

            if (db < -12) db = -12;
            if (db >  12) db =  12;
            fr = ((db + 12) * 27 + 12) / 24;
            if (fr < 0) fr = 0;
            if (fr > 27) fr = 27;
            ty = ((12 - db) * 51 + 12) / 24;
            if (ty < 0) ty = 0;
            if (ty > 51) ty = 51;

            if (g_custom.wsz_eq_tex && g_custom.wsz_eq_has_sliders) {
                int f_col = fr % 14;
                int f_row = fr / 14;
                int sx = 13 + f_col * 15;
                int sy = 45 + f_row * 65;
                gfx_blit_sub_nn(g_custom.wsz_eq_tex,
                                sx, sy, 14, 63,
                                (float)(WSZ_EQ_X + WSZ_SX(bx)),
                                (float)(WSZ_EQ_Y + WSZ_SY(by)),
                                (float)WSZ_SX(14), (float)WSZ_SY(63), 0xFFFFFFFFu);
            }

            if (g_custom.wsz_eq_tex && g_custom.wsz_eq_has_thumb) {
                int th_sy = (is_sel && g_custom.wsz_eq_has_thumb_pressed) ? 57 : 45;
                gfx_blit_sub_nn(g_custom.wsz_eq_tex,
                                0, th_sy, 11, 11,
                                (float)(WSZ_EQ_X + WSZ_SX(bx + 1)),
                                (float)(WSZ_EQ_Y + WSZ_SY(by + ty)),
                                (float)WSZ_SX(11), (float)WSZ_SY(11), 0xFFFFFFFFu);
            }

            if (is_sel) {
                float hx = (float)(WSZ_EQ_X + WSZ_SX(bx) - 2);
                float hy = (float)(WSZ_EQ_Y + WSZ_SY(by) - 2);
                float hw = (float)(WSZ_SX(14) + 4);
                float hh = (float)(WSZ_SY(63) + 4);
                gfx_rect_outline(hx - 1.0f, hy - 1.0f, hw + 2.0f, hh + 2.0f,
                                 1.0f, RGBA(0, 0, 0, 235));
                gfx_rect_outline(hx, hy, hw, hh,
                                 2.0f, RGBA(255, 255, 255, 255));
            }
        }

        /* 3. Compact EQ Focus Mode readout pill in the EQ graph area */
        if (g_app.eq_edit_mode) {
            int col = g_app.eq_edit_col;
            int db;
            char rbuf[48];
            int rx = WSZ_EQ_X + WSZ_SX(84);
            int ry = WSZ_EQ_Y + WSZ_SY(16);
            int rw = WSZ_SX(178);
            int rh = WSZ_SY(18);
            FontFace saved_face = text_current_face();

            if (col < 0) col = 0;
            if (col > AUDIO_EQ_BANDS) col = AUDIO_EQ_BANDS;
            db = (col == 0) ? preamp : bands[col - 1];
            snprintf(rbuf, sizeof(rbuf), "%s: %+ddB [%s]",
                     (col == 0) ? "PRE" : audio_eq_band_label(col - 1),
                     db, audio_eq_name());

            gfx_quad((float)rx, (float)ry, (float)rw, (float)rh, RGBA(0, 0, 0, 220));
            gfx_rect_outline((float)rx, (float)ry, (float)rw, (float)rh,
                             1.0f, RGBA(255, 255, 255, 235));
            text_set_face(FACE_WIN95);
            text_put_clip(F_SM, rx + 4, ry + 3, RGBA(255, 255, 255, 255), rbuf, rw - 8);
            text_set_face(saved_face);
        }
    }

    if (audio_last_error(err, sizeof(err)))
        text_put(F_SM, PAD, 4, TH.accent, err);
}
