#ifndef THEME_JSON_H
#define THEME_JSON_H

#include "gfx.h"
#include "theme.h"

/* Strict RAM limit: at most 24 textures preloaded per custom JSON theme */
#define THEME_MAX_TEXTURES 24
#define THEME_MAX_ELEMENTS 64
#define THEME_MAX_FOLDERS  32

void        theme_json_init(const char *eboot_argv0);
void        theme_json_shutdown(void);
void        theme_json_scan(void);

int         theme_json_load(const char *folder_name, int is_hot_reload);
void        theme_json_unload(void);
int         theme_json_reload(void);

int         theme_json_is_active(void);
int         theme_json_is_wsz(void);
int         theme_json_wsz_has_eq(void);
const char *theme_json_active_folder(void);
const char *theme_json_display_name(void);

/* Cycle theme selection (+1 next, -1 prev) across Default, custom JSON themes,
 * and built-in palettes, or query/select directly by unified list index. */
void        theme_json_cycle(int dir);
int         theme_json_list_count(void);
int         theme_json_list_current(void);
void        theme_json_list_item(int idx, char *out_name, int namesz, int *out_is_custom);
void        theme_json_list_select(int idx);

/* Apply per-screen palette & background for SCREEN_LIBRARY / SCREEN_RECORD / SCREEN_NOWPLAYING */
void        theme_json_apply_screen(int screen_id);
int         theme_json_draw_background(int screen_id);
int         theme_json_screen_has_bg_tex(int screen_id);
int         theme_json_header_colors(unsigned int *out_bg, unsigned int *out_text);

/* Custom Now Playing renderer */
int         theme_json_has_nowplaying(void);
int         theme_json_has_track_list(void);
void        theme_json_render_nowplaying(float dt);
int         theme_json_np_dither(void);
int         theme_json_np_radius(void);

/* Short overlay notification for hot-reload / syntax-error fallback */
void        theme_json_set_toast(const char *msg, int is_error);
void        theme_json_draw_toast(float dt);

#endif
