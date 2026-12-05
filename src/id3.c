#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "id3.h"
#include "flac.h"
#include "m4a.h"
#include "opus.h"

#define MAX_TAG_BYTES (8 * 1024 * 1024)

static void strcpy_safe(char *dst, int dstsz, const char *src)
{
    int i = 0;
    if (dstsz <= 0) return;
    while (src[i] && i < dstsz - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int put_utf8(char *out, int *n, int size, unsigned int c)
{
    char tmp[4];
    int len;
    if (c < 0x80) {
        tmp[0] = (char)c;
        len = 1;
    } else if (c < 0x800) {
        tmp[0] = (char)(0xC0 | (c >> 6));
        tmp[1] = (char)(0x80 | (c & 0x3F));
        len = 2;
    } else if (c < 0x10000) {
        tmp[0] = (char)(0xE0 | (c >> 12));
        tmp[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        tmp[2] = (char)(0x80 | (c & 0x3F));
        len = 3;
    } else {
        tmp[0] = (char)(0xF0 | (c >> 18));
        tmp[1] = (char)(0x80 | ((c >> 12) & 0x3F));
        tmp[2] = (char)(0x80 | ((c >> 6) & 0x3F));
        tmp[3] = (char)(0x80 | (c & 0x3F));
        len = 4;
    }
    if (*n + len >= size) return 0;
    memcpy(out + *n, tmp, (size_t)len);
    *n += len;
    return 1;
}

static void copy_fixed_cp1251(char *dst, int dstsz, const char *src, int n)
{
    static const unsigned short CP1251_80_BF[64] = {
        0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
        0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
        0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x0020, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
        0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
        0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
        0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
        0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457
    };
    int o = 0, i;
    if (dstsz <= 0) return;
    for (i = 0; i < n && o < dstsz - 1; i++) {
        unsigned char c = (unsigned char)src[i];
        unsigned int u;
        if (c == 0) break;
        if (c < 0x20 || c == 0x7F) continue;
        if (c < 0x80) {
            u = c;
        } else if (c >= 0xC0) {
            u = 0x0410u + (c - 0xC0u);
        } else {
            u = CP1251_80_BF[c - 0x80u];
        }
        if (!put_utf8(dst, &o, dstsz, u)) break;
    }
    while (o > 0 && dst[o - 1] == ' ') o--;
    dst[o] = '\0';
}

static int looks_like_cp1251(const unsigned char *s, long len)
{
    int cyr_hi = 0, lat_hi = 0;
    long k;
    for (k = 0; k < len && s[k]; k++) {
        unsigned char c = s[k];
        if (c >= 0xC0 || c == 0xA8 || c == 0xB8) cyr_hi++;
        else if (c >= 0x80) lat_hi++;
    }
    /* Russian words in CP1251 consist almost entirely of 0xC0..0xFF (plus Ё/ё 0xA8/0xB8).
     * If there are 2+ Cyrillic-range bytes and they dominate high bytes, treat as CP1251. */
    return (cyr_hi >= 2 && cyr_hi >= lat_hi * 2);
}

static void copy_fixed(char *dst, int dstsz, const char *src, int n)
{
    int o = 0, i, looks_utf8 = 1, has_hi = 0;
    if (dstsz <= 0) return;
    for (i = 0; i < n && src[i]; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 0x80) {
            has_hi = 1;
            if ((c & 0xE0) == 0xC0 && i + 1 < n && ((unsigned char)src[i + 1] & 0xC0) == 0x80) {
                i++;
            } else if ((c & 0xF0) == 0xE0 && i + 2 < n &&
                       ((unsigned char)src[i + 1] & 0xC0) == 0x80 &&
                       ((unsigned char)src[i + 2] & 0xC0) == 0x80) {
                i += 2;
            } else {
                looks_utf8 = 0;
                break;
            }
        }
    }
    if (has_hi && !looks_utf8 && looks_like_cp1251((const unsigned char *)src, n)) {
        copy_fixed_cp1251(dst, dstsz, src, n);
        return;
    }
    for (i = 0; i < n && o < dstsz - 1; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == 0) break;
        if (c >= 0x20 && c != 0x7F)
            dst[o++] = (char)c;
    }
    while (o > 0 && dst[o - 1] == ' ') o--;
    dst[o] = '\0';
}

static int mime_is_jpeg(const char *s)
{
    int i;
    for (i = 0; s[i]; i++) {
        if (tolower((unsigned char)s[i]) == 'j' &&
            tolower((unsigned char)s[i + 1]) == 'p')
            return 1;
    }
    return 0;
}

static int mime_is_png(const char *s)
{
    int i;
    for (i = 0; s[i]; i++) {
        if (tolower((unsigned char)s[i]) == 'p' &&
            tolower((unsigned char)s[i + 1]) == 'n' &&
            tolower((unsigned char)s[i + 2]) == 'g')
            return 1;
    }
    return 0;
}

static void decode_text(int enc, const unsigned char *s, long len,
                        char *out, int outsz)
{
    int o = 0;
    long i = 0;

    if (outsz <= 0) return;
    out[0] = '\0';
    if (len < 0) len = 0;

    if (enc == 1 || enc == 2) {
        /* UTF-16 with BOM (1) or UTF-16BE (2) -> convert to UTF-8 */
        int be = (enc == 2);
        if (enc == 1 && len >= 2) {
            if (s[0] == 0xFF && s[1] == 0xFE)      { be = 0; i = 2; }
            else if (s[0] == 0xFE && s[1] == 0xFF) { be = 1; i = 2; }
        }
        for (; i + 1 < len; i += 2) {
            unsigned int u = be ? (((unsigned int)s[i] << 8) | s[i + 1])
                                : (((unsigned int)s[i + 1] << 8) | s[i]);
            if (u == 0) break;
            if (u >= 0xD800 && u < 0xDC00 && i + 3 < len) {
                unsigned int lo = be ? (((unsigned int)s[i + 2] << 8) | s[i + 3])
                                     : (((unsigned int)s[i + 3] << 8) | s[i + 2]);
                if (lo >= 0xDC00 && lo < 0xE000) {
                    u = 0x10000u + ((u - 0xD800u) << 10) + (lo - 0xDC00u);
                    i += 2;
                }
            }
            if (u < 0x20) continue;
            if (!put_utf8(out, &o, outsz, u)) break;
        }
    } else if (enc == 3) {
        /* UTF-8 */
        for (; i < len && o < outsz - 1; i++) {
            unsigned char c = s[i];
            if (c == 0) break;
            if (c >= 0x20 && c != 0x7F)
                out[o++] = (char)c;
        }
    } else {
        /* ISO-8859-1, Windows-1251, or raw UTF-8 in enc==0 tags */
        int looks_utf8 = 1, has_hi = 0;
        long k;
        for (k = 0; k < len && s[k]; k++) {
            unsigned char c = s[k];
            if (c >= 0x80) {
                has_hi = 1;
                if ((c & 0xE0) == 0xC0 && k + 1 < len && (s[k + 1] & 0xC0) == 0x80) {
                    k++;
                } else if ((c & 0xF0) == 0xE0 && k + 2 < len &&
                           (s[k + 1] & 0xC0) == 0x80 && (s[k + 2] & 0xC0) == 0x80) {
                    k += 2;
                } else {
                    looks_utf8 = 0;
                    break;
                }
            }
        }
        if (has_hi && looks_utf8) {
            for (; i < len && o < outsz - 1; i++) {
                unsigned char c = s[i];
                if (c == 0) break;
                if (c >= 0x20 && c != 0x7F)
                    out[o++] = (char)c;
            }
        } else if (has_hi && looks_like_cp1251(s, len)) {
            copy_fixed_cp1251(out, outsz, (const char *)s, (int)len);
            return;
        } else {
            for (; i < len; i++) {
                unsigned char c = s[i];
                if (c == 0) break;
                if (c < 0x20 || c == 0x7F) continue;
                if (!put_utf8(out, &o, outsz, c)) break;
            }
        }
    }
    out[o] = '\0';
    while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t' ||
                     out[o - 1] == '\r' || out[o - 1] == '\n'))
        out[--o] = '\0';
}

