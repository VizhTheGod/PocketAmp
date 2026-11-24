#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "mp3meta.h"
#include "flac.h"
#include "m4a.h"

static const int br_v1l3[16] = {0, 32, 40, 48, 56, 64, 80, 96,
                                112, 128, 160, 192, 224, 256, 320, 0};
static const int br_v2l3[16] = {0, 8, 16, 24, 32, 40, 48, 56,
                                64, 80, 96, 112, 128, 144, 160, 0};

static const int sr_tab[4][3] = {
    {11025, 12000, 8000},
    {0, 0, 0},
    {22050, 24000, 16000},
    {44100, 48000, 32000}
};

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

int mp3_estimate_duration_sec(const char *path)
{
    SceUID fd;
    long filesize, start = 0, region, got, i;
    unsigned char hdr[12];
    unsigned char *buf;
    int rd, result = 0;

    if (!path || !path[0]) return 0;

    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;

    filesize = (long)sceIoLseek32(fd, 0, PSP_SEEK_END);
    sceIoLseek32(fd, 0, PSP_SEEK_SET);

    rd = sceIoRead(fd, hdr, 12);
    if (rd >= 4 && hdr[0] == 'f' && hdr[1] == 'L' && hdr[2] == 'a' && hdr[3] == 'C') {
        sceIoClose(fd);
        return flac_probe_duration_sec(path);
    }
    if (rd >= 8 &&
        (memcmp(hdr + 4, "ftyp", 4) == 0 ||
         memcmp(hdr + 4, "moov", 4) == 0 ||
         memcmp(hdr + 4, "wide", 4) == 0 ||
         memcmp(hdr + 4, "free", 4) == 0 ||
         memcmp(hdr + 4, "skip", 4) == 0)) {
        sceIoClose(fd);
        return m4a_probe_duration_sec(path);
    }

    if (rd >= 10 &&
        hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == '3') {
        unsigned char sig[4];
        start = 10 + (((long)(hdr[6] & 0x7f) << 21) |
                      ((hdr[7] & 0x7f) << 14) |
                      ((hdr[8] & 0x7f) << 7) |
                      (hdr[9] & 0x7f));
        if (hdr[5] & 0x10) start += 10;
        if (start > 0 && start + 4 <= filesize &&
            sceIoLseek32(fd, start, PSP_SEEK_SET) == start &&
            sceIoRead(fd, sig, 4) == 4 &&
            sig[0] == 'f' && sig[1] == 'L' && sig[2] == 'a' && sig[3] == 'C') {
            sceIoClose(fd);
            return flac_probe_duration_sec(path);
        }
    }

    if (has_ext_ci(path, "flac") || has_ext_ci(path, "fla")) {
        sceIoClose(fd);
        return flac_probe_duration_sec(path);
    }
    if (has_ext_ci(path, "m4a") || has_ext_ci(path, "m4b") || has_ext_ci(path, "aac")) {
        sceIoClose(fd);
        return m4a_probe_duration_sec(path);
    }
    if (start >= filesize) { sceIoClose(fd); return 0; }

    region = filesize - start;
    if (region > 64 * 1024) region = 64 * 1024;
    buf = (unsigned char *)malloc((size_t)region);
    if (!buf) { sceIoClose(fd); return 0; }

    sceIoLseek32(fd, start, PSP_SEEK_SET);
    got = (long)sceIoRead(fd, buf, (SceSize)region);
    sceIoClose(fd);

    for (i = 0; i + 4 <= got; i++) {
        int verbits, layer, bri, sri, chanmode, mpeg1, samplerate, bitrate, spf, sideinfo;
        long frames = 0, xo, vo;

        if (buf[i] != 0xFF || (buf[i + 1] & 0xE0) != 0xE0) continue;
        verbits  = (buf[i + 1] >> 3) & 3;
        layer    = (buf[i + 1] >> 1) & 3;
        bri      = (buf[i + 2] >> 4) & 0xF;
        sri      = (buf[i + 2] >> 2) & 3;
        chanmode = (buf[i + 3] >> 6) & 3;

        if (layer != 1 || verbits == 1 || sri == 3 || bri == 0 || bri == 15)
            continue;

        mpeg1      = (verbits == 3);
        samplerate = sr_tab[verbits][sri];
        bitrate    = mpeg1 ? br_v1l3[bri] : br_v2l3[bri];
        spf        = mpeg1 ? 1152 : 576;
        sideinfo   = mpeg1 ? (chanmode == 3 ? 17 : 32)
                           : (chanmode == 3 ? 9 : 17);

        xo = i + 4 + sideinfo;
        if (xo + 12 <= got &&
            (memcmp(buf + xo, "Xing", 4) == 0 || memcmp(buf + xo, "Info", 4) == 0)) {
            unsigned int flags = ((unsigned)buf[xo + 4] << 24) | (buf[xo + 5] << 16) |
                                 (buf[xo + 6] << 8) | buf[xo + 7];
            if (flags & 1)
                frames = ((long)buf[xo + 8] << 24) | (buf[xo + 9] << 16) |
                         (buf[xo + 10] << 8) | buf[xo + 11];
        } else {
            vo = i + 4 + 32;
            if (vo + 18 <= got && memcmp(buf + vo, "VBRI", 4) == 0)
                frames = ((long)buf[vo + 14] << 24) | (buf[vo + 15] << 16) |
                         (buf[vo + 16] << 8) | buf[vo + 17];
        }

        if (frames > 0 && samplerate > 0)
            result = (int)((double)frames * spf / samplerate + 0.5);
        else if (bitrate > 0)
            result = (int)((double)(filesize - start - i) * 8.0 /
                           (bitrate * 1000.0) + 0.5);
        break;
    }

    free(buf);
    return result;
}
