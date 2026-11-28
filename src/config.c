#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "gfx.h"
#include "theme.h"
#include "theme_json.h"
#include "text.h"
#include "image.h"
#include "audio.h"
#include "app.h"

static char g_cfg_path[256] = "ms0:/PSP/GAME/PocketAmp/settings.cfg";

void config_init(const char *eboot)
{
    const char *slash;
    int dirlen;

    if (!eboot || !eboot[0]) return;
    slash = strrchr(eboot, '/');
    if (!slash) return;
    dirlen = (int)(slash - eboot);
    if (dirlen <= 0 || dirlen > (int)sizeof(g_cfg_path) - 16) return;
    memcpy(g_cfg_path, eboot, (size_t)dirlen);
    strcpy(g_cfg_path + dirlen, "/settings.cfg");
}

static const char *find_key(const char *buf, const char *key)
{
    size_t klen = strlen(key);
    const char *p = buf;
    while ((p = strstr(p, key)) != NULL) {
        if (p == buf || p[-1] == '\n' || p[-1] == '\r')
            return p + klen;
        p += klen;
    }
    return NULL;
}

static int read_kv(const char *buf, const char *key, int *out)
{
    const char *p = find_key(buf, key);
    if (!p) return 0;
    *out = atoi(p);
    return 1;
}

static int read_kv_str(const char *buf, const char *key, char *out, int outsz)
{
    const char *p = find_key(buf, key);
    int i = 0;
    if (!p || !out || outsz <= 0) return 0;
    while (*p && *p != '\r' && *p != '\n' && i < outsz - 1)
        out[i++] = *p++;
    out[i] = '\0';
    return i > 0;
}

void config_load(void)
{
    SceUID fd = sceIoOpen(g_cfg_path, PSP_O_RDONLY, 0777);
    char buf[384];
    char ctheme[64];
    char cwp[64];
    int n, v;

    if (fd < 0) {
        theme_json_load("vinyl_card", 0);
        return;
    }
    n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (n <= 0) return;
    buf[n] = '\0';

    if (read_kv(buf, "theme=", &v) && v >= 0 && v < THEME_COUNT)
        theme_set((ThemeId)v);
    if (read_kv(buf, "font=", &v) &&
        (v == FACE_PLEX || v == FACE_PIXEL || v == FACE_SANS ||
         v == FACE_WIN95 || v == FACE_GRAMO))
        text_set_face((FontFace)v);
    if (read_kv(buf, "cover=", &v))
        image_set_dither(v);
    if (read_kv(buf, "view=", &v) && (v == LIBVIEW_LIST || v == LIBVIEW_SHELF))
        libview_set((LibView)v);
    if (read_kv(buf, "eq=", &v) && v >= 0 && v < EQ_COUNT)
        audio_set_eq(v);
    if (read_kv_str(buf, "custom_theme=", ctheme, sizeof(ctheme)))
        theme_json_load(ctheme, 0);
    if (read_kv_str(buf, "wallpaper=", cwp, sizeof(cwp)))
        gfx_wallpaper_set_from_config(cwp);
    if (read_kv(buf, "bg_dim=", &v) && v >= 0 && v < BG_DIM_COUNT)
        gfx_set_bg_dim(v);
    if (read_kv(buf, "accent=", &v) && v >= 0 && v < ACCENT_MODE_COUNT)
        theme_set_accent_mode((AccentMode)v);
    if (read_kv(buf, "repeat=", &v) && v >= REPEAT_OFF && v <= REPEAT_ONE)
        g_app.repeat_mode = v;
    theme_json_apply_screen((int)g_app.screen);
}

void config_save(void)
{
    char buf[320];
    int len = snprintf(buf, sizeof(buf),
                       "theme=%d\nfont=%d\ncover=%d\nview=%d\neq=%d\n"
                       "custom_theme=%s\nwallpaper=%s\nbg_dim=%d\naccent=%d\nrepeat=%d\n",
                       (int)theme_current(), (int)text_current_face(),
                       image_dither(), (int)libview_current(),
                       audio_get_eq(),
                       theme_json_active_folder(),
                       gfx_wallpaper_config_str(),
                       gfx_bg_dim(),
                       (int)theme_accent_mode(),
                       g_app.repeat_mode);
    SceUID fd = sceIoOpen(g_cfg_path,
                          PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);

    if (fd < 0) return;
    if (len > 0) sceIoWrite(fd, buf, len);
    sceIoClose(fd);
}
