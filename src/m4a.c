#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <pspaudiocodec.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "m4a.h"

#ifndef PSP_CODEC_AAC
#define PSP_CODEC_AAC 0x1003
#endif

#define FOURCC(a, b, c, d) \
    (((u32)(unsigned char)(a) << 24) | \
     ((u32)(unsigned char)(b) << 16) | \
     ((u32)(unsigned char)(c) << 8)  | \
      (u32)(unsigned char)(d))

#define MAX_TABLE (4 * 1024 * 1024)
#define MAX_COVER (2 * 1024 * 1024)
#define WIN_SIZE  4096

#define AAC_IN_SIZE   (8 * 1024)
#define AAC_READ_SIZE (32 * 1024)

static const u32 AAC_RATES[13] = {
    96000, 88200, 64000, 48000, 44100, 32000, 24000,
    22050, 16000, 12000, 11025, 8000,  7350
};

typedef struct {
    u32   rate;
    int   channels;
    int   object_type;
    int   freq_index;
    float duration;
    u32   nsamples;
    u32   fixed_size;
    u32  *sizes;
    u32   nchunks;
    u32  *chunk_off;
    u32   nstsc;
    u32  *stsc;
    u32   cur, cur_chunk, cur_in_chunk, cur_off, cur_stsc;
} M4aDemux;

typedef struct {
    u32 type, body, end;
} Box;

typedef struct {
    SceUID         fd;
    unsigned char *win;
    u32            pos, len;
} Rd;

/* Playback state (used by audio_thread) */
static M4aDemux      s_m4a;
static SceUID        s_fd          = -1;
static u32           s_file_size   = 0;
static char          s_open_path[512];
static int           s_is_open     = 0;
static int           s_eof         = 1;
static int           s_last_err    = M4A_ERR_NONE;

static unsigned long __attribute__((aligned(64))) s_codec[65];
static int           s_codec_edram = 0;
static int           s_adts        = 0;
static int           s_adts_tried  = 0;
static int           s_aac_good    = 0;
static int           s_aac_errors  = 0;
static int           s_out_idx     = 0;

static unsigned char __attribute__((aligned(64))) s_aac_in[AAC_IN_SIZE];
/* Room for 2048 stereo samples in case HE-AAC SBR expands output frames */
static short         __attribute__((aligned(64))) s_aac_out[2][M4A_OUT_SPC * 2 * 2];
static unsigned char s_aac_buf[AAC_READ_SIZE];
static u32           s_aac_buf_pos = 0;
static u32           s_aac_buf_len = 0;

int m4a_is_file(const char *path)
{
    size_t n;
    SceUID fd;
    if (!path || !path[0]) return 0;

    /* Probe first 12 bytes (MP4/M4A top-level box magic at offset 4..7) */
    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        unsigned char h[12];
        int rd = sceIoRead(fd, h, 12);
        sceIoClose(fd);
        if (rd >= 8 &&
            (memcmp(h + 4, "ftyp", 4) == 0 ||
             memcmp(h + 4, "moov", 4) == 0 ||
             memcmp(h + 4, "wide", 4) == 0 ||
             memcmp(h + 4, "free", 4) == 0 ||
             memcmp(h + 4, "skip", 4) == 0)) {
            return 1;
        }
        if (rd >= 4 && h[0] == 'f' && h[1] == 'L' && h[2] == 'a' && h[3] == 'C')
            return 0;
    }

    n = strlen(path);
    while (n > 0 && (path[n - 1] == ' ' || path[n - 1] == '\r' || path[n - 1] == '\n'))
        n--;
    if (n < 5 || path[n - 4] != '.') return 0;
    if (tolower((unsigned char)path[n - 3]) == 'm' &&
        tolower((unsigned char)path[n - 2]) == '4' &&
        (tolower((unsigned char)path[n - 1]) == 'a' ||
         tolower((unsigned char)path[n - 1]) == 'b'))
        return 1;
    if (tolower((unsigned char)path[n - 3]) == 'a' &&
        tolower((unsigned char)path[n - 2]) == 'a' &&
        tolower((unsigned char)path[n - 1]) == 'c')
        return 1;
    return 0;
}

int m4a_last_open_error(void)
{
    return s_last_err;
}