static void extract_pic(const unsigned char *d, long fsize, int major,
                        ID3Tag *t, long fileoff)
{
    long i = 1;
    int enc = d[0];
    int is_img = 0;

    if (major == 2) {
        char fmt[4] = {0};
        if (fsize >= 4) { memcpy(fmt, d + 1, 3); i = 4; }
        if ((fmt[0] == 'J' || fmt[0] == 'j') && (fmt[1] == 'P' || fmt[1] == 'p'))
            is_img = 1;
        else if ((fmt[0] == 'P' || fmt[0] == 'p') && (fmt[1] == 'N' || fmt[1] == 'n'))
            is_img = 1;
    } else {
        char mime[48];
        int m = 0;
        while (i < fsize && d[i] != 0 && m < (int)sizeof(mime) - 1)
            mime[m++] = (char)d[i++];
        mime[m] = '\0';
        i++;
        is_img = mime_is_jpeg(mime) || mime_is_png(mime);
    }

    if (i < fsize) i++;

    if (enc == 1 || enc == 2) {
        while (i + 1 < fsize && !(d[i] == 0 && d[i + 1] == 0)) i += 2;
        i += 2;
    } else {
        while (i < fsize && d[i] != 0) i++;
        i++;
    }

    if (is_img && i < fsize) {
        t->has_art = 1;
        t->art_offset = fileoff + i;
        t->art_len = fsize - i;
    }
}

