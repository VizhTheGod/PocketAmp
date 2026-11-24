#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <utime.h>
#include <sys/types.h>
#include <sys/stat.h>

#include <FLAC/stream_decoder.h>
#include <FLAC/format.h>
#include <FLAC/metadata.h>

#include "flac.h"

/* Weak POSIX stubs required by libFLAC metadata_iterators on PSP toolchains
 * (adapted from lightmp3's flacplayer.c). Marked weak so newer toolchains
 * that provide these symbols in libc will not hit duplicate-symbol errors. */
__attribute__((weak)) int chmod(const char *path, mode_t mode)
{
    (void)path; (void)mode;
    return 0;
}

__attribute__((weak)) int chown(const char *path, uid_t owner, gid_t group)
{
    (void)path; (void)owner; (void)group;
    return 0;
}

__attribute__((weak)) int utime(const char *path, const struct utimbuf *times)
{
    (void)path; (void)times;
    return 0;
}

__attribute__((weak)) int utimensat(int dirfd, const char *pathname,
                                    const struct timespec times[2], int flags)
{
    (void)dirfd; (void)pathname; (void)times; (void)flags;
    return 0;
}

/* 128 KB (32768 stereo 16-bit frames) streaming PCM ring buffer +
 * 4 KB (1024 stereo 16-bit frames) 64-byte aligned output DMA buffer. */
#define FLAC_RING_MASK (FLAC_PCM_BUF_FRAMES - 1)

static short g_pcm_ring[FLAC_PCM_BUF_FRAMES * 2] __attribute__((aligned(64)));
static short g_out_chunk[FLAC_OUT_SPC * 2]       __attribute__((aligned(64)));

static int g_ring_read  = 0;
static int g_ring_write = 0;
static int g_ring_count = 0;

static FLAC__StreamDecoder *g_decoder       = NULL;
static FLAC__uint64         g_total_samples = 0;
static int                  g_src_rate      = 44100;
static int                  g_out_rate      = 44100;
static int                  g_channels      = 2;
static int                  g_bps           = 16;
static int                  g_eof           = 0;
static int                  g_err           = 0;
static long long            g_resample_acc  = 0;

int flac_is_file(const char *path)
{
    size_t n;
    if (!path) return 0;
    n = strlen(path);
    if (n < 5 || path[n - 5] != '.') return 0;
    return tolower((unsigned char)path[n - 4]) == 'f' &&
           tolower((unsigned char)path[n - 3]) == 'l' &&
           tolower((unsigned char)path[n - 2]) == 'a' &&
           tolower((unsigned char)path[n - 1]) == 'c';
}

/* PSP sceAudioSRCChReserve supports these exact hardware frequencies
 * (matching lightmp3's pspAudioSetFrequency table). For non-standard or
 * high-res rates (e.g. 88.2kHz / 96kHz), we select 48000Hz or 44100Hz
 * and resample on the fly into the streaming buffer. */
static int is_psp_src_rate(int rate)
{
    switch (rate) {
        case 8000:
        case 11025:
        case 12000:
        case 16000:
        case 22050:
        case 24000:
        case 32000:
        case 44100:
        case 48000:
            return 1;
        default:
            return 0;
    }
}

static int pick_psp_rate(int src_rate)
{
    if (is_psp_src_rate(src_rate)) return src_rate;
    if (src_rate > 0 && (src_rate % 48000) == 0) return 48000;
    return 44100;
}

static short sample_to_s16(FLAC__int32 s, unsigned int bps)
{
    if (bps > 16)      s >>= (bps - 16);
    else if (bps < 16 && bps > 0) s <<= (16 - bps);

    if (s > 32767)  return 32767;
    if (s < -32768) return -32768;
    return (short)s;
}

static void ring_push(short l, short r)
{
    if (g_ring_count >= FLAC_PCM_BUF_FRAMES) return;
    g_pcm_ring[2 * g_ring_write]     = l;
    g_pcm_ring[2 * g_ring_write + 1] = r;
    g_ring_write = (g_ring_write + 1) & FLAC_RING_MASK;
    g_ring_count++;
}