static u32 be32(const unsigned char *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static void rd_init(Rd *rd, SceUID fd)
{
    rd->fd  = fd;
    rd->win = (unsigned char *)malloc(WIN_SIZE);
    rd->pos = 0;
    rd->len = 0;
}

static void rd_free(Rd *rd)
{
    free(rd->win);
    rd->win = NULL;
}

static int read_at(Rd *rd, u32 pos, void *buf, int len)
{
    if (len <= 0) return len == 0;
    if (rd->win && len <= WIN_SIZE) {
        if (pos < rd->pos || pos - rd->pos > rd->len ||
            rd->len - (pos - rd->pos) < (u32)len) {
            int got;
            if (sceIoLseek32(rd->fd, pos, PSP_SEEK_SET) < 0)
                return 0;
            got = sceIoRead(rd->fd, rd->win, WIN_SIZE);
            rd->pos = pos;
            rd->len = got > 0 ? (u32)got : 0;
            if (rd->len < (u32)len)
                return 0;
        }
        memcpy(buf, rd->win + (pos - rd->pos), (size_t)len);
        return 1;
    }
    return sceIoLseek32(rd->fd, pos, PSP_SEEK_SET) >= 0 &&
           sceIoRead(rd->fd, buf, len) == len;
}

static int box_at(Rd *fd, u32 pos, u32 end, Box *b)
{
    unsigned char h[16];
    u32 size, hl = 8;

    if (pos >= end || end - pos < 8 || !read_at(fd, pos, h, 8))
        return 0;
    size = be32(h);
    if (size == 1) {
        if (!read_at(fd, pos + 8, h + 8, 8) || be32(h + 8))
            return 0;
        size = be32(h + 12);
        hl = 16;
    } else if (size == 0) {
        size = end - pos;
    }
    if (size < hl || size > end - pos)
        return 0;
    b->type = be32(h + 4);
    b->body = pos + hl;
    b->end  = pos + size;
    return 1;
}

static int find_box(Rd *fd, u32 start, u32 end, u32 type, Box *out)
{
    Box b;
    u32 pos;
    for (pos = start; box_at(fd, pos, end, &b); pos = b.end) {
        if (b.type == type) {
            *out = b;
            return 1;
        }
    }
    return 0;
}

static int find_child(Rd *fd, const Box *parent, u32 type, Box *out)
{
    return find_box(fd, parent->body, parent->end, type, out);
}

static int find_audio(Rd *fd, const Box *moov, Box *mdia)
{
    Box b;
    u32 pos;
    for (pos = moov->body; box_at(fd, pos, moov->end, &b); pos = b.end) {
        Box md, hd;
        unsigned char h[12];
        if (b.type == FOURCC('t', 'r', 'a', 'k') &&
            find_child(fd, &b, FOURCC('m', 'd', 'i', 'a'), &md) &&
            find_child(fd, &md, FOURCC('h', 'd', 'l', 'r'), &hd) &&
            hd.end - hd.body >= 12 &&
            read_at(fd, hd.body, h, 12) &&
            be32(h + 8) == FOURCC('s', 'o', 'u', 'n')) {
            *mdia = md;
            return 1;
        }
    }
    return 0;
}

static int find_stbl(Rd *fd, const Box *moov, Box *mdia, Box *stbl)
{
    Box minf;
    return find_audio(fd, moov, mdia) &&
           find_child(fd, mdia, FOURCC('m', 'i', 'n', 'f'), &minf) &&
           find_child(fd, &minf, FOURCC('s', 't', 'b', 'l'), stbl);
}

/* --- AudioSpecificConfig (esds) --- */

typedef struct {
    const unsigned char *p;
    int n, bit;
} Bits;

static u32 get_bits(Bits *b, int count)
{
    u32 v = 0;
    while (count-- > 0) {
        int byte = b->bit >> 3;
        int bit  = byte < b->n ? (b->p[byte] >> (7 - (b->bit & 7))) & 1 : 0;
        v = (v << 1) | (u32)bit;
        b->bit++;
    }
    return v;
}

static int descriptor(const unsigned char *p, int n, int *pos, int *len)
{
    int tag, l = 0, k;
    if (*pos >= n) return -1;
    tag = p[(*pos)++];
    for (k = 0; k < 4 && *pos < n; k++) {
        int c = p[(*pos)++];
        l = (l << 7) | (c & 0x7F);
        if (!(c & 0x80)) break;
    }
    *len = l;
    return tag;
}

static int parse_esds(const unsigned char *p, int n, M4aDemux *m)
{
    int pos = 4, len, flags, oti, ot, fi, ch;
    u32 rate;
    Bits b;

    if (descriptor(p, n, &pos, &len) != 0x03 || pos + 3 > n)
        return 0;
    flags = p[pos + 2];
    pos += 3;
    if (flags & 0x80) pos += 2;
    if ((flags & 0x40) && pos < n) pos += 1 + p[pos];
    if (flags & 0x20) pos += 2;
    if (descriptor(p, n, &pos, &len) != 0x04 || pos + 13 > n)
        return 0;
    oti = p[pos];
    if (oti != 0x40 && oti != 0x66 && oti != 0x67 && oti != 0x68)
        return 0;
    pos += 13;
    if (descriptor(p, n, &pos, &len) != 0x05 || len < 2 || pos + 2 > n)
        return 1;

    b.p   = p + pos;
    b.n   = n - pos;
    b.bit = 0;
    ot = (int)get_bits(&b, 5);
    if (ot == 31)
        ot = 32 + (int)get_bits(&b, 6);
    fi = (int)get_bits(&b, 4);
    rate = (fi == 15) ? get_bits(&b, 24) : (fi < 13 ? AAC_RATES[fi] : 0);
    ch = (int)get_bits(&b, 4);
    /* AAC-LC (2), HE-AAC SBR (5), HE-AACv2 PS (29) */
    if (ot != 2 && ot != 5 && ot != 29)
        return 0;
    m->object_type = 2;
    m->freq_index  = (fi < 13) ? fi : 15;
    if (rate) m->rate = rate;
    if (ch == 1 || ch == 2) m->channels = ch;
    return 1;
}

/* Parses stsd box: returns 1 for valid AAC (mp4a), -1 for ALAC (alac), 0 otherwise */
static int parse_stsd(Rd *fd, const Box *stbl, M4aDemux *m)
{
    Box sd;
    unsigned char b[512];
    u32 len, codec_fourcc, entry_end, i;
    int k;

    if (!find_child(fd, stbl, FOURCC('s', 't', 's', 'd'), &sd))
        return 0;
    len = sd.end - sd.body;
    if (len > sizeof(b)) len = sizeof(b);
    if (len < 44 || !read_at(fd, sd.body, b, (int)len))
        return 0;

    codec_fourcc = be32(b + 12);
    if (codec_fourcc == FOURCC('a', 'l', 'a', 'c'))
        return -1; /* Apple Lossless (ALAC) not supported by PSP hardware */
    if (codec_fourcc != FOURCC('m', 'p', '4', 'a'))
        return 0;

    m->channels    = (b[32] << 8) | b[33];
    m->rate        = be32(b + 40) >> 16;
    m->object_type = 2;
    m->freq_index  = 15;
    for (k = 0; k < 13; k++) {
        if (AAC_RATES[k] == m->rate)
            m->freq_index = k;
    }

    entry_end = 8 + be32(b + 8);
    if (entry_end > len) entry_end = len;
    for (i = 44; i + 8 <= entry_end; i++) {
        if (!memcmp(b + i + 4, "esds", 4)) {
            u32 bl = be32(b + i);
            if (bl < 12 || i + bl > entry_end)
                return 0;
            if (!parse_esds(b + i + 8, (int)(bl - 8), m))
                return 0;
            break;
        }
    }
    if (m->channels < 1 || m->channels > 2 || !m->rate)
        return 0;
    return 1;
}

static float parse_hd_duration(Rd *fd, const Box *parent, u32 box_type)
{
    Box b;
    unsigned char h[32];
    u32 blen, scale;
    float dur;

    if (!find_child(fd, parent, box_type, &b))
        return 0.0f;
    blen = b.end - b.body;
    if (blen < 20)
        return 0.0f;
    if (!read_at(fd, b.body, h, blen >= 32 ? 32 : 20))
        return 0.0f;
    if (h[0] == 1 && blen >= 32) {
        scale = be32(h + 20);
        dur   = (float)be32(h + 24) * 4294967296.0f + (float)be32(h + 28);
    } else {
        scale = be32(h + 12);
        dur   = (float)be32(h + 16);
    }
    return (scale > 0 && dur > 0.0f) ? (dur / (float)scale) : 0.0f;
}

/* --- Demux tables & frame iteration --- */

static u32 *read_table(Rd *fd, u32 pos, u32 end, u32 n)
{
    u32 *t, i;
    if (!n || n > MAX_TABLE / 4 || pos > end || (end - pos) / 4 < n)
        return NULL;
    t = (u32 *)malloc(n * 4);
    if (!t) return NULL;
    if (!read_at(fd, pos, t, (int)(n * 4))) {
        free(t);
        return NULL;
    }
    for (i = 0; i < n; i++)
        t[i] = be32((const unsigned char *)&t[i]);
    return t;
}

static void demux_free(M4aDemux *m)
{
    free(m->sizes);
    free(m->chunk_off);
    free(m->stsc);
    memset(m, 0, sizeof(*m));
}

static u32 sample_size(const M4aDemux *m, u32 k)
{
    return m->fixed_size ? m->fixed_size : m->sizes[k];
}

static u32 chunk_samples(const M4aDemux *m, u32 c, u32 *si)
{
    while (*si + 1 < m->nstsc && c + 1 >= m->stsc[(*si + 1) * 2])
        (*si)++;
    return m->stsc[*si * 2 + 1];
}

static void demux_seek(M4aDemux *m, u32 n)
{
    u32 first = 0, si = 0, c, k;
    if (n >= m->nsamples) {
        m->cur = m->nsamples;
        return;
    }
    for (c = 0; c < m->nchunks && first < m->nsamples; c++) {
        u32 spc = chunk_samples(m, c, &si);
        if (n < first + spc) {
            u32 off = m->chunk_off[c];
            for (k = first; k < n; k++)
                off += sample_size(m, k);
            m->cur          = n;
            m->cur_chunk    = c;
            m->cur_in_chunk = n - first;
            m->cur_off      = off;
            m->cur_stsc     = si;
            return;
        }
        first += spc;
    }
    m->cur = m->nsamples;
}

static int demux_next(M4aDemux *m, u32 *offset, u32 *size)
{
    if (m->cur >= m->nsamples || m->cur_chunk >= m->nchunks)
        return 0;
    *offset = m->cur_off;
    *size   = sample_size(m, m->cur);
    m->cur++;
    m->cur_off += *size;
    m->cur_in_chunk++;
    while (m->cur_chunk < m->nchunks &&
           m->cur_in_chunk >= chunk_samples(m, m->cur_chunk, &m->cur_stsc)) {
        m->cur_in_chunk = 0;
        m->cur_chunk++;
        if (m->cur_chunk < m->nchunks)
            m->cur_off = m->chunk_off[m->cur_chunk];
    }
    return 1;
}

static int open_demux_rd(M4aDemux *m, Rd *fd, u32 file_size, int *err_out)
{
    Box moov, mdia, stbl, b;
    unsigned char h[16];
    int stsd_rc;
    u32 i;

    if (!find_box(fd, 0, file_size, FOURCC('m', 'o', 'o', 'v'), &moov) ||
        !find_stbl(fd, &moov, &mdia, &stbl)) {
        if (err_out) *err_out = M4A_ERR_PARSE;
        return -1;
    }

    stsd_rc = parse_stsd(fd, &stbl, m);
    if (stsd_rc < 0) {
        if (err_out) *err_out = M4A_ERR_ALAC;
        return -1;
    }
    if (stsd_rc == 0) {
        if (err_out) *err_out = M4A_ERR_PARSE;
        return -1;
    }

    /* Duration from mdhd, falling back to mvhd */
    m->duration = parse_hd_duration(fd, &mdia, FOURCC('m', 'd', 'h', 'd'));
    if (m->duration <= 0.0f)
        m->duration = parse_hd_duration(fd, &moov, FOURCC('m', 'v', 'h', 'd'));

    /* stsz: sample sizes */
    if (!find_child(fd, &stbl, FOURCC('s', 't', 's', 'z'), &b) ||
        b.end - b.body < 12 || !read_at(fd, b.body, h, 12))
        goto fail;
    m->fixed_size = be32(h + 4);
    m->nsamples   = be32(h + 8);
    if (!m->nsamples ||
        (!m->fixed_size && !(m->sizes = read_table(fd, b.body + 12, b.end, m->nsamples))))
        goto fail;

    if (m->duration <= 0.0f && m->rate > 0)
        m->duration = (float)m->nsamples * (float)M4A_OUT_SPC / (float)m->rate;

    /* stco / co64: chunk offsets */
    if (find_child(fd, &stbl, FOURCC('s', 't', 'c', 'o'), &b) &&
        b.end - b.body >= 8 && read_at(fd, b.body, h, 8)) {
        m->nchunks = be32(h + 4);
        if (!(m->chunk_off = read_table(fd, b.body + 8, b.end, m->nchunks)))
            goto fail;
    } else if (find_child(fd, &stbl, FOURCC('c', 'o', '6', '4'), &b) &&
               b.end - b.body >= 8 && read_at(fd, b.body, h, 8)) {
        m->nchunks = be32(h + 4);
        if (m->nchunks > MAX_TABLE / 8 ||
            !(m->chunk_off = read_table(fd, b.body + 8, b.end, m->nchunks * 2)))
            goto fail;
        for (i = 0; i < m->nchunks; i++)
            m->chunk_off[i] = m->chunk_off[i * 2 + 1];
    } else {
        goto fail;
    }

    /* stsc: sample-to-chunk table */
    if (!find_child(fd, &stbl, FOURCC('s', 't', 's', 'c'), &b) ||
        b.end - b.body < 8 || !read_at(fd, b.body, h, 8))
        goto fail;
    m->nstsc = be32(h + 4);
    if (m->nstsc > MAX_TABLE / 12 ||
        !(m->stsc = read_table(fd, b.body + 8, b.end, m->nstsc * 3)))
        goto fail;
    for (i = 0; i < m->nstsc; i++) {
        m->stsc[i * 2]     = m->stsc[i * 3];
        m->stsc[i * 2 + 1] = m->stsc[i * 3 + 1];
    }

    demux_seek(m, 0);
    return 0;

fail:
    demux_free(m);
    if (err_out) *err_out = M4A_ERR_PARSE;
    return -1;
}

/* --- Streaming AAC hardware decoder (sceAudiocodec) --- */

static int fill_aac_buf(u32 off)
{
    int got = -1;
    s_aac_buf_len = 0;
    if (sceIoLseek32(s_fd, off, PSP_SEEK_SET) >= 0)
        got = sceIoRead(s_fd, s_aac_buf, AAC_READ_SIZE);
    if (got < 0 && s_open_path[0]) {
        /* Reopen file handle if PSP resumed from suspend */
        sceIoClose(s_fd);
        s_fd = sceIoOpen(s_open_path, PSP_O_RDONLY, 0777);
        if (s_fd >= 0 && sceIoLseek32(s_fd, off, PSP_SEEK_SET) >= 0)
            got = sceIoRead(s_fd, s_aac_buf, AAC_READ_SIZE);
    }
    if (got > 0) {
        s_aac_buf_pos = off;
        s_aac_buf_len = (u32)got;
    }
    return got;
}

static int read_frame_bytes(u32 off, u32 len, unsigned char *dst)
{
    if (off < s_aac_buf_pos ||
        off - s_aac_buf_pos > s_aac_buf_len ||
        s_aac_buf_len - (off - s_aac_buf_pos) < len) {
        if (fill_aac_buf(off) < (int)len)
            return -1;
    }
    memcpy(dst, s_aac_buf + (off - s_aac_buf_pos), len);
    return 0;
}

static int decode_aac_hw(u32 len, short *out)
{
    unsigned char *src = s_aac_in;
    if (s_adts) {
        u32 fl = len + 7;
        int fi = s_m4a.freq_index;
        int ch = s_m4a.channels;
        s_aac_in[0] = 0xFF;
        s_aac_in[1] = 0xF1;
        s_aac_in[2] = (unsigned char)((1 << 6) | (fi << 2) | (ch >> 2));
        s_aac_in[3] = (unsigned char)(((ch & 3) << 6) | (fl >> 11));
        s_aac_in[4] = (unsigned char)((fl >> 3) & 0xFF);
        s_aac_in[5] = (unsigned char)(((fl & 7) << 5) | 0x1F);
        s_aac_in[6] = 0xFC;
        len = fl;
    }
    sceKernelDcacheWritebackInvalidateRange(src, len);
    sceKernelDcacheWritebackInvalidateRange(out, sizeof(s_aac_out[0]));
    s_codec[6] = (unsigned long)src;
    s_codec[7] = len;
    s_codec[8] = (unsigned long)out;
    s_codec[9] = sizeof(s_aac_out[0]);
    return sceAudiocodecDecode(s_codec, PSP_CODEC_AAC);
}

int m4a_open(const char *path)
{
    Rd rd;
    int rc;

    m4a_close();
    s_last_err = M4A_ERR_NONE;

    if (!path || !path[0]) {
        s_last_err = M4A_ERR_IO;
        return M4A_ERR_IO;
    }

    s_fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (s_fd < 0) {
        s_last_err = (int)s_fd;
        return (int)s_fd;
    }
    strncpy(s_open_path, path, sizeof(s_open_path) - 1);
    s_open_path[sizeof(s_open_path) - 1] = '\0';

    s_file_size = (u32)sceIoLseek32(s_fd, 0, PSP_SEEK_END);

    memset(&s_m4a, 0, sizeof(s_m4a));
    rd_init(&rd, s_fd);
    rc = open_demux_rd(&s_m4a, &rd, s_file_size, &s_last_err);
    rd_free(&rd);
    if (rc < 0) {
        m4a_close();
        return s_last_err ? s_last_err : M4A_ERR_PARSE;
    }

    memset(s_codec, 0, sizeof(s_codec));
    rc = sceAudiocodecCheckNeedMem(s_codec, PSP_CODEC_AAC);
    if (rc < 0) {
        s_last_err = rc;
        m4a_close();
        return rc;
    }
    rc = sceAudiocodecGetEDRAM(s_codec, PSP_CODEC_AAC);
    if (rc < 0) {
        s_last_err = rc;
        m4a_close();
        return rc;
    }
    s_codec_edram = 1;
    s_codec[10]   = s_m4a.rate;
    rc = sceAudiocodecInit(s_codec, PSP_CODEC_AAC);
    if (rc < 0) {
        s_last_err = rc;
        m4a_close();
        return rc;
    }

    s_adts        = 0;
    s_adts_tried  = 0;
    s_aac_good    = 0;
    s_aac_errors  = 0;
    s_aac_buf_pos = 0;
    s_aac_buf_len = 0;
    s_out_idx     = 0;
    s_eof         = 0;
    s_is_open     = 1;
    return 0;
}

void m4a_close(void)
{
    if (s_codec_edram) {
        sceAudiocodecReleaseEDRAM(s_codec);
        s_codec_edram = 0;
    }
    demux_free(&s_m4a);
    if (s_fd >= 0) {
        sceIoClose(s_fd);
        s_fd = -1;
    }
    s_open_path[0] = '\0';
    s_aac_buf_pos  = 0;
    s_aac_buf_len  = 0;
    s_is_open      = 0;
    s_eof          = 1;
}

int m4a_decode(short **out_buf, int *out_spc)
{
    if (!s_is_open || s_fd < 0) {
        s_eof = 1;
        return 0;
    }

    for (;;) {
        u32 off = 0, len = 0;
        short *out;
        int r;

        if (!demux_next(&s_m4a, &off, &len)) {
            s_eof = 1;
            return 0;
        }
        if (len == 0)
            continue;
        if (len > AAC_IN_SIZE - 7) {
            if (++s_aac_errors >= 8) {
                s_eof = 1;
                return 0;
            }
            continue;
        }
        if (read_frame_bytes(off, len, s_aac_in + (s_adts ? 7 : 0)) < 0) {
            s_eof = 1;
            return 0;
        }

        out = s_aac_out[s_out_idx];
        r = decode_aac_hw(len, out);
        if (r < 0 && !s_aac_good && !s_adts_tried && s_m4a.freq_index < 13) {
            /* Retry first frame with a 7-byte ADTS header if raw AAC failed */
            s_adts_tried = 1;
            s_adts       = 1;
            memmove(s_aac_in + 7, s_aac_in, len);
            r = decode_aac_hw(len, out);
        }
        if (r < 0) {
            if (++s_aac_errors >= 8) {
                s_eof = 1;
                return 0;
            }
            continue;
        }

        s_aac_good   = 1;
        s_aac_errors = 0;
        s_out_idx   ^= 1;

        if (out_buf) *out_buf = out;
        if (out_spc) *out_spc = M4A_OUT_SPC;
        return M4A_OUT_SPC;
    }
}

int m4a_seek_ms(int target_ms)
{
    u32 target_frame;
    if (!s_is_open || s_m4a.rate == 0 || s_m4a.nsamples == 0)
        return -1;
    if (target_ms < 0)
        target_ms = 0;

    target_frame = (u32)((long long)target_ms * s_m4a.rate / 1000 / M4A_OUT_SPC);
    if (target_frame >= s_m4a.nsamples)
        target_frame = s_m4a.nsamples > 1 ? (s_m4a.nsamples - 1) : 0;

    demux_seek(&s_m4a, target_frame);
    s_aac_errors = 0;
    s_eof        = (s_m4a.cur >= s_m4a.nsamples);
    return 0;
}

int m4a_sample_rate(void)
{
    return (s_is_open && s_m4a.rate > 0) ? (int)s_m4a.rate : 44100;
}

int m4a_channels(void)
{
    return (s_is_open && s_m4a.channels > 0) ? s_m4a.channels : 2;
}

int m4a_bitrate_kbps(void)
{
    if (s_is_open && s_m4a.duration > 0.5f && s_file_size > 0) {
        int kbps = (int)((float)s_file_size * 8.0f / (s_m4a.duration * 1000.0f) + 0.5f);
        if (kbps > 0) return kbps;
    }
    return 256;
}

int m4a_duration_sec(void)
{
    if (!s_is_open) return 0;
    return s_m4a.duration > 0.0f ? (int)(s_m4a.duration + 0.5f) : 0;
}

int m4a_eof(void)
{
    return s_eof;
}

/* --- iTunes MP4 Metadata & Cover Art (©nam, ©ART, aART, ©alb, trkn, ©day, covr) --- */

static int find_ilst(Rd *fd, const Box *moov, Box *ilst)
{
    Box udta, meta;
    unsigned char h[8];
    u32 start;

    if (!find_child(fd, moov, FOURCC('u', 'd', 't', 'a'), &udta) ||
        !find_child(fd, &udta, FOURCC('m', 'e', 't', 'a'), &meta) ||
        !read_at(fd, meta.body, h, 8))
        return 0;

    start = meta.body;
    if (be32(h + 4) != FOURCC('h', 'd', 'l', 'r') &&
        be32(h + 4) != FOURCC('i', 'l', 's', 't'))
        start += 4;
    return find_box(fd, start, meta.end, FOURCC('i', 'l', 's', 't'), ilst);
}

static int item_data(Rd *fd, const Box *item, u32 *pos, u32 *len)
{
    Box d;
    unsigned char h[4];
    if (!find_child(fd, item, FOURCC('d', 'a', 't', 'a'), &d) ||
        d.end - d.body < 8 ||
        !read_at(fd, d.body, h, 4))
        return -1;
    *pos = d.body + 8;
    *len = d.end - d.body - 8;
    return (int)(be32(h) & 0xFFFFFF);
}

static void copy_clean_text(Rd *fd, u32 pos, u32 len, char *out, int outsz)
{
    char raw[512];
    int n, i = 0, o = 0;

    if (!out || outsz <= 0) return;
    out[0] = '\0';
    if (len == 0) return;

    n = (len < sizeof(raw) - 1) ? (int)len : (int)(sizeof(raw) - 1);
    if (n <= 0 || !read_at(fd, pos, raw, n))
        return;
    raw[n] = '\0';

    while (i < n && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n'))
        i++;
    for (; i < n && o < outsz - 1; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == 0) break;
        if (c >= 0x20 && c != 0x7F)
            out[o++] = (char)c;
    }
    while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t' || out[o - 1] == '\r' || out[o - 1] == '\n'))
        o--;
    out[o] = '\0';
}

int m4a_read_metadata(const char *path, ID3Tag *out, int *duration_sec)
{
    SceUID file;
    u32 file_size;
    Rd rd;
    Box moov, mdia, stbl, ilst, it, b;
    M4aDemux m;
    int got = 0;

    if (out) memset(out, 0, sizeof(*out));
    if (duration_sec) *duration_sec = 0;
    if (!path || !path[0]) return 0;

    file = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (file < 0) return 0;

    file_size = (u32)sceIoLseek32(file, 0, PSP_SEEK_END);
    rd_init(&rd, file);

    memset(&m, 0, sizeof(m));
    if (!find_box(&rd, 0, file_size, FOURCC('m', 'o', 'o', 'v'), &moov) ||
        !find_stbl(&rd, &moov, &mdia, &stbl)) {
        rd_free(&rd);
        sceIoClose(file);
        return 0;
    }

    /* Inspect stsd for sample rate / codec even if we only want metadata */
    (void)parse_stsd(&rd, &stbl, &m);

    if (duration_sec) {
        float dur = parse_hd_duration(&rd, &mdia, FOURCC('m', 'd', 'h', 'd'));
        if (dur <= 0.0f)
            dur = parse_hd_duration(&rd, &moov, FOURCC('m', 'v', 'h', 'd'));
        if (dur <= 0.0f && m.rate > 0) {
            unsigned char h[12];
            if (find_child(&rd, &stbl, FOURCC('s', 't', 's', 'z'), &b) &&
                b.end - b.body >= 12 && read_at(&rd, b.body, h, 12)) {
                u32 nsamples = be32(h + 8);
                dur = (float)nsamples * (float)M4A_OUT_SPC / (float)m.rate;
            }
        }
        if (dur > 0.0f) {
            *duration_sec = (int)(dur + 0.5f);
            got = 1;
        }
    }

    if (out && find_ilst(&rd, &moov, &ilst)) {
        char album_artist[128];
        u32 pos;
        album_artist[0] = '\0';

        for (pos = ilst.body; box_at(&rd, pos, ilst.end, &it); pos = it.end) {
            u32 dp = 0, dl = 0;
            if (item_data(&rd, &it, &dp, &dl) < 0)
                continue;
            switch (it.type) {
                case FOURCC(0xA9, 'n', 'a', 'm'):
                    copy_clean_text(&rd, dp, dl, out->title, (int)sizeof(out->title));
                    if (out->title[0]) got = 1;
                    break;
                case FOURCC(0xA9, 'A', 'R', 'T'):
                    copy_clean_text(&rd, dp, dl, out->artist, (int)sizeof(out->artist));
                    if (out->artist[0]) got = 1;
                    break;
                case FOURCC('a', 'A', 'R', 'T'):
                    copy_clean_text(&rd, dp, dl, album_artist, (int)sizeof(album_artist));
                    break;
                case FOURCC(0xA9, 'a', 'l', 'b'):
                    copy_clean_text(&rd, dp, dl, out->album, (int)sizeof(out->album));
                    if (out->album[0]) got = 1;
                    break;
                case FOURCC('t', 'r', 'k', 'n'): {
                    unsigned char t[4];
                    if (dl >= 4 && read_at(&rd, dp, t, 4)) {
                        out->track = (t[2] << 8) | t[3];
                        if (out->track > 0) got = 1;
                    }
                    break;
                }
                case FOURCC(0xA9, 'd', 'a', 'y'): {
                    char ybuf[16];
                    copy_clean_text(&rd, dp, dl, ybuf, (int)sizeof(ybuf));
                    out->year = atoi(ybuf);
                    if (out->year > 0) got = 1;
                    break;
                }
                case FOURCC('c', 'o', 'v', 'r'):
                    if (!out->has_art && dl > 16 && dl <= MAX_COVER) {
                        out->has_art    = 1;
                        out->art_offset = (long)dp;
                        out->art_len    = (long)dl;
                        got = 1;
                    }
                    break;
                default:
                    break;
            }
        }
        if (!out->artist[0] && album_artist[0]) {
            strncpy(out->artist, album_artist, sizeof(out->artist) - 1);
            out->artist[sizeof(out->artist) - 1] = '\0';
            got = 1;
        }
    }

    rd_free(&rd);
    sceIoClose(file);
    return got;
}

int m4a_read_album(const char *path, char *out, int outsz)
{
    SceUID file;
    u32 file_size, pos;
    Rd rd;
    Box moov, ilst, it;
    int found = 0;

    if (out && outsz > 0) out[0] = '\0';
    if (!path || !out || outsz <= 0) return 0;

    file = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (file < 0) return 0;

    file_size = (u32)sceIoLseek32(file, 0, PSP_SEEK_END);
    rd_init(&rd, file);

    if (find_box(&rd, 0, file_size, FOURCC('m', 'o', 'o', 'v'), &moov) &&
        find_ilst(&rd, &moov, &ilst)) {
        for (pos = ilst.body; box_at(&rd, pos, ilst.end, &it); pos = it.end) {
            if (it.type == FOURCC(0xA9, 'a', 'l', 'b')) {
                u32 dp = 0, dl = 0;
                if (item_data(&rd, &it, &dp, &dl) >= 0) {
                    copy_clean_text(&rd, dp, dl, out, outsz);
                    if (out[0]) found = 1;
                }
                break;
            }
        }
    }

    rd_free(&rd);
    sceIoClose(file);
    return found;
}

int m4a_probe_duration_sec(const char *path)
{
    int dur = 0;
    m4a_read_metadata(path, NULL, &dur);
    return dur;
}
