#include <pspiofilemgr.h>
#include <opus/opusfile.h>

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "opus.h"

#define OPUS_MAX_COVER_BYTES (4u * 1024u * 1024u)

static void scopy(char *dst, int sz, const char *src)
{
    int i = 0;
    if (sz <= 0) return;
    if (!src) { dst[0] = '\0'; return; }
    while (src[i] && i < sz - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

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

static int parse_year_str(const char *s)
{
    int y;
    if (!s) return 0;
    while (*s && !isdigit((unsigned char)*s)) s++;
    if (!*s) return 0;
    y = atoi(s);
    if (y >= 1000 && y <= 9999) return y;
    return 0;
}

int opus_is_file(const char *path)
{
    SceUID fd;
    if (!path || !path[0]) return 0;

    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        unsigned char h[64];
        int rd = sceIoRead(fd, h, sizeof(h));
        sceIoClose(fd);
        if (rd >= 36 && memcmp(h, "OggS", 4) == 0) {
            int seg = (int)h[26];
            int off = 27 + seg;
            if (off + 8 <= rd && memcmp(h + off, "OpusHead", 8) == 0)
                return 1;
            return 0;
        }
        if (rd >= 4 && memcmp(h, "fLaC", 4) == 0)
            return 0;
        if (rd >= 8 &&
            (memcmp(h + 4, "ftyp", 4) == 0 ||
             memcmp(h + 4, "moov", 4) == 0 ||
             memcmp(h + 4, "wide", 4) == 0 ||
             memcmp(h + 4, "free", 4) == 0 ||
             memcmp(h + 4, "skip", 4) == 0))
            return 0;
    }

    return has_ext_ci(path, "opus") || has_ext_ci(path, "opu");
}

int opus_read_metadata(const char *path, ID3Tag *out, int *duration_sec)
{
    OggOpusFile *of;
    const OpusTags *tags;
    int err = 0;

    if (out) memset(out, 0, sizeof(*out));
    if (duration_sec) *duration_sec = 0;
    if (!path || !path[0]) return 0;

    of = op_open_file(path, &err);
    if (!of) return 0;

    if (duration_sec) {
        ogg_int64_t pcm = op_pcm_total(of, -1);
        if (pcm > 0)
            *duration_sec = (int)(pcm / 48000);
    }

    if (out) {
        tags = op_tags(of, -1);
        if (tags) {
            const char *v;
            v = opus_tags_query(tags, "TITLE", 0);
            if (v && v[0]) scopy(out->title, (int)sizeof(out->title), v);

            v = opus_tags_query(tags, "ARTIST", 0);
            if (!v || !v[0]) v = opus_tags_query(tags, "ALBUMARTIST", 0);
            if (v && v[0]) scopy(out->artist, (int)sizeof(out->artist), v);

            v = opus_tags_query(tags, "ALBUM", 0);
            if (v && v[0]) scopy(out->album, (int)sizeof(out->album), v);

            v = opus_tags_query(tags, "TRACKNUMBER", 0);
            if (v && v[0]) {
                int tn = atoi(v);
                if (tn > 0) out->track = tn;
            }

            v = opus_tags_query(tags, "DATE", 0);
            if (!v || !v[0]) v = opus_tags_query(tags, "YEAR", 0);
            if (v && v[0]) out->year = parse_year_str(v);
        }
    }

    op_free(of);
    return 1;
}

int opus_read_album(const char *path, char *out, int outsz)
{
    OggOpusFile *of;
    const OpusTags *tags;
    const char *v;
    int err = 0;

    if (out && outsz > 0) out[0] = '\0';
    if (!path || !path[0] || !out || outsz <= 0) return 0;

    of = op_open_file(path, &err);
    if (!of) return 0;

    tags = op_tags(of, -1);
    if (tags) {
        v = opus_tags_query(tags, "ALBUM", 0);
        if (v && v[0]) scopy(out, outsz, v);
    }

    op_free(of);
    return out[0] != '\0';
}

int opus_read_cover(const char *path, unsigned char **out_buf, unsigned long *out_len)
{
    OggOpusFile *of;
    const OpusTags *tags;
    int err = 0, n, i;
    unsigned char *best_buf = NULL;
    unsigned long best_len = 0;

    if (out_buf) *out_buf = NULL;
    if (out_len) *out_len = 0;
    if (!path || !path[0] || !out_buf || !out_len) return 0;

    of = op_open_file(path, &err);
    if (!of) return 0;

    tags = op_tags(of, -1);
    if (tags) {
        n = opus_tags_query_count(tags, "METADATA_BLOCK_PICTURE");
        for (i = 0; i < n; i++) {
            const char *val = opus_tags_query(tags, "METADATA_BLOCK_PICTURE", i);
            OpusPictureTag pic;
            if (!val || !val[0]) continue;
            opus_picture_tag_init(&pic);
            if (opus_picture_tag_parse(&pic, val) == 0) {
                if (pic.data && pic.data_length > 0 &&
                    pic.data_length <= OPUS_MAX_COVER_BYTES &&
                    pic.format != OP_PIC_FORMAT_URL) {
                    int is_front = (pic.type == 3);
                    if (!best_buf || is_front) {
                        unsigned char *cp = (unsigned char *)malloc((size_t)pic.data_length);
                        if (cp) {
                            memcpy(cp, pic.data, (size_t)pic.data_length);
                            free(best_buf);
                            best_buf = cp;
                            best_len = (unsigned long)pic.data_length;
                        }
                    }
                    opus_picture_tag_clear(&pic);
                    if (is_front && best_buf) break;
                    continue;
                }
            }
            opus_picture_tag_clear(&pic);
        }
    }

    op_free(of);
    if (!best_buf || best_len == 0) {
        free(best_buf);
        return 0;
    }
    *out_buf = best_buf;
    *out_len = best_len;
    return 1;
}
