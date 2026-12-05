#include <pspgu.h>
#include <string.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include "text.h"
#include "gfx.h"
#include "theme.h"
#include "font_plex.h"
#include "font_sans.h"
#include "font_win95.h"
#include "font_gramo.h"

#define FT_CELL_W  32
#define FT_CELL_H  32
#define FT_COLS    16
#define FT_ROWS    8
#define FT_CACHE_N (FT_COLS * FT_ROWS)

#define NUM_FACES  5
#define NUM_SIZES  3

typedef struct {
    Texture *tex;
    int cw, ch;
    int aw;
    const unsigned char *adv;
} GFont;

typedef struct {
    unsigned int  code;
    unsigned char font_sz;
    unsigned char used;
    unsigned char adv;
    unsigned int  tick;
} FTGlyphSlot;

typedef struct {
    unsigned int  code;
    unsigned char is_ft;
    unsigned char adv;
} TGlyph;

static GFont F[NUM_FACES][NUM_SIZES];
static int   g_face        = FACE_SANS;
static int   g_force_win95 = 0;

static inline int active_face(void)
{
    return g_force_win95 ? FACE_WIN95 : g_face;
}

static FT_Library   g_ft_lib   = NULL;
static FT_Face      g_ft_face  = NULL;
static int          g_ft_ready = 0;
static Texture     *g_ft_tex   = NULL;
static FTGlyphSlot  g_ft_cache[FT_CACHE_N];
static unsigned int g_ft_tick  = 0;

typedef struct { float u, v; unsigned int color; float x, y, z; } GVtx;

static int face_has_vi(int face)
{
    return (face == FACE_SANS || face == FACE_WIN95 || face == FACE_GRAMO);
}

static Texture *build_atlas(const unsigned char *cov, int w, int h)
{
    Texture *t = tex_create(w, h);
    int y, x;
    if (!t) return NULL;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned int a = cov[y * w + x];
            t->data[y * t->tw + x] = (a << 24) | 0x00FFFFFFu;
        }
    tex_upload(t);
    return t;
}

static void set_font(int face, int sz, const unsigned char *cov, int w, int h,
                     int cw, int ch, const unsigned char *adv)
{
    F[face][sz].tex = build_atlas(cov, w, h);
    F[face][sz].cw  = cw;
    F[face][sz].ch  = ch;
    F[face][sz].aw  = w;
    F[face][sz].adv = adv;
}

