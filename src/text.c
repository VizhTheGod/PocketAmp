#include <pspgu.h>
#include <string.h>

#include "text.h"
#include "gfx.h"
#include "theme.h"
#include "font_plex.h"

typedef struct {
    Texture *tex;
    int cw, ch;
    int aw;
    const unsigned char *adv;
} GFont;

static GFont F[2][2];
static int   g_face = FACE_PLEX;

typedef struct { float u, v; unsigned int color; float x, y, z; } GVtx;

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
    set_font(FACE_PLEX,  F_SM, plex_sm, PLEX_SM_W, PLEX_SM_H, PLEX_SM_CW, PLEX_SM_CH, NULL);
    set_font(FACE_PLEX,  F_LG, plex_lg, PLEX_LG_W, PLEX_LG_H, PLEX_LG_CW, PLEX_LG_CH, NULL);

    set_font(FACE_PIXEL, F_SM, pixel_sm, PIX_SM_W, PIX_SM_H, PIX_SM_CW, PIX_SM_CH, pixel_sm_adv);
    set_font(FACE_PIXEL, F_LG, pixel_lg, PIX_LG_W, PIX_LG_H, PIX_LG_CW, PIX_LG_CH, pixel_lg_adv);
}

void text_shutdown(void)
{
    int face, sz;
    for (face = 0; face < 2; face++)
        for (sz = 0; sz < 2; sz++) {
            tex_free(F[face][sz].tex); F[face][sz].tex = NULL;
        }
}

void text_set_face(FontFace face)
{
    if (face == FACE_PLEX || face == FACE_PIXEL) g_face = face;
}
FontFace text_current_face(void) { return (FontFace)g_face; }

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

/* Maps a Unicode codepoint to printable ASCII (or 0 if it is a combining mark
 * such as macOS NFD Vietnamese diacritics that should be stripped). */
static int unicode_to_ascii_char(unsigned int u)
{
    if (u < 0x80)
        return (u >= 0x20 && u < 0x7F) ? (int)u : ' ';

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

        /* Common Unicode dashes, quotes, ellipsis */
        case 0x2010: case 0x2011: case 0x2012:
        case 0x2013: case 0x2014: case 0x2015: case 0x2212: return '-';
        case 0x2018: case 0x2019: case 0x201A: case 0x201B: return '\'';
        case 0x201C: case 0x201D: case 0x201E: case 0x201F:
        case 0x00AB: case 0x00BB: return '"';
        case 0x2026: return '.';
        default: break;
    }

    return '?';
}

int text_to_ascii(const char *src, char *dst, int dstsz)
{
    const unsigned char *p = (const unsigned char *)src;
    int o = 0;

    if (!dst || dstsz <= 0) return 0;
    dst[0] = '\0';
    if (!src) return 0;

    while (*p && o < dstsz - 1) {
        unsigned int u = utf8_decode_next(&p);
        int ch;
        if (u == 0) break;
        ch = unicode_to_ascii_char(u);
        if (ch == 0) continue; /* skip combining diacritical mark */
        dst[o++] = (char)ch;
    }
    dst[o] = '\0';
    return o;
}

static int glyph_adv(const GFont *fn, unsigned int c)
{
    if (c >= 128) c = '?';
    return fn->adv ? fn->adv[c] : fn->cw;
}

int font_cw(Font f) { return F[FACE_PLEX][f].cw; }
int font_ch(Font f) { return F[FACE_PLEX][f].ch; }

int text_w(Font f, const char *s)
{
    const GFont *fn = &F[g_face][f];
    char clean[512];
    int n, i, w = 0;

    if (!s) return 0;
    n = text_to_ascii(s, clean, (int)sizeof(clean));
    if (!fn->adv) return n * fn->cw;
    for (i = 0; i < n; i++)
        w += glyph_adv(fn, (unsigned char)clean[i]);
    return w;
}

