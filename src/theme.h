#ifndef THEME_H
#define THEME_H

#define SCR_W 480
#define SCR_H 272

#define RGBA(r, g, b, a) (((unsigned int)(a) << 24) | ((unsigned int)(b) << 16) | \
                          ((unsigned int)(g) << 8) | (unsigned int)(r))
#define RGB(r, g, b) RGBA(r, g, b, 255)

typedef struct {
    const char  *name;
    unsigned int bg;
    unsigned int panel;
    unsigned int ink;
    unsigned int ink_dim;
    unsigned int ink_mute;
    unsigned int rule;
    unsigned int accent;
    unsigned int accent_ink;
    unsigned int sel_fill;
    unsigned int sel_ink;
    unsigned int meter_on;
    unsigned int meter_off;
    unsigned int grid;
    unsigned int cover_ink;
    unsigned int cover_bg;
    int          cover_invert;
} Theme;

typedef enum {
    THEME_PAPER = 0, THEME_TERMINAL = 1, THEME_CALLA = 2, THEME_LEATHER = 3,
    THEME_MUSTARD = 4, THEME_EARLGREY = 5, THEME_ZUSHI = 6
} ThemeId;
#define THEME_COUNT 7

#define ACTIVE_THEME THEME_PAPER

typedef enum {
    ACCENT_DEFAULT        = 0,
    ACCENT_AUTO_COVER     = 1,
    ACCENT_CYBER_CYAN     = 2,
    ACCENT_WINAMP_GREEN   = 3,
    ACCENT_AMBER_GOLD     = 4,
    ACCENT_SAKURA_PINK    = 5,
    ACCENT_CRIMSON_RED    = 6,
    ACCENT_WALKMAN_ORANGE = 7,
    ACCENT_ROYAL_PURPLE   = 8,
    ACCENT_MODE_COUNT     = 9
} AccentMode;

extern const Theme  THEME_TABLE[THEME_COUNT];
extern const Theme *g_theme;
void        theme_set(ThemeId id);
ThemeId     theme_current(void);

void        theme_set_accent_mode(AccentMode m);
AccentMode  theme_accent_mode(void);
void        theme_cycle_accent_mode(int dir);
const char *theme_accent_name(void);
void        theme_apply_override(const Theme *base_theme,
                                 unsigned int auto_cover_col, int has_auto_col);

#define TH (*g_theme)

#define GRID       18
#define GX(c)      ((c) * GRID)
#define GY(r)      ((r) * GRID)

#define PAD        GRID
#define HEADER_H   GRID
#define STATUS_Y   1
#define HEADER_RULE_Y GRID
#define CONTENT_TOP   GY(1)
#define FOOTER_H   20
#define FOOTER_TOP GY(14)

#endif
