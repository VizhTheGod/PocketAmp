#include "theme.h"

const Theme THEME_TABLE[THEME_COUNT] = {

    {
        .name        = "WHIMSY TULIP",
        .bg          = RGB(236, 239, 243),
        .panel       = RGB(255, 255, 255),
        .ink         = RGB(17, 17, 17),
        .ink_dim     = RGB(110, 114, 122),
        .ink_mute    = RGB(148, 153, 163),
        .rule        = RGB(213, 217, 224),
        .accent      = RGB(17, 17, 17),
        .accent_ink  = RGB(255, 255, 255),
        .sel_fill    = RGB(17, 17, 17),
        .sel_ink     = RGB(255, 255, 255),
        .meter_on    = RGB(17, 17, 17),
        .meter_off   = RGB(212, 215, 222),
        .grid        = RGBA(0, 0, 0, 0),
        .cover_ink   = RGB(17, 17, 17),
        .cover_bg    = RGB(236, 239, 243),
        .cover_invert = 0,
    },

    {
        .name        = "VILLAINY BLACK",
        .bg          = RGB(13, 14, 16),
        .panel       = RGB(22, 24, 27),
        .ink         = RGB(226, 224, 214),
        .ink_dim     = RGB(150, 152, 146),
        .ink_mute    = RGB(96, 100, 98),
        .rule        = RGB(62, 66, 68),
        .accent      = RGB(204, 162, 92),
        .accent_ink  = RGB(13, 14, 16),
        .sel_fill    = RGB(204, 162, 92),
        .sel_ink     = RGB(13, 14, 16),
        .meter_on    = RGB(226, 224, 214),
        .meter_off   = RGB(48, 51, 54),
        .grid        = RGBA(120, 128, 130, 22),
        .cover_ink   = RGB(214, 210, 196),
        .cover_bg    = RGB(18, 20, 22),
        .cover_invert = 1,
    },

    {
        .name        = "CALLA LILY",
        .bg          = RGB(228, 138, 166),
        .panel       = RGB(216, 120, 150),
        .ink         = RGB(48, 22, 34),
        .ink_dim     = RGB(112, 64, 84),
        .ink_mute    = RGB(158, 108, 128),
        .rule        = RGB(74, 34, 54),
        .accent      = RGB(124, 18, 74),
        .accent_ink  = RGB(248, 234, 240),
        .sel_fill    = RGB(48, 22, 34),
        .sel_ink     = RGB(248, 234, 240),
        .meter_on    = RGB(48, 22, 34),
        .meter_off   = RGB(212, 164, 182),
        .grid        = RGBA(82, 20, 52, 26),
        .cover_ink   = RGB(48, 22, 34),
        .cover_bg    = RGB(232, 148, 174),
        .cover_invert = 0,
    },

    {
        .name        = "WORN LEATHER",
        .bg          = RGB(82, 57, 40),
        .panel       = RGB(98, 70, 50),
        .ink         = RGB(240, 230, 214),
        .ink_dim     = RGB(198, 178, 152),
        .ink_mute    = RGB(150, 128, 104),
        .rule        = RGB(120, 92, 66),
        .accent      = RGB(212, 180, 140),
        .accent_ink  = RGB(50, 34, 22),
        .sel_fill    = RGB(212, 180, 140),
        .sel_ink     = RGB(50, 34, 22),
        .meter_on    = RGB(240, 230, 214),
        .meter_off   = RGB(110, 82, 60),
        .grid        = RGBA(180, 150, 112, 22),
        .cover_ink   = RGB(236, 224, 206),
        .cover_bg    = RGB(64, 44, 30),
        .cover_invert = 1,
    },

    {
        .name        = "WRY MUSTARD",
        .bg          = RGB(44, 50, 26),
        .panel       = RGB(56, 62, 34),
        .ink         = RGB(233, 235, 198),
        .ink_dim     = RGB(188, 194, 148),
        .ink_mute    = RGB(138, 146, 100),
        .rule        = RGB(92, 100, 58),
        .accent      = RGB(226, 208, 66),
        .accent_ink  = RGB(40, 44, 22),
        .sel_fill    = RGB(226, 208, 66),
        .sel_ink     = RGB(40, 44, 22),
        .meter_on    = RGB(233, 235, 198),
        .meter_off   = RGB(70, 78, 44),
        .grid        = RGBA(190, 200, 120, 20),
        .cover_ink   = RGB(230, 233, 196),
        .cover_bg    = RGB(40, 46, 24),
        .cover_invert = 1,
    },

    {
        .name        = "EARL GREY",
        .bg          = RGB(36, 30, 26),
        .panel       = RGB(50, 42, 36),
        .ink         = RGB(238, 232, 220),
        .ink_dim     = RGB(190, 180, 165),
        .ink_mute    = RGB(140, 130, 116),
        .rule        = RGB(92, 80, 68),
        .accent      = RGB(104, 126, 228),
        .accent_ink  = RGB(244, 242, 234),
        .sel_fill    = RGB(202, 130, 58),
        .sel_ink     = RGB(38, 28, 20),
        .meter_on    = RGB(238, 232, 220),
        .meter_off   = RGB(66, 56, 48),
        .grid        = RGBA(150, 158, 200, 18),
        .cover_ink   = RGB(236, 230, 218),
        .cover_bg    = RGB(34, 28, 24),
        .cover_invert = 1,
    },

    /* Exact 2-colour theme from the red-dragon reference: paper white and the
       dragon's coral-red (#FFFFFF + #F14C38). The quiet roles (dim/mute/rule/
       panel/meter-off) are lighter tints of that same dragon red, so no third
       hue enters the palette. */
    {
        .name        = "ZUSHI",
        .bg          = RGB(255, 255, 255),
        .panel       = RGB(254, 244, 243),
        .ink         = RGB(241, 76, 56),
        .ink_dim     = RGB(247, 151, 140),
        .ink_mute    = RGB(250, 187, 179),
        .rule        = RGB(249, 174, 165),
        .accent      = RGB(241, 76, 56),
        .accent_ink  = RGB(255, 255, 255),
        .sel_fill    = RGB(241, 76, 56),
        .sel_ink     = RGB(255, 255, 255),
        .meter_on    = RGB(241, 76, 56),
        .meter_off   = RGB(252, 210, 205),
        .grid        = RGBA(241, 76, 56, 18),
        .cover_ink   = RGB(241, 76, 56),
        .cover_bg    = RGB(255, 255, 255),
        .cover_invert = 0,
    },
};

const Theme *g_theme = &THEME_TABLE[ACTIVE_THEME];
static ThemeId g_theme_id = ACTIVE_THEME;

void theme_set(ThemeId id)
{
    if (id >= 0 && id < THEME_COUNT) {
        g_theme_id = id;
        g_theme = &THEME_TABLE[id];
    }
}

ThemeId theme_current(void)
{
    return g_theme_id;
}