void text_init(void)
{
    set_font(FACE_PLEX,  F_SM, plex_sm,  PLEX_SM_W,  PLEX_SM_H,  PLEX_SM_CW,  PLEX_SM_CH,  NULL);
    set_font(FACE_PLEX,  F_LG, plex_lg,  PLEX_LG_W,  PLEX_LG_H,  PLEX_LG_CW,  PLEX_LG_CH,  NULL);
    F[FACE_PLEX][F_MD] = F[FACE_PLEX][F_SM];

    set_font(FACE_PIXEL, F_SM, pixel_sm, PIX_SM_W,   PIX_SM_H,   PIX_SM_CW,   PIX_SM_CH,   pixel_sm_adv);
    set_font(FACE_PIXEL, F_LG, pixel_lg, PIX_LG_W,   PIX_LG_H,   PIX_LG_CW,   PIX_LG_CH,   pixel_lg_adv);
    F[FACE_PIXEL][F_MD] = F[FACE_PIXEL][F_SM];

    set_font(FACE_SANS,  F_SM, sans_sm,  SANS_SM_W,  SANS_SM_H,  SANS_SM_CW,  SANS_SM_CH,  sans_sm_adv);
    set_font(FACE_SANS,  F_LG, sans_lg,  SANS_LG_W,  SANS_LG_H,  SANS_LG_CW,  SANS_LG_CH,  sans_lg_adv);
    F[FACE_SANS][F_MD] = F[FACE_SANS][F_SM];

    set_font(FACE_WIN95, F_SM, win95_sm, WIN95_SM_W, WIN95_SM_H, WIN95_SM_CW, WIN95_SM_CH, win95_sm_adv);
    set_font(FACE_WIN95, F_MD, win95_md, WIN95_MD_W, WIN95_MD_H, WIN95_MD_CW, WIN95_MD_CH, win95_md_adv);
    set_font(FACE_WIN95, F_LG, win95_lg, WIN95_LG_W, WIN95_LG_H, WIN95_LG_CW, WIN95_LG_CH, win95_lg_adv);

    set_font(FACE_GRAMO, F_SM, gramo_sm, GRAMO_SM_W, GRAMO_SM_H, GRAMO_SM_CW, GRAMO_SM_CH, gramo_sm_adv);
    set_font(FACE_GRAMO, F_MD, gramo_md, GRAMO_MD_W, GRAMO_MD_H, GRAMO_MD_CW, GRAMO_MD_CH, gramo_md_adv);
    set_font(FACE_GRAMO, F_LG, gramo_lg, GRAMO_LG_W, GRAMO_LG_H, GRAMO_LG_CW, GRAMO_LG_CH, gramo_lg_adv);

    memset(g_ft_cache, 0, sizeof(g_ft_cache));
    g_ft_tick  = 0;
    g_ft_ready = 0;
    if (FT_Init_FreeType(&g_ft_lib) == 0) {
        if (FT_New_Face(g_ft_lib, "assets/fallback.ttf", 0, &g_ft_face) != 0)
            if (FT_New_Face(g_ft_lib, "ms0:/PSP/GAME/PocketAmp/assets/fallback.ttf", 0, &g_ft_face) != 0)
                FT_New_Face(g_ft_lib, "ms0:/PSP/GAME/2TUFFwav/assets/fallback.ttf", 0, &g_ft_face);
        if (g_ft_face) {
            g_ft_tex = tex_create(FT_COLS * FT_CELL_W, FT_ROWS * FT_CELL_H);
            if (g_ft_tex) {
                memset(g_ft_tex->data, 0,
                       (size_t)g_ft_tex->tw * (size_t)g_ft_tex->th * sizeof(uint32_t));
                tex_upload(g_ft_tex);
                g_ft_ready = 1;
            }
        }
    }
}

void text_shutdown(void)
{
    int face, sz;
    for (face = 0; face < NUM_FACES; face++) {
        Texture *sm_tex = F[face][F_SM].tex;
        for (sz = 0; sz < NUM_SIZES; sz++) {
            if (F[face][sz].tex) {
                if (sz == F_MD && F[face][sz].tex == sm_tex) {
                    F[face][sz].tex = NULL;
                    continue;
                }
                tex_free(F[face][sz].tex);
                F[face][sz].tex = NULL;
            }
        }
    }
    if (g_ft_tex)  { tex_free(g_ft_tex); g_ft_tex = NULL; }
    if (g_ft_face) { FT_Done_Face(g_ft_face); g_ft_face = NULL; }
    if (g_ft_lib)  { FT_Done_FreeType(g_ft_lib); g_ft_lib = NULL; }
    g_ft_ready = 0;
}

void text_set_face(FontFace face)
{
    if (face == FACE_PLEX || face == FACE_PIXEL || face == FACE_SANS ||
        face == FACE_WIN95 || face == FACE_GRAMO)
        g_face = face;
}
FontFace text_current_face(void) { return (FontFace)g_face; }
void text_set_force_win95(int on) { g_force_win95 = on ? 1 : 0; }

/* Decodes one UTF-8 codepoint from *ps and advances *ps. */
static unsigned int utf8_decode_next(const unsigned char **ps)
{
    const unsigned char *p = *ps;
    unsigned int c = p[0];

    if (c == 0) return 0;
    if (c < 0x80) {
        *ps = p + 1;
        return c;
    }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *ps = p + 2;
        return ((c & 0x1F) << 6) | (p[1] & 0x3F);
    }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *ps = p + 3;
        return ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
    }
    if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *ps = p + 4;
        return ((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) |
               ((p[2] & 0x3F) << 6)  | (p[3] & 0x3F);
    }
    /* Invalid or stray UTF-8 byte: advance by 1 byte */
    *ps = p + 1;
    return 0xFFFDu;
}

