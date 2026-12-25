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
    char buf[512];
    char ctheme[64];
    char cwp[64];
    char eqb_str[96];
    int n, v;
    int eq_preamp = 0;
    int eq_bands[AUDIO_EQ_BANDS];
    int has_eq_custom = 0;

    memset(eq_bands, 0, sizeof(eq_bands));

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
    if (read_kv(buf, "eq_preamp=", &v)) {
        eq_preamp = v;
        has_eq_custom = 1;
    }
    if (read_kv_str(buf, "eq_bands=", eqb_str, sizeof(eqb_str))) {
        const char *p = eqb_str;
        int b = 0;
        while (*p && b < AUDIO_EQ_BANDS) {
            eq_bands[b++] = atoi(p);
            while (*p && *p != ',') p++;
            if (*p == ',') p++;
        }
        has_eq_custom = 1;
    }
    if (has_eq_custom)
        audio_eq_set_custom_all(eq_preamp, eq_bands);
    if (read_kv(buf, "eq=", &v) && v >= 0 && v < EQ_COUNT)
        audio_set_eq(v);
    if (read_kv(buf, "scrobble=", &v))
        g_app.scrobble_enabled = (v != 0) ? 1 : 0;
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
    char buf[512];
    int len = snprintf(buf, sizeof(buf),
                       "theme=%d\nfont=%d\ncover=%d\nview=%d\neq=%d\n"
                       "eq_preamp=%d\neq_bands=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n"
                       "scrobble=%d\n"
                       "custom_theme=%s\nwallpaper=%s\nbg_dim=%d\naccent=%d\nrepeat=%d\n",
                       (int)theme_current(), (int)text_current_face(),
                       image_dither(), (int)libview_current(),
                       audio_get_eq(),
                       audio_eq_get_preamp(),
                       audio_eq_get_band(0), audio_eq_get_band(1),
                       audio_eq_get_band(2), audio_eq_get_band(3),
                       audio_eq_get_band(4), audio_eq_get_band(5),
                       audio_eq_get_band(6), audio_eq_get_band(7),
                       audio_eq_get_band(8), audio_eq_get_band(9),
                       g_app.scrobble_enabled ? 1 : 0,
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