static void parse_v2(const unsigned char *tag, long size, int major,
                     ID3Tag *t, long body_start)
{
    long p = body_start;
    int idlen   = (major == 2) ? 3 : 4;
    int headlen = (major == 2) ? 6 : 10;

    while (p + headlen <= size) {
        char id[5] = {0};
        long fsize;
        long datap;
        const unsigned char *d;

        if (tag[p] == 0) break;
        memcpy(id, tag + p, idlen);

        if (major == 2)
            fsize = ((long)tag[p + 3] << 16) | ((long)tag[p + 4] << 8) | tag[p + 5];
        else if (major == 4)
            fsize = ((long)(tag[p + 4] & 0x7f) << 21) | ((tag[p + 5] & 0x7f) << 14) |
                    ((tag[p + 6] & 0x7f) << 7) | (tag[p + 7] & 0x7f);
        else
            fsize = ((long)tag[p + 4] << 24) | ((long)tag[p + 5] << 16) |
                    ((long)tag[p + 6] << 8) | tag[p + 7];

        datap = p + headlen;
        if (fsize <= 0 || datap + fsize > size) break;
        d = tag + datap;

        if (id[0] == 'T') {
            char val[256];
            decode_text(d[0], d + 1, fsize - 1, val, sizeof(val));
            if (!strcmp(id, "TIT2") || !strcmp(id, "TT2")) strcpy_safe(t->title, sizeof(t->title), val);
            else if (!strcmp(id, "TPE1") || !strcmp(id, "TP1")) strcpy_safe(t->artist, sizeof(t->artist), val);
            else if (!strcmp(id, "TALB") || !strcmp(id, "TAL")) strcpy_safe(t->album, sizeof(t->album), val);
            else if (!strcmp(id, "TRCK") || !strcmp(id, "TRK")) t->track = atoi(val);
            else if (!strcmp(id, "TYER") || !strcmp(id, "TYE") || !strcmp(id, "TDRC")) t->year = atoi(val);
        } else if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) {
            if (!t->has_art) extract_pic(d, fsize, major, t, datap);
        }

        p = datap + fsize;
    }
}

static int parse_album_v2(const unsigned char *tag, long avail, int major,
                          long body_start, char *out, int outsz)
{
    long p = body_start;
    int idlen   = (major == 2) ? 3 : 4;
    int headlen = (major == 2) ? 6 : 10;

    while (p + headlen <= avail) {
        char id[5] = {0};
        long fsize, datap;

        if (tag[p] == 0) break;
        memcpy(id, tag + p, idlen);

        if (major == 2)
            fsize = ((long)tag[p + 3] << 16) | ((long)tag[p + 4] << 8) | tag[p + 5];
        else if (major == 4)
            fsize = ((long)(tag[p + 4] & 0x7f) << 21) | ((tag[p + 5] & 0x7f) << 14) |
                    ((tag[p + 6] & 0x7f) << 7) | (tag[p + 7] & 0x7f);
        else
            fsize = ((long)tag[p + 4] << 24) | ((long)tag[p + 5] << 16) |
                    ((long)tag[p + 6] << 8) | tag[p + 7];

        if (fsize <= 0) break;
        datap = p + headlen;

        if (!strcmp(id, "TALB") || !strcmp(id, "TAL")) {
            long got = (datap + fsize <= avail) ? fsize : (avail - datap);
            if (got > 1) decode_text(tag[datap], tag + datap + 1, got - 1, out, outsz);
            return out[0] != 0;
        }
        if (datap + fsize > avail) break;
        p = datap + fsize;
    }
    return 0;
}