static int vi_lookup_slot(unsigned int u)
{
    int lo = 0, hi = (int)(sizeof(VI_GLYPH_MAP) / sizeof(VI_GLYPH_MAP[0])) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        unsigned int code = VI_GLYPH_MAP[mid].code;
        if (code == u) return (int)VI_GLYPH_MAP[mid].slot;
        if (code < u)  lo = mid + 1;
        else           hi = mid - 1;
    }
    return -1;
}

static int vi_combine_nfd(unsigned char base_slot, unsigned int mark)
{
    int i, n = (int)(sizeof(VI_NFD_MAP) / sizeof(VI_NFD_MAP[0]));
    for (i = 0; i < n; i++) {
        if (VI_NFD_MAP[i].base_slot == base_slot && VI_NFD_MAP[i].mark == mark)
            return (int)VI_NFD_MAP[i].out_slot;
    }
    return -1;
}

/* Maps a Unicode codepoint to printable ASCII (or 0 if it is a combining mark
 * such as macOS NFD Vietnamese diacritics that should be stripped). */
static int unicode_to_ascii_char(unsigned int u)
{
    if (u < 0x80)
        return (u >= 0x20 && u < 0x7F) ? (int)u : (int)u;

    /* Combining diacritical marks (macOS NFD accents, tone marks, horn, breve,
     * dot-below, zero-width space, UTF-8 BOM) -> skip completely */
    if ((u >= 0x0300 && u <= 0x036F) ||
        (u >= 0x1AB0 && u <= 0x1AFF) ||
        (u >= 0x1DC0 && u <= 0x1DFF) ||
        (u >= 0x20D0 && u <= 0x20FF) ||
        (u >= 0xFE20 && u <= 0xFE2F) ||
        (u >= 0x200B && u <= 0x200F) ||
        u == 0xFEFF)
        return 0;

    /* Vietnamese Latin Extended Additional block (U+1EA0..U+1EF9):
     * Even codepoints are uppercase, odd codepoints are lowercase. */
    if (u >= 0x1EA0 && u <= 0x1EB7) return (u & 1) ? 'a' : 'A';
    if (u >= 0x1EB8 && u <= 0x1EC7) return (u & 1) ? 'e' : 'E';
    if (u >= 0x1EC8 && u <= 0x1ECB) return (u & 1) ? 'i' : 'I';
    if (u >= 0x1ECC && u <= 0x1EE3) return (u & 1) ? 'o' : 'O';
    if (u >= 0x1EE4 && u <= 0x1EF1) return (u & 1) ? 'u' : 'U';
    if (u >= 0x1EF2 && u <= 0x1EF9) return (u & 1) ? 'y' : 'Y';

    /* Latin-1 Supplement (U+00A0..U+00FF) */
    if (u == 0x00A0) return ' ';
    if (u >= 0x00C0 && u <= 0x00C6) return 'A';
    if (u == 0x00C7) return 'C';
    if (u >= 0x00C8 && u <= 0x00CB) return 'E';
    if (u >= 0x00CC && u <= 0x00CF) return 'I';
    if (u == 0x00D0) return 'D';
    if (u == 0x00D1) return 'N';
    if ((u >= 0x00D2 && u <= 0x00D6) || u == 0x00D8) return 'O';
    if (u >= 0x00D9 && u <= 0x00DC) return 'U';
    if (u == 0x00DD) return 'Y';
    if (u == 0x00DF) return 's';
    if (u >= 0x00E0 && u <= 0x00E6) return 'a';
    if (u == 0x00E7) return 'c';
    if (u >= 0x00E8 && u <= 0x00EB) return 'e';
    if (u >= 0x00EC && u <= 0x00EF) return 'i';
    if (u == 0x00F0) return 'd';
    if (u == 0x00F1) return 'n';
    if ((u >= 0x00F2 && u <= 0x00F6) || u == 0x00F8) return 'o';
    if (u >= 0x00F9 && u <= 0x00FC) return 'u';
    if (u == 0x00FD || u == 0x00FF) return 'y';

    /* Latin Extended-A & Extended-B (Vietnamese Ă/ă, Đ/đ, Ĩ/ĩ, Ũ/ũ, Ơ/ơ, Ư/ư
     * and European accented letters) */
    switch (u) {
        case 0x0100: case 0x0102: case 0x0104: case 0x01CD: return 'A';
        case 0x0101: case 0x0103: case 0x0105: case 0x01CE: return 'a';
        case 0x0106: case 0x0108: case 0x010A: case 0x010C: return 'C';
        case 0x0107: case 0x0109: case 0x010B: case 0x010D: return 'c';
        case 0x010E: case 0x0110: return 'D'; /* Đ */
        case 0x010F: case 0x0111: return 'd'; /* đ */
        case 0x0112: case 0x0114: case 0x0116: case 0x0118: case 0x011A: return 'E';
        case 0x0113: case 0x0115: case 0x0117: case 0x0119: case 0x011B: return 'e';
        case 0x011C: case 0x011E: case 0x0120: case 0x0122: return 'G';
        case 0x011D: case 0x011F: case 0x0121: case 0x0123: return 'g';
        case 0x0124: case 0x0126: return 'H';
        case 0x0125: case 0x0127: return 'h';
        case 0x0128: case 0x012A: case 0x012C: case 0x012E: case 0x0130: case 0x01CF: return 'I'; /* Ĩ */
        case 0x0129: case 0x012B: case 0x012D: case 0x012F: case 0x0131: case 0x01D0: return 'i'; /* ĩ */
        case 0x0134: return 'J';
        case 0x0135: return 'j';
        case 0x0136: return 'K';
        case 0x0137: return 'k';
        case 0x0139: case 0x013B: case 0x013D: case 0x013F: case 0x0141: return 'L';
        case 0x013A: case 0x013C: case 0x013E: case 0x0140: case 0x0142: return 'l';
        case 0x0143: case 0x0145: case 0x0147: return 'N';
        case 0x0144: case 0x0146: case 0x0148: return 'n';
        case 0x014C: case 0x014E: case 0x0150: case 0x01A0: case 0x01D1: return 'O'; /* Ơ */
        case 0x014D: case 0x014F: case 0x0151: case 0x01A1: case 0x01D2: return 'o'; /* ơ */
        case 0x0154: case 0x0156: case 0x0158: return 'R';
        case 0x0155: case 0x0157: case 0x0159: return 'r';
        case 0x015A: case 0x015C: case 0x015E: case 0x0160: case 0x0218: return 'S';
        case 0x015B: case 0x015D: case 0x015F: case 0x0161: case 0x0219: return 's';
        case 0x0162: case 0x0164: case 0x0166: case 0x021A: return 'T';
        case 0x0163: case 0x0165: case 0x0167: case 0x021B: return 't';
        case 0x0168: case 0x016A: case 0x016C: case 0x016E: case 0x0170: case 0x0172:
        case 0x01AF: case 0x01D3: return 'U'; /* Ũ, Ư */
        case 0x0169: case 0x016B: case 0x016D: case 0x016F: case 0x0171: case 0x0173:
        case 0x01B0: case 0x01D4: return 'u'; /* ũ, ư */
        case 0x0174: return 'W';
        case 0x0175: return 'w';
        case 0x0176: case 0x0178: return 'Y';
        case 0x0177: return 'y';
        case 0x0179: case 0x017B: case 0x017D: return 'Z';
        case 0x017A: case 0x017C: case 0x017E: return 'z';

        /* Common Unicode dashes, quotes, ellipsis, middle dot & bullet */
        case 0x2010: case 0x2011: case 0x2012:
        case 0x2013: case 0x2014: case 0x2015: case 0x2212: return '-';
        case 0x2018: case 0x2019: case 0x201A: case 0x201B: return '\'';
        case 0x201C: case 0x201D: case 0x201E: case 0x201F:
        case 0x00AB: case 0x00BB: return '"';
        case 0x2026: return '.';
        case 0x00B7: case 0x2022: case 0x2027: case 0x2219: case 0x25CF: return 0x12; /* GC_DOT */
        default: break;
    }

    return '?';
}