void text_put(Font f, int x, int y, unsigned int col, const char *s)
{
    char clean[512];
    const unsigned char *p = (const unsigned char *)clean;
    GFont *fn = &F[g_face][f];
    int n, i, k = 0;
    float pen = (float)x;
    GVtx *v;

    if (!fn->tex || !s) return;
    n = text_to_ascii(s, clean, (int)sizeof(clean));
    if (n <= 0) return;

    v = (GVtx *)sceGuGetMemory(2 * n * sizeof(GVtx));
    for (i = 0; i < n; i++) {
        unsigned int c = p[i];
        int gx, gy;
        if (c >= 128) c = '?';
        gx = (c % PLEX_COLS) * fn->cw;
        gy = (c / PLEX_COLS) * fn->ch;
        v[k].u = (float)gx;          v[k].v = (float)gy;
        v[k].color = col;            v[k].x = pen;            v[k].y = (float)y;       v[k].z = 0;
        v[k + 1].u = (float)(gx + fn->cw); v[k + 1].v = (float)(gy + fn->ch);
        v[k + 1].color = col;        v[k + 1].x = pen + fn->cw; v[k + 1].y = (float)(y + fn->ch); v[k + 1].z = 0;
        k += 2;
        pen += (float)glyph_adv(fn, c);
    }

    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, fn->tex->tw, fn->tex->th, fn->tex->tw, fn->tex->data);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuDrawArray(GU_SPRITES,
                   GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                   2 * n, 0, v);
    sceGuDisable(GU_TEXTURE_2D);
}

void text_put_scaled(Font f, int x, int y, unsigned int col, const char *s, float scale)
{
    char clean[512];
    const unsigned char *p = (const unsigned char *)clean;
    GFont *fn = &F[g_face][f];
    int n, i, k = 0;
    float pen = (float)x;
    float dw = fn->cw * scale;
    float dh = fn->ch * scale;
    GVtx *v;

    if (!fn->tex || !s) return;
    n = text_to_ascii(s, clean, (int)sizeof(clean));
    if (n <= 0) return;

    v = (GVtx *)sceGuGetMemory(2 * n * sizeof(GVtx));
    for (i = 0; i < n; i++) {
        unsigned int c = p[i];
        int gx, gy;
        if (c >= 128) c = '?';
        gx = (c % PLEX_COLS) * fn->cw;
        gy = (c / PLEX_COLS) * fn->ch;
        v[k].u = (float)gx;          v[k].v = (float)gy;
        v[k].color = col;            v[k].x = pen;            v[k].y = (float)y;        v[k].z = 0;
        v[k + 1].u = (float)(gx + fn->cw); v[k + 1].v = (float)(gy + fn->ch);
        v[k + 1].color = col;        v[k + 1].x = pen + dw;   v[k + 1].y = (float)y + dh; v[k + 1].z = 0;
        k += 2;
        pen += (float)glyph_adv(fn, c) * scale;
    }

    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, fn->tex->tw, fn->tex->th, fn->tex->tw, fn->tex->data);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuDrawArray(GU_SPRITES,
                   GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                   2 * n, 0, v);
    sceGuDisable(GU_TEXTURE_2D);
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
    const GFont *fn = &F[g_face][f];
    char clean[512];
    char buf[256];
    int n, i, w, dotw, keep;

    if (maxw <= 0 || !s) return;
    n = text_to_ascii(s, clean, (int)sizeof(clean));
    if (text_w(f, clean) <= maxw) { text_put(f, x, y, col, clean); return; }

    dotw = 2 * glyph_adv(fn, '.');
    w = 0; keep = 0;
    for (i = 0; i < n && keep < (int)sizeof(buf) - 3; i++) {
        int a = glyph_adv(fn, (unsigned char)clean[i]);
        if (w + a > maxw - dotw) break;
        w += a;
        buf[keep++] = clean[i];
    }
    buf[keep] = '.';
    buf[keep + 1] = '.';
    buf[keep + 2] = '\0';
    text_put(f, x, y, col, buf);
}