static FLAC__StreamDecoderWriteStatus write_callback(
    const FLAC__StreamDecoder *decoder,
    const FLAC__Frame *frame,
    const FLAC__int32 * const buffer[],
    void *client_data)
{
    unsigned int blocksize = frame->header.blocksize;
    unsigned int channels  = frame->header.channels;
    unsigned int bps       = frame->header.bits_per_sample;
    unsigned int srate     = frame->header.sample_rate;
    const FLAC__int32 *ch0;
    const FLAC__int32 *ch1;
    unsigned int i;

    (void)decoder; (void)client_data;

    if (!buffer || !buffer[0] || blocksize == 0)
        return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;

    if (srate > 0 && (int)srate != g_src_rate) {
        g_src_rate = (int)srate;
        g_out_rate = pick_psp_rate(g_src_rate);
    }
    if (bps == 0) bps = (unsigned int)(g_bps > 0 ? g_bps : 16);

    ch0 = buffer[0];
    ch1 = (channels >= 2 && buffer[1]) ? buffer[1] : buffer[0];

    if (g_src_rate == g_out_rate) {
        if (bps == 16) {
            for (i = 0; i < blocksize; i++) {
                ring_push((short)ch0[i], (short)ch1[i]);
            }
        } else {
            for (i = 0; i < blocksize; i++) {
                ring_push(sample_to_s16(ch0[i], bps),
                          sample_to_s16(ch1[i], bps));
            }
        }
    } else if (g_src_rate > g_out_rate && g_out_rate > 0) {
        /* Downsample high-res FLAC (e.g. 88.2kHz -> 44.1kHz, 96kHz -> 48kHz) */
        for (i = 0; i < blocksize; i++) {
            g_resample_acc += g_out_rate;
            if (g_resample_acc >= g_src_rate) {
                g_resample_acc -= g_src_rate;
                ring_push(sample_to_s16(ch0[i], bps),
                          sample_to_s16(ch1[i], bps));
            }
        }
    } else if (g_src_rate > 0 && g_out_rate > g_src_rate) {
        /* Upsample non-standard low rate to 44100Hz */
        for (i = 0; i < blocksize; i++) {
            short l = sample_to_s16(ch0[i], bps);
            short r = sample_to_s16(ch1[i], bps);
            g_resample_acc += g_out_rate;
            while (g_resample_acc >= g_src_rate) {
                g_resample_acc -= g_src_rate;
                ring_push(l, r);
            }
        }
    }

    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static void metadata_callback(
    const FLAC__StreamDecoder *decoder,
    const FLAC__StreamMetadata *metadata,
    void *client_data)
{
    (void)decoder; (void)client_data;
    if (!metadata) return;

    if (metadata->type == FLAC__METADATA_TYPE_STREAMINFO) {
        int sr = (int)metadata->data.stream_info.sample_rate;
        g_src_rate      = (sr > 0) ? sr : 44100;
        g_out_rate      = pick_psp_rate(g_src_rate);
        g_channels      = (int)metadata->data.stream_info.channels;
        g_bps           = (int)metadata->data.stream_info.bits_per_sample;
        g_total_samples = metadata->data.stream_info.total_samples;
    }
}

static void error_callback(
    const FLAC__StreamDecoder *decoder,
    FLAC__StreamDecoderErrorStatus status,
    void *client_data)
{
    (void)decoder; (void)status; (void)client_data;
    g_err = 1;
}

int flac_open(const char *path)
{
    FLAC__StreamDecoderInitStatus st;

    flac_close();

    g_ring_read     = 0;
    g_ring_write    = 0;
    g_ring_count    = 0;
    g_total_samples = 0;
    g_src_rate      = 44100;
    g_out_rate      = 44100;
    g_channels      = 2;
    g_bps           = 16;
    g_eof           = 0;
    g_err           = 0;
    g_resample_acc  = 0;

    g_decoder = FLAC__stream_decoder_new();
    if (!g_decoder) return -1;

    (void)FLAC__stream_decoder_set_md5_checking(g_decoder, false);

    st = FLAC__stream_decoder_init_file(
        g_decoder, path,
        write_callback, metadata_callback, error_callback, NULL);
    if (st != FLAC__STREAM_DECODER_INIT_STATUS_OK) {
        FLAC__stream_decoder_delete(g_decoder);
        g_decoder = NULL;
        return -1;
    }

    if (!FLAC__stream_decoder_process_until_end_of_metadata(g_decoder)) {
        flac_close();
        return -1;
    }

    return 0;
}

void flac_close(void)
{
    if (g_decoder) {
        if (FLAC__stream_decoder_get_state(g_decoder) !=
            FLAC__STREAM_DECODER_UNINITIALIZED) {
            FLAC__stream_decoder_finish(g_decoder);
        }
        FLAC__stream_decoder_delete(g_decoder);
        g_decoder = NULL;
    }
    g_ring_read  = 0;
    g_ring_write = 0;
    g_ring_count = 0;
    g_eof        = 1;
}

int flac_decode(short **out_buf, int *out_spc)
{
    int take, i;

    if (!g_decoder) {
        g_eof = 1;
        return 0;
    }

    while (g_ring_count < FLAC_OUT_SPC && !g_eof) {
        FLAC__StreamDecoderState st = FLAC__stream_decoder_get_state(g_decoder);
        if (st == FLAC__STREAM_DECODER_END_OF_STREAM ||
            st == FLAC__STREAM_DECODER_ABORTED) {
            g_eof = 1;
            break;
        }
        if (!FLAC__stream_decoder_process_single(g_decoder)) {
            g_eof = 1;
            break;
        }
        st = FLAC__stream_decoder_get_state(g_decoder);
        if (st == FLAC__STREAM_DECODER_END_OF_STREAM) {
            g_eof = 1;
            break;
        }
    }

    if (g_ring_count <= 0)
        return 0;

    take = (g_ring_count >= FLAC_OUT_SPC) ? FLAC_OUT_SPC : g_ring_count;
    for (i = 0; i < take; i++) {
        int idx = (g_ring_read + i) & FLAC_RING_MASK;
        g_out_chunk[2 * i]     = g_pcm_ring[2 * idx];
        g_out_chunk[2 * i + 1] = g_pcm_ring[2 * idx + 1];
    }
    g_ring_read  = (g_ring_read + take) & FLAC_RING_MASK;
    g_ring_count -= take;

    /* Zero-pad tail on the final partial chunk so sceAudioSRC sample count
     * stays constant at FLAC_OUT_SPC without re-reserving the hardware channel. */
    for (i = take; i < FLAC_OUT_SPC; i++) {
        g_out_chunk[2 * i]     = 0;
        g_out_chunk[2 * i + 1] = 0;
    }

    if (out_buf) *out_buf = g_out_chunk;
    if (out_spc) *out_spc = FLAC_OUT_SPC;
    return take;
}

int flac_seek_ms(int target_ms)
{
    FLAC__uint64 target_sample;

    if (!g_decoder || g_src_rate <= 0) return -1;
    if (target_ms < 0) target_ms = 0;

    target_sample = (FLAC__uint64)((long long)target_ms * g_src_rate / 1000);
    if (g_total_samples > 0 && target_sample >= g_total_samples)
        target_sample = (g_total_samples > 1) ? (g_total_samples - 1) : 0;

    /* Reset ring buffer prior to seek_absolute because libFLAC invokes
     * write_callback synchronously for the target frame during the seek. */
    g_ring_read    = 0;
    g_ring_write   = 0;
    g_ring_count   = 0;
    g_resample_acc = 0;
    g_eof          = 0;

    if (!FLAC__stream_decoder_seek_absolute(g_decoder, target_sample)) {
        if (FLAC__stream_decoder_get_state(g_decoder) ==
            FLAC__STREAM_DECODER_SEEK_ERROR) {
            FLAC__stream_decoder_flush(g_decoder);
        }
        return -1;
    }
    if (FLAC__stream_decoder_get_state(g_decoder) ==
        FLAC__STREAM_DECODER_SEEK_ERROR) {
        FLAC__stream_decoder_flush(g_decoder);
    }
    return 0;
}

int flac_sample_rate(void)  { return g_out_rate > 0 ? g_out_rate : 44100; }
int flac_source_rate(void)  { return g_src_rate > 0 ? g_src_rate : 44100; }
int flac_eof(void)          { return g_eof && (g_ring_count <= 0); }

int flac_duration_sec(void)
{
    if (g_src_rate <= 0 || g_total_samples == 0) return 0;
    return (int)((g_total_samples + (FLAC__uint64)(g_src_rate / 2)) /
                 (FLAC__uint64)g_src_rate);
}

/* -------------------------------------------------------------------------
 * Vorbis Comment & STREAMINFO / PICTURE metadata reader
 * ------------------------------------------------------------------------- */

static void copy_clean_utf8(const char *src, int len, char *out, int outsz)
{
    int o = 0, i = 0;
    if (outsz <= 0) return;
    while (i < len && src[i] == ' ') i++;
    for (; i < len && o < outsz - 1; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == 0) break;
        if (c >= 32 && c < 128) {
            out[o++] = (char)c;
        } else if (c >= 128) {
            if (o == 0 || out[o - 1] != '?') out[o++] = '?';
        }
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = '\0';
}

static int key_eq(const char *key, int klen, const char *want)
{
    int i;
    for (i = 0; i < klen; i++) {
        if (!want[i]) return 0;
        if ( tolower((unsigned char)key[i]) !=
             tolower((unsigned char)want[i]) )
            return 0;
    }
    return want[i] == '\0';
}

static void parse_vorbis_comment(const char *entry, int elen,
                                 ID3Tag *out, char *fallback_artist, int fbsz)
{
    int eq = -1, i;
    const char *val;
    int vlen;

    if (!entry || elen <= 0) return;
    for (i = 0; i < elen; i++) {
        if (entry[i] == '=') { eq = i; break; }
    }
    if (eq <= 0) return;

    val  = entry + eq + 1;
    vlen = elen - (eq + 1);
    if (vlen <= 0) return;

    if (key_eq(entry, eq, "TITLE")) {
        if (!out->title[0])
            copy_clean_utf8(val, vlen, out->title, (int)sizeof(out->title));
    } else if (key_eq(entry, eq, "ARTIST")) {
        if (!out->artist[0])
            copy_clean_utf8(val, vlen, out->artist, (int)sizeof(out->artist));
    } else if (key_eq(entry, eq, "ALBUMARTIST") ||
               key_eq(entry, eq, "ALBUM ARTIST")) {
        if (fallback_artist && !fallback_artist[0])
            copy_clean_utf8(val, vlen, fallback_artist, fbsz);
    } else if (key_eq(entry, eq, "ALBUM")) {
        if (!out->album[0])
            copy_clean_utf8(val, vlen, out->album, (int)sizeof(out->album));
    } else if (key_eq(entry, eq, "TRACKNUMBER") ||
               key_eq(entry, eq, "TRACK")) {
        if (!out->track) {
            char tmp[16];
            copy_clean_utf8(val, vlen, tmp, (int)sizeof(tmp));
            out->track = atoi(tmp);
        }
    } else if (key_eq(entry, eq, "DATE") ||
               key_eq(entry, eq, "YEAR") ||
               key_eq(entry, eq, "ORIGINALYEAR")) {
        if (!out->year) {
            char tmp[16];
            copy_clean_utf8(val, vlen, tmp, (int)sizeof(tmp));
            out->year = atoi(tmp);
        }
    }
}

static unsigned int be32(const unsigned char *b)
{
    return ((unsigned int)b[0] << 24) |
           ((unsigned int)b[1] << 16) |
           ((unsigned int)b[2] << 8)  |
           (unsigned int)b[3];
}

/* Locates embedded JPEG/PNG album art inside a FLAC PICTURE metadata block
 * (block type 6) without reading the image payload into RAM. */
static void flac_find_picture(const char *path, ID3Tag *out)
{
    FILE *f;
    unsigned char hdr[10];
    long start = 0;

    if (!out) return;
    f = fopen(path, "rb");
    if (!f) return;

    if (fread(hdr, 1, 10, f) == 10 &&
        hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == '3') {
        start = 10 + (((long)(hdr[6] & 0x7f) << 21) |
                      ((long)(hdr[7] & 0x7f) << 14) |
                      ((long)(hdr[8] & 0x7f) << 7)  |
                      (long)(hdr[9] & 0x7f));
        if (hdr[5] & 0x10) start += 10;
    }

    fseek(f, start, SEEK_SET);
    if (fread(hdr, 1, 4, f) != 4 || memcmp(hdr, "fLaC", 4) != 0) {
        fclose(f);
        return;
    }

    for (;;) {
        unsigned char bh[4];
        int is_last, btype;
        long blen, bstart;

        if (fread(bh, 1, 4, f) != 4) break;
        is_last = (bh[0] & 0x80) != 0;
        btype   = bh[0] & 0x7f;
        blen    = ((long)bh[1] << 16) | ((long)bh[2] << 8) | (long)bh[3];
        bstart  = ftell(f);

        if (blen < 0 || btype == 127) break;

        if (btype == 6 && !out->has_art && blen >= 32) {
            unsigned char pb[8];
            unsigned int mime_len, desc_len, data_len;
            char mime[32];

            if (fread(pb, 1, 8, f) == 8) {
                mime_len = be32(pb + 4);
                if (mime_len > 0 && mime_len < 128 &&
                    (long)(8 + mime_len + 24) <= blen) {
                    unsigned int rd_mime = mime_len < sizeof(mime) - 1
                                         ? mime_len : (unsigned int)(sizeof(mime) - 1);
                    if (fread(mime, 1, rd_mime, f) == rd_mime) {
                        mime[rd_mime] = '\0';
                        if (mime_len > rd_mime)
                            fseek(f, (long)(mime_len - rd_mime), SEEK_CUR);
                        if (fread(pb, 1, 4, f) == 4) {
                            desc_len = be32(pb);
                            if ((long)(12 + mime_len + desc_len + 20) <= blen) {
                                fseek(f, (long)desc_len + 16, SEEK_CUR);
                                if (fread(pb, 1, 4, f) == 4) {
                                    data_len = be32(pb);
                                    if (data_len > 0 &&
                                        (long)(12 + mime_len + desc_len + 20 + data_len) <= blen) {
                                        out->has_art    = 1;
                                        out->art_offset = ftell(f);
                                        out->art_len    = (long)data_len;
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if (is_last) break;
        if (fseek(f, bstart + blen, SEEK_SET) != 0) break;
    }

    fclose(f);
}

int flac_read_metadata(const char *path, ID3Tag *out, int *duration_sec)
{
    FLAC__StreamMetadata *tags = NULL;
    FLAC__StreamMetadata sinfo;
    int got = 0;

    if (out) memset(out, 0, sizeof(*out));
    if (duration_sec) *duration_sec = 0;
    if (!path) return 0;

    if (duration_sec) {
        if (FLAC__metadata_get_streaminfo(path, &sinfo)) {
            if (sinfo.data.stream_info.sample_rate > 0) {
                *duration_sec = (int)((sinfo.data.stream_info.total_samples +
                                       sinfo.data.stream_info.sample_rate / 2) /
                                      sinfo.data.stream_info.sample_rate);
            }
            got = 1;
        }
    }

    if (out) {
        if (FLAC__metadata_get_tags(path, &tags) && tags) {
            if (tags->type == FLAC__METADATA_TYPE_VORBIS_COMMENT) {
                char fallback_artist[128];
                unsigned int i;
                fallback_artist[0] = '\0';
                for (i = 0; i < tags->data.vorbis_comment.num_comments; i++) {
                    const char *e = (const char *)tags->data.vorbis_comment.comments[i].entry;
                    int elen      = (int)tags->data.vorbis_comment.comments[i].length;
                    parse_vorbis_comment(e, elen, out, fallback_artist, (int)sizeof(fallback_artist));
                }
                if (!out->artist[0] && fallback_artist[0]) {
                    strncpy(out->artist, fallback_artist, sizeof(out->artist) - 1);
                    out->artist[sizeof(out->artist) - 1] = '\0';
                }
                got = 1;
            }
            FLAC__metadata_object_delete(tags);
        }
        flac_find_picture(path, out);
        if (out->has_art) got = 1;
    }

    return got;
}

int flac_read_album(const char *path, char *out, int outsz)
{
    FLAC__StreamMetadata *tags = NULL;
    int found = 0;

    if (out && outsz > 0) out[0] = '\0';
    if (!path || !out || outsz <= 0) return 0;

    if (FLAC__metadata_get_tags(path, &tags) && tags) {
        if (tags->type == FLAC__METADATA_TYPE_VORBIS_COMMENT) {
            unsigned int i;
            for (i = 0; i < tags->data.vorbis_comment.num_comments; i++) {
                const char *e = (const char *)tags->data.vorbis_comment.comments[i].entry;
                int elen      = (int)tags->data.vorbis_comment.comments[i].length;
                int eq = -1, k;
                if (!e || elen <= 0) continue;
                for (k = 0; k < elen; k++) {
                    if (e[k] == '=') { eq = k; break; }
                }
                if (eq > 0 && key_eq(e, eq, "ALBUM")) {
                    copy_clean_utf8(e + eq + 1, elen - (eq + 1), out, outsz);
                    if (out[0]) { found = 1; break; }
                }
            }
        }
        FLAC__metadata_object_delete(tags);
    }
    return found;
}

int flac_probe_duration_sec(const char *path)
{
    int dur = 0;
    flac_read_metadata(path, NULL, &dur);
    return dur;
}