/* Encodes a UTF-8 string into glyph indices for the currently active font face.
 * When FACE_SANS or FACE_WIN95 is active, preserves full Vietnamese diacritics
 * (both NFC and macOS NFD). When FACE_PLEX or FACE_PIXEL is active, folds to 7-bit ASCII. */
static int text_encode_glyphs(const char *src, unsigned char *dst, int dstsz)
{
    const unsigned char *p = (const unsigned char *)src;
    int af = active_face();
    int o = 0;

    if (!dst || dstsz <= 0) return 0;
    dst[0] = '\0';
    if (!src) return 0;

    while (*p && o < dstsz - 1) {
        unsigned int u = utf8_decode_next(&p);
        int ch;
        if (u == 0) break;

        if (face_has_vi(af)) {
            if (u < 0x80) {
                dst[o++] = (unsigned char)u;
                continue;
            }
            /* Check if u is an NFD combining mark that combines with previous glyph */
            if (o > 0 && u >= 0x0300 && u <= 0x036F) {
                int comb = vi_combine_nfd(dst[o - 1], u);
                if (comb > 0) {
                    dst[o - 1] = (unsigned char)comb;
                    continue;
                }
            }
            /* Check if u is a precomposed Vietnamese character */
            {
                int slot = vi_lookup_slot(u);
                if (slot > 0) {
                    dst[o++] = (unsigned char)slot;
                    continue;
                }
            }
        }

        ch = unicode_to_ascii_char(u);
        if (ch == 0) continue; /* skip combining diacritical mark */
        dst[o++] = (unsigned char)ch;
    }
    dst[o] = '\0';
    return o;
}