enum { ID3_FMT_MP3 = 0, ID3_FMT_FLAC = 1, ID3_FMT_M4A = 2, ID3_FMT_OPUS = 3 };

static int has_ext_ci(const char *path, const char *ext)
{
    size_t n, e, i;
    if (!path || !ext) return 0;
    n = strlen(path);
    e = strlen(ext);
    while (n > 0 && (path[n - 1] == ' ' || path[n - 1] == '\r' || path[n - 1] == '\n'))
        n--;
    if (n < e + 1 || path[n - e - 1] != '.') return 0;
    for (i = 0; i < e; i++)
        if (tolower((unsigned char)path[n - e + i]) != tolower((unsigned char)ext[i]))
            return 0;
    return 1;
}

static int detect_format_magic(SceUID fd, const unsigned char *h, int rd, const char *path)
{
    if (rd >= 4 && h[0] == 'f' && h[1] == 'L' && h[2] == 'a' && h[3] == 'C')
        return ID3_FMT_FLAC;
    if (rd >= 10 && h[0] == 'I' && h[1] == 'D' && h[2] == '3' && fd >= 0) {
        long start = 10 + (((long)(h[6] & 0x7f) << 21) |
                           ((long)(h[7] & 0x7f) << 14) |
                           ((long)(h[8] & 0x7f) << 7)  |
                           (long)(h[9] & 0x7f));
        unsigned char sig[4];
        if (h[5] & 0x10) start += 10;
        if (start > 0 &&
            sceIoLseek32(fd, start, PSP_SEEK_SET) == start &&
            sceIoRead(fd, sig, 4) == 4 &&
            sig[0] == 'f' && sig[1] == 'L' && sig[2] == 'a' && sig[3] == 'C') {
            return ID3_FMT_FLAC;
        }
        sceIoLseek32(fd, 10, PSP_SEEK_SET);
    }
    if (rd >= 8 &&
        (memcmp(h + 4, "ftyp", 4) == 0 ||
         memcmp(h + 4, "moov", 4) == 0 ||
         memcmp(h + 4, "wide", 4) == 0 ||
         memcmp(h + 4, "free", 4) == 0 ||
         memcmp(h + 4, "skip", 4) == 0))
        return ID3_FMT_M4A;
    if (rd >= 4 && memcmp(h, "OggS", 4) == 0)
        return ID3_FMT_OPUS;
    if (has_ext_ci(path, "flac") || has_ext_ci(path, "fla"))
        return ID3_FMT_FLAC;
    if (has_ext_ci(path, "m4a") || has_ext_ci(path, "m4b") || has_ext_ci(path, "aac"))
        return ID3_FMT_M4A;
    if (has_ext_ci(path, "opus") || has_ext_ci(path, "opu"))
        return ID3_FMT_OPUS;
    return ID3_FMT_MP3;
}

int id3_read_album(const char *path, char *out, int outsz)
{
    enum { CAP = 16 * 1024 };
    SceUID fd;
    unsigned char h[12];
    int rd, fmt;
    int found = 0;

    if (outsz > 0) out[0] = '\0';
    if (!path || !path[0]) return 0;

    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;

    rd = sceIoRead(fd, h, 12);
    fmt = detect_format_magic(fd, h, rd, path);
    if (fmt == ID3_FMT_FLAC) {
        sceIoClose(fd);
        return flac_read_album(path, out, outsz);
    }
    if (fmt == ID3_FMT_M4A) {
        sceIoClose(fd);
        return m4a_read_album(path, out, outsz);
    }
    if (fmt == ID3_FMT_OPUS) {
        sceIoClose(fd);
        return opus_read_album(path, out, outsz);
    }

    if (rd >= 10 && h[0] == 'I' && h[1] == 'D' && h[2] == '3') {
        sceIoLseek32(fd, 10, PSP_SEEK_SET);
        int major = h[3];
        int flags = h[5];
        long size = ((long)(h[6] & 0x7f) << 21) | ((h[7] & 0x7f) << 14) |
                    ((h[8] & 0x7f) << 7) | (h[9] & 0x7f);
        if (size > 0) {
            long cap = (size < CAP) ? size : CAP;
            unsigned char *tag = (unsigned char *)malloc((size_t)cap);
            if (tag) {
                long rd = (long)sceIoRead(fd, tag, (SceSize)cap);
                long body = 0;
                if (rd > 0) {
                    if ((flags & 0x40) && rd >= 4) {
                        if (major == 4)
                            body = ((long)(tag[0] & 0x7f) << 21) | ((tag[1] & 0x7f) << 14) |
                                   ((tag[2] & 0x7f) << 7) | (tag[3] & 0x7f);
                        else
                            body = 4 + (((long)tag[0] << 24) | ((long)tag[1] << 16) |
                                        ((long)tag[2] << 8) | tag[3]);
                        if (body < 0 || body >= rd) body = 0;
                    }
                    if (parse_album_v2(tag, rd, major, body, out, outsz)) found = 1;
                }
                free(tag);
            }
        }
    }

    if (!found) {
        long filesize = (long)sceIoLseek32(fd, 0, PSP_SEEK_END);
        if (filesize >= 128) {
            unsigned char v1[128];
            sceIoLseek32(fd, filesize - 128, PSP_SEEK_SET);
            if (sceIoRead(fd, v1, 128) == 128 &&
                v1[0] == 'T' && v1[1] == 'A' && v1[2] == 'G') {
                copy_fixed(out, outsz, (char *)v1 + 63, 30);
                if (out[0]) found = 1;
            }
        }
    }

    sceIoClose(fd);
    return found;
}