int text_to_ascii(const char *src, char *dst, int dstsz)
{
    return text_encode_glyphs(src, (unsigned char *)dst, dstsz);
}

static int glyph_adv(const GFont *fn, unsigned int c)
{
    unsigned int max_c = face_has_vi(active_face()) ? 256u : 128u;
    if (c >= max_c) c = '?';
    return fn->adv ? fn->adv[c] : fn->cw;
}

static int ft_lookup_or_render(unsigned int u, Font f, int *out_slot)
{
    int i, empty = -1, lru = 0;
    unsigned int min_tick = 0xFFFFFFFFu;
    FT_UInt gi;
    int px_sz, base_y, cell_x, cell_y, dst_x0, dst_y0, row, col, adv;
    int af = active_face();
    FT_Bitmap *bm;

    if (!g_ft_ready || !g_ft_face || !g_ft_tex)
        return -1;

    for (i = 0; i < FT_CACHE_N; i++) {
        if (g_ft_cache[i].used) {
            if (g_ft_cache[i].code == u && g_ft_cache[i].font_sz == (unsigned char)f) {
                g_ft_cache[i].tick = ++g_ft_tick;
                if (out_slot) *out_slot = i;
                return (int)g_ft_cache[i].adv;
            }
            if (g_ft_cache[i].tick < min_tick) {
                min_tick = g_ft_cache[i].tick;
                lru = i;
            }
        } else if (empty < 0) {
            empty = i;
        }
    }

    gi = FT_Get_Char_Index(g_ft_face, (FT_ULong)u);
    if (gi == 0) return -1;

    if (af == FACE_GRAMO) {
        px_sz  = (f == F_LG) ? 15 : ((f == F_MD) ? 12 : 9);
        base_y = (f == F_LG) ? 16 : ((f == F_MD) ? 13 : 10);
    } else if (af == FACE_WIN95 && f == F_MD) {
        px_sz  = 10;
        base_y = 11;
    } else {
        px_sz  = (f == F_LG) ? 20 : 12;
        base_y = (f == F_LG) ? 23 : 14;
    }
    FT_Set_Pixel_Sizes(g_ft_face, 0, (FT_UInt)px_sz);
    if (FT_Load_Glyph(g_ft_face, gi, FT_LOAD_RENDER) != 0)
        return -1;

    i = (empty >= 0) ? empty : lru;
    cell_x = (i % FT_COLS) * FT_CELL_W;
    cell_y = (i / FT_COLS) * FT_CELL_H;

    for (row = 0; row < FT_CELL_H; row++)
        memset(&g_ft_tex->data[(cell_y + row) * g_ft_tex->tw + cell_x], 0,
               FT_CELL_W * sizeof(uint32_t));

    bm = &g_ft_face->glyph->bitmap;
    dst_x0 = g_ft_face->glyph->bitmap_left;
    if (dst_x0 < 0) dst_x0 = 0;
    dst_y0 = base_y - g_ft_face->glyph->bitmap_top;

    for (row = 0; row < (int)bm->rows; row++) {
        int ty = dst_y0 + row;
        if (ty < 0 || ty >= FT_CELL_H) continue;
        for (col = 0; col < (int)bm->width; col++) {
            int tx = dst_x0 + col;
            unsigned int a;
            if (tx < 0 || tx >= FT_CELL_W) continue;
            a = bm->buffer[row * bm->pitch + col];
            if (a > 0)
                g_ft_tex->data[(cell_y + ty) * g_ft_tex->tw + (cell_x + tx)] =
                    (a << 24) | 0x00FFFFFFu;
        }
    }
    tex_upload(g_ft_tex);

    adv = (int)(g_ft_face->glyph->advance.x >> 6);
    if (adv < 1) adv = px_sz;

    g_ft_cache[i].code    = u;
    g_ft_cache[i].font_sz = (unsigned char)f;
    g_ft_cache[i].used    = 1;
    g_ft_cache[i].adv     = (unsigned char)(adv > 255 ? 255 : adv);
    g_ft_cache[i].tick    = ++g_ft_tick;

    if (out_slot) *out_slot = i;
    return adv;
}

static int text_encode_tglyphs(Font f, const char *src, TGlyph *dst, int max_n)
{
    int af = active_face();
    const GFont *fn = &F[af][f];
    const unsigned char *p = (const unsigned char *)src;
    int o = 0;

    if (!dst || max_n <= 0 || !src) return 0;

    while (*p && o < max_n) {
        unsigned int u = utf8_decode_next(&p);
        int ch, ft_adv;
        if (u == 0) break;

        if (u < 0x80) {
            dst[o].code  = u;
            dst[o].is_ft = 0;
            dst[o].adv   = (unsigned char)glyph_adv(fn, u);
            o++;
            continue;
        }

        if (face_has_vi(af)) {
            if (af == FACE_GRAMO && u == 0x2026) {
                dst[o].code  = 30;
                dst[o].is_ft = 0;
                dst[o].adv   = (unsigned char)glyph_adv(fn, 30);
                o++;
                continue;
            }
            if (o > 0 && !dst[o - 1].is_ft && u >= 0x0300 && u <= 0x036F) {
                int comb = vi_combine_nfd((unsigned char)dst[o - 1].code, u);
                if (comb > 0) {
                    dst[o - 1].code = (unsigned int)comb;
                    dst[o - 1].adv  = (unsigned char)glyph_adv(fn, (unsigned int)comb);
                    continue;
                }
            }
            {
                int slot = vi_lookup_slot(u);
                if (slot > 0) {
                    dst[o].code  = (unsigned int)slot;
                    dst[o].is_ft = 0;
                    dst[o].adv   = (unsigned char)glyph_adv(fn, (unsigned int)slot);
                    o++;
                    continue;
                }
            }
        }

        /* Skip combining marks / zero-width characters */
        if ((u >= 0x0300 && u <= 0x036F) ||
            (u >= 0x1AB0 && u <= 0x1AFF) ||
            (u >= 0x1DC0 && u <= 0x1DFF) ||
            (u >= 0x20D0 && u <= 0x20FF) ||
            (u >= 0xFE20 && u <= 0xFE2F) ||
            (u >= 0x200B && u <= 0x200F) ||
            u == 0xFEFF)
            continue;

        ft_adv = ft_lookup_or_render(u, f, NULL);
        if (ft_adv >= 0) {
            dst[o].code  = u;
            dst[o].is_ft = 1;
            dst[o].adv   = (unsigned char)(ft_adv > 255 ? 255 : ft_adv);
            o++;
            continue;
        }

        ch = unicode_to_ascii_char(u);
        if (ch == 0) continue;
        dst[o].code  = (unsigned int)ch;
        dst[o].is_ft = 0;
        dst[o].adv   = (unsigned char)glyph_adv(fn, (unsigned int)ch);
        o++;
    }
    return o;
}