int id3_read(const char *path, ID3Tag *out)
{
    SceUID fd;
    unsigned char h[12];
    long filesize;
    int rd, fmt, got = 0;

    memset(out, 0, sizeof(*out));
    if (!path || !path[0]) return 0;

    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;

    rd = sceIoRead(fd, h, 12);
    fmt = detect_format_magic(fd, h, rd, path);
    if (fmt == ID3_FMT_FLAC) {
        sceIoClose(fd);
        return flac_read_metadata(path, out, NULL);
    }
    if (fmt == ID3_FMT_M4A) {
        sceIoClose(fd);
        return m4a_read_metadata(path, out, NULL);
    }

    if (rd >= 10 && h[0] == 'I' && h[1] == 'D' && h[2] == '3') {
        sceIoLseek32(fd, 10, PSP_SEEK_SET);
        int major = h[3];
        int flags = h[5];
        long size = ((long)(h[6] & 0x7f) << 21) | ((h[7] & 0x7f) << 14) |
                    ((h[8] & 0x7f) << 7) | (h[9] & 0x7f);
        if (size > 0 && size < MAX_TAG_BYTES) {
            unsigned char *tag = (unsigned char *)malloc((size_t)size);
            if (tag && sceIoRead(fd, tag, (SceSize)size) == size) {
                long body = 0;
                if (flags & 0x40) {
                    if (major == 4)
                        body = ((long)(tag[0] & 0x7f) << 21) | ((tag[1] & 0x7f) << 14) |
                               ((tag[2] & 0x7f) << 7) | (tag[3] & 0x7f);
                    else
                        body = 4 + (((long)tag[0] << 24) | ((long)tag[1] << 16) |
                                    ((long)tag[2] << 8) | tag[3]);
                    if (body < 0 || body >= size) body = 0;
                }

                parse_v2(tag, size, major, out, body);
                got = 1;
            }
            free(tag);
        }
    }

    filesize = (long)sceIoLseek32(fd, 0, PSP_SEEK_END);
    if (filesize >= 128) {
        unsigned char v1[128];
        sceIoLseek32(fd, filesize - 128, PSP_SEEK_SET);
        if (sceIoRead(fd, v1, 128) == 128 &&
            v1[0] == 'T' && v1[1] == 'A' && v1[2] == 'G') {
            if (!out->title[0])  copy_fixed(out->title, sizeof(out->title), (char *)v1 + 3, 30);
            if (!out->artist[0]) copy_fixed(out->artist, sizeof(out->artist), (char *)v1 + 33, 30);
            if (!out->album[0])  copy_fixed(out->album, sizeof(out->album), (char *)v1 + 63, 30);
            if (!out->year) {
                char y[5]; memcpy(y, v1 + 93, 4); y[4] = '\0';
                out->year = atoi(y);
            }
            if (!out->track && v1[125] == 0 && v1[126] != 0)
                out->track = v1[126];
            got = 1;
        }
    }

    sceIoClose(fd);

    if (out->has_art) out->art_offset += 10;
    return got;
}