static void draw_tglyphs(Font f, int x, int y, unsigned int col,
                         const TGlyph *g, int n, float scale, int scaled_flt)
{
    int af = active_face();
    const GFont *fn = &F[af][f];
    unsigned int max_c = face_has_vi(af) ? 256u : 128u;
    int i = 0;
    float pen = (float)x;

    if (!fn->tex || n <= 0) return;

    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);

    while (i < n) {
        int run_ft = g[i].is_ft;
        int run_end = i;
        int run_n, k = 0;
        GVtx *v;
        Texture *tex;
        int cw, ch, flt;

        while (run_end < n && g[run_end].is_ft == run_ft)
            run_end++;
        run_n = run_end - i;

        if (run_ft && g_ft_tex) {
            tex = g_ft_tex;
            cw  = FT_CELL_W;
            ch  = fn->ch;
            flt = (scale < 0.99f) ? GU_LINEAR
                                  : ((af == FACE_WIN95) ? GU_NEAREST : GU_LINEAR);
        } else {
            tex = fn->tex;
            cw  = fn->cw;
            ch  = fn->ch;
            if (scale < 0.99f) {
                flt = GU_LINEAR;
            } else {
                flt = scaled_flt ? ((af == FACE_WIN95) ? GU_NEAREST : GU_LINEAR)
                                 : ((af == FACE_SANS || af == FACE_GRAMO) ? GU_LINEAR : GU_NEAREST);
            }
        }

        v = (GVtx *)sceGuGetMemory(2 * run_n * sizeof(GVtx));
        for (; i < run_end; i++) {
            int gx, gy;
            if (run_ft && g_ft_tex) {
                int slot = 0;
                ft_lookup_or_render(g[i].code, f, &slot);
                gx = (slot % FT_COLS) * FT_CELL_W;
                gy = (slot / FT_COLS) * FT_CELL_H;
            } else {
                unsigned int c = g[i].code;
                if (c >= max_c) c = '?';
                gx = (c % PLEX_COLS) * fn->cw;
                gy = (c / PLEX_COLS) * fn->ch;
            }
            v[k].u = (float)gx;      v[k].v = (float)gy;
            v[k].color = col;        v[k].x = pen;              v[k].y = (float)y;             v[k].z = 0;
            v[k + 1].u = (float)(gx + cw); v[k + 1].v = (float)(gy + ch);
            v[k + 1].color = col;    v[k + 1].x = pen + cw * scale; v[k + 1].y = (float)y + ch * scale; v[k + 1].z = 0;
            k += 2;
            pen += (float)g[i].adv * scale;
        }

        sceGuTexImage(0, tex->tw, tex->th, tex->tw, tex->data);
        sceGuTexFilter(flt, flt);
        sceGuDrawArray(GU_SPRITES,
                       GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                       2 * run_n, 0, v);
    }

    sceGuDisable(GU_TEXTURE_2D);
}

int font_cw(Font f)
{
    int af = active_face();
    if (af == FACE_GRAMO) return F[FACE_GRAMO][f].cw;
    if (af == FACE_WIN95 && f == F_MD) return F[FACE_WIN95][F_MD].cw;
    return F[FACE_PLEX][f].cw;
}

int font_ch(Font f)
{
    int af = active_face();
    if (af == FACE_GRAMO) return F[FACE_GRAMO][f].ch;
    if (af == FACE_WIN95 && f == F_MD) return F[FACE_WIN95][F_MD].ch;
    return F[FACE_PLEX][f].ch;
}

int text_w(Font f, const char *s)
{
    TGlyph g[256];
    int n, i, w = 0;

    if (!s) return 0;
    n = text_encode_tglyphs(f, s, g, 256);
    for (i = 0; i < n; i++)
        w += g[i].adv;
    return w;
}

void text_put(Font f, int x, int y, unsigned int col, const char *s)
{
    TGlyph g[256];
    int n;

    if (!s) return;
    n = text_encode_tglyphs(f, s, g, 256);
    draw_tglyphs(f, x, y, col, g, n, 1.0f, 0);
}

void text_put_scaled(Font f, int x, int y, unsigned int col, const char *s, float scale)
{
    TGlyph g[256];
    int n;

    if (!s) return;
    n = text_encode_tglyphs(f, s, g, 256);
    draw_tglyphs(f, x, y, col, g, n, scale, 1);
}

void text_put_center(Font f, int cx, int y, unsigned int col, const char *s)
{
    text_put(f, cx - text_w(f, s) / 2, y, col, s);
}

void text_put_right(Font f, int x_right, int y, unsigned int col, const char *s)
{
    text_put(f, x_right - text_w(f, s), y, col, s);
}

void text_put_clip(Font f, int x, int y, unsigned int col, const char *s, int maxw)
{
    int af = active_face();
    const GFont *fn = &F[af][f];
    TGlyph g[256];
    int n, i, w = 0, dotw, keep;

    if (maxw <= 0 || !s || !fn->tex) return;
    n = text_encode_tglyphs(f, s, g, 256);
    if (n <= 0) return;

    for (i = 0; i < n; i++)
        w += g[i].adv;

    if (w > maxw) {
        if (af == FACE_GRAMO) {
            int fade_chars = 3;
            keep = 0; w = 0;
            for (i = 0; i < n && keep < 255; i++) {
                if (w + g[i].adv > maxw) break;
                w += g[i].adv;
                keep++;
            }
            if (keep <= 0) return;
            if (keep <= fade_chars) {
                draw_tglyphs(f, x, y, col, g, keep, 1.0f, 0);
                return;
            }
            {
                int main_n = keep - fade_chars;
                int pen_x = x;
                unsigned int base_a = (col >> 24) & 0xFFu;
                unsigned int rgb = col & 0x00FFFFFFu;
                for (i = 0; i < main_n; i++)
                    pen_x += g[i].adv;
                draw_tglyphs(f, x, y, col, g, main_n, 1.0f, 0);
                for (i = 0; i < fade_chars; i++) {
                    static const float fade_f[3] = { 0.68f, 0.40f, 0.16f };
                    unsigned int fa = (unsigned int)((float)base_a * fade_f[i] + 0.5f);
                    unsigned int fcol = rgb | (fa << 24);
                    draw_tglyphs(f, pen_x, y, fcol, &g[main_n + i], 1, 1.0f, 0);
                    pen_x += g[main_n + i].adv;
                }
                return;
            }
        } else {
            int dadv = glyph_adv(fn, '.');
            dotw = 2 * dadv;
            w = 0; keep = 0;
            for (i = 0; i < n && keep < 254; i++) {
                if (w + g[i].adv > maxw - dotw) break;
                w += g[i].adv;
                keep++;
            }
            g[keep].code  = '.'; g[keep].is_ft  = 0; g[keep].adv  = (unsigned char)dadv;
            g[keep + 1].code = '.'; g[keep + 1].is_ft = 0; g[keep + 1].adv = (unsigned char)dadv;
            n = keep + 2;
        }
    }

    draw_tglyphs(f, x, y, col, g, n, 1.0f, 0);
}
