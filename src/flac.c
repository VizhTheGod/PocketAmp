#include <pspkernel.h>
#include <pspiofilemgr.h>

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

#include "flac.h"

/* Weak POSIX stubs in case libFLAC objects in the archive reference them */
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
 * 2 x 4 KB (1024 stereo 16-bit frames) 64-byte aligned ping-pong DMA buffers +
 * 64 KB 64-byte aligned file read-ahead buffer to minimize Memory Stick I/O. */
#define FLAC_RING_MASK   (FLAC_PCM_BUF_FRAMES - 1)
#define FLAC_IO_BUF_SIZE (64 * 1024)

static short         g_pcm_ring[FLAC_PCM_BUF_FRAMES * 2] __attribute__((aligned(64)));
static short         g_out_chunk[2][FLAC_OUT_SPC * 2]    __attribute__((aligned(64)));
static unsigned char g_io_buf[FLAC_IO_BUF_SIZE]          __attribute__((aligned(64)));

static int g_ring_read  = 0;
static int g_ring_write = 0;
static int g_ring_count = 0;
static int g_out_idx    = 0;

static FLAC__StreamDecoder *g_decoder       = NULL;
static SceUID               g_fd            = -1;
static SceOff               g_file_size     = 0;
static SceOff               g_file_pos      = 0;
static SceOff               g_io_buf_pos    = 0;
static int                  g_io_buf_len    = 0;
static char                 g_open_path[512];
static FLAC__uint64         g_total_samples = 0;
static int                  g_src_rate      = 44100;
static int                  g_out_rate      = 44100;
static int                  g_channels      = 2;
static int                  g_bps           = 16;
static int                  g_eof           = 0;
static int                  g_err           = 0;
static int                  g_last_open_err = 0;

/* Persistent resampler state across write_callback invocations */
static long long            g_resample_phase = 0;
static int                  g_prev_l         = 0;
static int                  g_prev_r         = 0;
static int                  g_has_prev       = 0;
static int                  g_box_sum_l      = 0;
static int                  g_box_sum_r      = 0;
static int                  g_box_count      = 0;

int flac_last_open_error(void)
{
    return g_last_open_err;
}

int flac_is_file(const char *path)
{
    size_t n;
    SceUID fd;
    if (!path || !path[0]) return 0;

    /* Probe first 12 bytes (magic header) */
    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        unsigned char h[12];
        int rd = sceIoRead(fd, h, 12);
        if (rd >= 4 && h[0] == 'f' && h[1] == 'L' && h[2] == 'a' && h[3] == 'C') {
            sceIoClose(fd);
            return 1;
        }
        if (rd >= 10 && h[0] == 'I' && h[1] == 'D' && h[2] == '3') {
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
                sceIoClose(fd);
                return 1;
            }
        }
        if (rd >= 8 &&
            (memcmp(h + 4, "ftyp", 4) == 0 ||
             memcmp(h + 4, "moov", 4) == 0 ||
             memcmp(h + 4, "wide", 4) == 0 ||
             memcmp(h + 4, "free", 4) == 0 ||
             memcmp(h + 4, "skip", 4) == 0)) {
            sceIoClose(fd);
            return 0;
        }
        sceIoClose(fd);
    }

    n = strlen(path);
    while (n > 0 && (path[n - 1] == ' ' || path[n - 1] == '\r' || path[n - 1] == '\n'))
        n--;
    /* Match .flac (5 chars) and FAT32 8.3 short extension .fla (4 chars) */
    if (n >= 5 && path[n - 5] == '.' &&
        tolower((unsigned char)path[n - 4]) == 'f' &&
        tolower((unsigned char)path[n - 3]) == 'l' &&
        tolower((unsigned char)path[n - 2]) == 'a' &&
        tolower((unsigned char)path[n - 1]) == 'c')
        return 1;
    if (n >= 4 && path[n - 4] == '.' &&
        tolower((unsigned char)path[n - 3]) == 'f' &&
        tolower((unsigned char)path[n - 2]) == 'l' &&
        tolower((unsigned char)path[n - 1]) == 'a')
        return 1;
    return 0;
}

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
    FLAC__int32 v = s;
    if (bps == 16) {
        /* 16-bit signed PCM: clamp below */
    } else if (bps == 24) {
        /* 24-bit signed PCM: arithmetic right-shift by 8 with rounding */
        v = (v + 128) >> 8;
    } else if (bps > 16) {
        unsigned int shift = bps - 16;
        v = (v + ((FLAC__int32)1 << (shift - 1))) >> shift;
    } else if (bps == 8) {
        v = v << 8;
    } else if (bps > 0 && bps < 16) {
        v = v << (16 - bps);
    }

    if (v > 32767)  return 32767;
    if (v < -32768) return -32768;
    return (short)v;
}

static short clamp_s16(int v)
{
    if (v > 32767)  return 32767;
    if (v < -32768) return -32768;
    return (short)v;
}

static void reset_resampler_state(void)
{
    g_resample_phase = 0;
    g_prev_l         = 0;
    g_prev_r         = 0;
    g_has_prev       = 0;
    g_box_sum_l      = 0;
    g_box_sum_r      = 0;
    g_box_count      = 0;
}

static void ring_push(short l, short r)
{
    int w;
    if (g_ring_count >= FLAC_PCM_BUF_FRAMES) return;
    w = g_ring_write & FLAC_RING_MASK;
    g_pcm_ring[2 * w]     = l;
    g_pcm_ring[2 * w + 1] = r;
    g_ring_write = (w + 1) & FLAC_RING_MASK;
    g_ring_count++;
}

/* --- Buffered 64KB sceIo stream callbacks for libFLAC --- */

static int flac_fill_io_buf(SceOff off)
{
    int rd = -1;
    g_io_buf_len = 0;
    if (g_fd < 0) return -1;

    if (sceIoLseek(g_fd, off, PSP_SEEK_SET) == off)
        rd = sceIoRead(g_fd, g_io_buf, FLAC_IO_BUF_SIZE);
    if (rd < 0 && g_open_path[0]) {
        /* Reopen if file handle was invalidated by PSP suspend/resume */
        sceIoClose(g_fd);
        g_fd = sceIoOpen(g_open_path, PSP_O_RDONLY, 0777);
        if (g_fd >= 0 && sceIoLseek(g_fd, off, PSP_SEEK_SET) == off)
            rd = sceIoRead(g_fd, g_io_buf, FLAC_IO_BUF_SIZE);
    }
    if (rd > 0) {
        g_io_buf_pos = off;
        g_io_buf_len = rd;
    }
    return rd;
}

static FLAC__StreamDecoderReadStatus flac_read_cb(
    const FLAC__StreamDecoder *decoder,
    FLAC__byte buffer[],
    size_t *bytes,
    void *client_data)
{
    size_t want, total = 0;
    (void)decoder; (void)client_data;

    if (!bytes || *bytes == 0)
        return FLAC__STREAM_DECODER_READ_STATUS_ABORT;
    if (g_fd < 0) {
        *bytes = 0;
        return FLAC__STREAM_DECODER_READ_STATUS_ABORT;
    }

    want = *bytes;
    while (total < want) {
        if (g_io_buf_len > 0 &&
            g_file_pos >= g_io_buf_pos &&
            g_file_pos < g_io_buf_pos + (SceOff)g_io_buf_len) {
            size_t avail = (size_t)((g_io_buf_pos + (SceOff)g_io_buf_len) - g_file_pos);
            size_t take  = (want - total < avail) ? (want - total) : avail;
            memcpy(buffer + total,
                   g_io_buf + (size_t)(g_file_pos - g_io_buf_pos),
                   take);
            g_file_pos += (SceOff)take;
            total      += take;
        } else {
            int rd = flac_fill_io_buf(g_file_pos);
            if (rd < 0) {
                if (total > 0) break;
                *bytes = 0;
                return FLAC__STREAM_DECODER_READ_STATUS_ABORT;
            }
            if (rd == 0)
                break;
        }
    }

    *bytes = total;
    if (total == 0)
        return FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;
    return FLAC__STREAM_DECODER_READ_STATUS_CONTINUE;
}

static FLAC__StreamDecoderSeekStatus flac_seek_cb(
    const FLAC__StreamDecoder *decoder,
    FLAC__uint64 absolute_byte_offset,
    void *client_data)
{
    SceOff target = (SceOff)absolute_byte_offset;
    (void)decoder; (void)client_data;

    if (g_fd < 0 || target < 0)
        return FLAC__STREAM_DECODER_SEEK_STATUS_ERROR;
    if (g_file_size > 0 && target > g_file_size)
        return FLAC__STREAM_DECODER_SEEK_STATUS_ERROR;

    g_file_pos = target;
    if (g_io_buf_len <= 0 ||
        target < g_io_buf_pos ||
        target >= g_io_buf_pos + (SceOff)g_io_buf_len) {
        g_io_buf_len = 0;
    }
    return FLAC__STREAM_DECODER_SEEK_STATUS_OK;
}

static FLAC__StreamDecoderTellStatus flac_tell_cb(
    const FLAC__StreamDecoder *decoder,
    FLAC__uint64 *absolute_byte_offset,
    void *client_data)
{
    (void)decoder; (void)client_data;
    if (g_fd < 0 || !absolute_byte_offset)
        return FLAC__STREAM_DECODER_TELL_STATUS_ERROR;
    *absolute_byte_offset = (FLAC__uint64)g_file_pos;
    return FLAC__STREAM_DECODER_TELL_STATUS_OK;
}

static FLAC__StreamDecoderLengthStatus flac_length_cb(
    const FLAC__StreamDecoder *decoder,
    FLAC__uint64 *stream_length,
    void *client_data)
{
    (void)decoder; (void)client_data;
    if (g_fd < 0 || g_file_size <= 0 || !stream_length)
        return FLAC__STREAM_DECODER_LENGTH_STATUS_ERROR;
    *stream_length = (FLAC__uint64)g_file_size;
    return FLAC__STREAM_DECODER_LENGTH_STATUS_OK;
}

static FLAC__bool flac_eof_cb(
    const FLAC__StreamDecoder *decoder,
    void *client_data)
{
    (void)decoder; (void)client_data;
    return (g_fd < 0 || (g_file_size > 0 && g_file_pos >= g_file_size)) ? true : false;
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

    /* Always inspect frame->header fields directly on every frame */
    if (srate > 0) {
        if ((int)srate != g_src_rate) {
            g_src_rate = (int)srate;
            g_out_rate = pick_psp_rate(g_src_rate);
            reset_resampler_state();
        }
    } else {
        srate = (unsigned int)(g_src_rate > 0 ? g_src_rate : 44100);
    }

    if (channels > 0) {
        g_channels = (int)channels;
    } else {
        channels = (unsigned int)(g_channels > 0 ? g_channels : 2);
    }

    if (bps > 0) {
        g_bps = (int)bps;
    } else {
        bps = (unsigned int)(g_bps > 0 ? g_bps : 16);
    }

    ch0 = buffer[0];
    ch1 = (channels >= 2 && buffer[1]) ? buffer[1] : buffer[0];

    if (g_src_rate == g_out_rate) {
        for (i = 0; i < blocksize; i++) {
            short l = sample_to_s16(ch0[i], bps);
            short r = sample_to_s16(ch1[i], bps);
            ring_push(l, r);
        }
    } else if (g_out_rate > 0 && g_src_rate == g_out_rate * 2) {
        /* Exact 2:1 Hi-Res downsampling (88.2kHz -> 44.1kHz, 96kHz -> 48kHz):
         * Continuous 2-tap boxcar average across frame boundaries to prevent aliasing. */
        for (i = 0; i < blocksize; i++) {
            int l = (int)sample_to_s16(ch0[i], bps);
            int r = (int)sample_to_s16(ch1[i], bps);
            g_box_sum_l += l;
            g_box_sum_r += r;
            g_box_count++;
            if (g_box_count >= 2) {
                ring_push(clamp_s16((g_box_sum_l + 1) >> 1),
                          clamp_s16((g_box_sum_r + 1) >> 1));
                g_box_sum_l = 0;
                g_box_sum_r = 0;
                g_box_count = 0;
            }
            g_prev_l   = l;
            g_prev_r   = r;
            g_has_prev = 1;
        }
    } else if (g_out_rate > 0 && g_src_rate == g_out_rate * 4) {
        /* Exact 4:1 Hi-Res downsampling (176.4kHz -> 44.1kHz, 192kHz -> 48kHz):
         * Continuous 4-tap boxcar average across frame boundaries to prevent aliasing. */
        for (i = 0; i < blocksize; i++) {
            int l = (int)sample_to_s16(ch0[i], bps);
            int r = (int)sample_to_s16(ch1[i], bps);
            g_box_sum_l += l;
            g_box_sum_r += r;
            g_box_count++;
            if (g_box_count >= 4) {
                ring_push(clamp_s16((g_box_sum_l + 2) >> 2),
                          clamp_s16((g_box_sum_r + 2) >> 2));
                g_box_sum_l = 0;
                g_box_sum_r = 0;
                g_box_count = 0;
            }
            g_prev_l   = l;
            g_prev_r   = r;
            g_has_prev = 1;
        }
    } else if (g_src_rate > 0 && g_out_rate > 0) {
        /* General ratio resampling with continuous Q16 fractional phase and
         * linear interpolation between (g_prev_l, g_prev_r) and current sample. */
        long long step = ((long long)g_src_rate << 16) / (long long)g_out_rate;
        if (step <= 0) step = 65536;
        for (i = 0; i < blocksize; i++) {
            int raw_l = (int)sample_to_s16(ch0[i], bps);
            int raw_r = (int)sample_to_s16(ch1[i], bps);
            int cur_l = raw_l;
            int cur_r = raw_r;

            if (!g_has_prev) {
                g_prev_l   = raw_l;
                g_prev_r   = raw_r;
                g_has_prev = 1;
            } else if (g_src_rate > g_out_rate) {
                /* 2-tap anti-aliasing low-pass before fractional interpolation */
                cur_l = (g_prev_l + raw_l + 1) >> 1;
                cur_r = (g_prev_r + raw_r + 1) >> 1;
            }

            while (g_resample_phase < 65536) {
                int frac  = (int)(g_resample_phase & 0xFFFF);
                int out_l = g_prev_l + (((cur_l - g_prev_l) * frac) >> 16);
                int out_r = g_prev_r + (((cur_r - g_prev_r) * frac) >> 16);
                ring_push(clamp_s16(out_l), clamp_s16(out_r));
                g_resample_phase += step;
            }
            g_resample_phase -= 65536;
            g_prev_l = cur_l;
            g_prev_r = cur_r;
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
    g_last_open_err = 0;
    if (!path || !path[0]) {
        g_last_open_err = -1;
        return -1;
    }

    g_fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (g_fd < 0) {
        g_last_open_err = (int)g_fd;
        return (int)g_fd;
    }

    strncpy(g_open_path, path, sizeof(g_open_path) - 1);
    g_open_path[sizeof(g_open_path) - 1] = '\0';

    g_file_size  = sceIoLseek(g_fd, 0, PSP_SEEK_END);
    sceIoLseek(g_fd, 0, PSP_SEEK_SET);
    g_file_pos   = 0;
    g_io_buf_pos = 0;
    g_io_buf_len = 0;

    g_ring_read     = 0;
    g_ring_write    = 0;
    g_ring_count    = 0;
    g_out_idx       = 0;
    g_total_samples = 0;
    g_src_rate      = 44100;
    g_out_rate      = 44100;
    g_channels      = 2;
    g_bps           = 16;
    g_eof           = 0;
    g_err           = 0;
    reset_resampler_state();

    g_decoder = FLAC__stream_decoder_new();
    if (!g_decoder) {
        g_last_open_err = -2;
        flac_close();
        return -2;
    }

    (void)FLAC__stream_decoder_set_md5_checking(g_decoder, false);

    st = FLAC__stream_decoder_init_stream(
        g_decoder,
        flac_read_cb,
        flac_seek_cb,
        flac_tell_cb,
        flac_length_cb,
        flac_eof_cb,
        write_callback,
        metadata_callback,
        error_callback,
        NULL);
    if (st != FLAC__STREAM_DECODER_INIT_STATUS_OK) {
        g_last_open_err = -3;
        flac_close();
        return -3;
    }

    if (!FLAC__stream_decoder_process_until_end_of_metadata(g_decoder)) {
        g_last_open_err = -4;
        flac_close();
        return -4;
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
    if (g_fd >= 0) {
        sceIoClose(g_fd);
        g_fd = -1;
    }
    g_open_path[0] = '\0';
    g_file_size    = 0;
    g_file_pos     = 0;
    g_io_buf_pos   = 0;
    g_io_buf_len   = 0;
    g_ring_read    = 0;
    g_ring_write   = 0;
    g_ring_count   = 0;
    g_eof          = 1;
    reset_resampler_state();
}

int flac_decode(short **out_buf, int *out_spc)
{
    int take, i;
    short *out;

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

    out  = g_out_chunk[g_out_idx];
    take = (g_ring_count >= FLAC_OUT_SPC) ? FLAC_OUT_SPC : g_ring_count;
    for (i = 0; i < take; i++) {
        int idx = (g_ring_read + i) & FLAC_RING_MASK;
        out[2 * i]     = g_pcm_ring[2 * idx];
        out[2 * i + 1] = g_pcm_ring[2 * idx + 1];
    }
    g_ring_read  = (g_ring_read + take) & FLAC_RING_MASK;
    g_ring_count -= take;

    for (i = take; i < FLAC_OUT_SPC; i++) {
        out[2 * i]     = 0;
        out[2 * i + 1] = 0;
    }

    sceKernelDcacheWritebackRange(out, FLAC_OUT_SPC * 2 * sizeof(short));
    g_out_idx ^= 1;

    if (out_buf) *out_buf = out;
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

    g_ring_read  = 0;
    g_ring_write = 0;
    g_ring_count = 0;
    g_eof        = 0;
    reset_resampler_state();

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
int flac_bit_depth(void)    { return g_bps > 0 ? g_bps : 16; }
int flac_channels(void)     { return g_channels > 0 ? g_channels : 2; }
int flac_eof(void)          { return g_eof && (g_ring_count <= 0); }

int flac_bitrate_kbps(void)
{
    int dur = flac_duration_sec();
    if (dur > 0 && g_file_size > 0) {
        int kbps = (int)((long long)g_file_size * 8 / ((long long)dur * 1000));
        if (kbps > 0) return kbps;
    }
    return 850;
}

int flac_duration_sec(void)
{
    if (g_src_rate <= 0 || g_total_samples == 0) return 0;
    return (int)((g_total_samples + (FLAC__uint64)(g_src_rate / 2)) /
                 (FLAC__uint64)g_src_rate);
}

/* -------------------------------------------------------------------------
 * Direct single-pass sceIo FLAC metadata reader (STREAMINFO + VORBIS_COMMENT + PICTURE)
 * Preserves full UTF-8 strings (Vietnamese, etc.) and avoids newlib fopen/stat limits.
 * ------------------------------------------------------------------------- */

static unsigned int be32(const unsigned char *b)
{
    return ((unsigned int)b[0] << 24) |
           ((unsigned int)b[1] << 16) |
           ((unsigned int)b[2] << 8)  |
           (unsigned int)b[3];
}

static unsigned int le32(const unsigned char *b)
{
    return (unsigned int)b[0] |
           ((unsigned int)b[1] << 8)  |
           ((unsigned int)b[2] << 16) |
           ((unsigned int)b[3] << 24);
}

static void copy_utf8_trimmed(const char *src, int len, char *out, int outsz)
{
    int o = 0, i = 0;
    if (!out || outsz <= 0) return;
    while (i < len && (src[i] == ' ' || src[i] == '\t' || src[i] == '\r' || src[i] == '\n'))
        i++;
    for (; i < len && o < outsz - 1; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == 0) break;
        if (c >= 0x20 && c != 0x7F)
            out[o++] = (char)c;
    }
    while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t' || out[o - 1] == '\r' || out[o - 1] == '\n'))
        o--;
    out[o] = '\0';
}

static int key_eq(const char *key, int klen, const char *want)
{
    int i;
    for (i = 0; i < klen; i++) {
        if (!want[i]) return 0;
        if (tolower((unsigned char)key[i]) != tolower((unsigned char)want[i]))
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

    if (!entry || elen <= 0 || !out) return;
    for (i = 0; i < elen; i++) {
        if (entry[i] == '=') { eq = i; break; }
    }
    if (eq <= 0) return;

    val  = entry + eq + 1;
    vlen = elen - (eq + 1);
    if (vlen <= 0) return;

    if (key_eq(entry, eq, "TITLE")) {
        if (!out->title[0])
            copy_utf8_trimmed(val, vlen, out->title, (int)sizeof(out->title));
    } else if (key_eq(entry, eq, "ARTIST")) {
        if (!out->artist[0])
            copy_utf8_trimmed(val, vlen, out->artist, (int)sizeof(out->artist));
    } else if (key_eq(entry, eq, "ALBUMARTIST") ||
               key_eq(entry, eq, "ALBUM ARTIST")) {
        if (fallback_artist && !fallback_artist[0])
            copy_utf8_trimmed(val, vlen, fallback_artist, fbsz);
    } else if (key_eq(entry, eq, "ALBUM")) {
        if (!out->album[0])
            copy_utf8_trimmed(val, vlen, out->album, (int)sizeof(out->album));
    } else if (key_eq(entry, eq, "TRACKNUMBER") ||
               key_eq(entry, eq, "TRACK")) {
        if (!out->track) {
            char tmp[16];
            copy_utf8_trimmed(val, vlen, tmp, (int)sizeof(tmp));
            out->track = atoi(tmp);
        }
    } else if (key_eq(entry, eq, "DATE") ||
               key_eq(entry, eq, "YEAR") ||
               key_eq(entry, eq, "ORIGINALYEAR")) {
        if (!out->year) {
            char tmp[16];
            copy_utf8_trimmed(val, vlen, tmp, (int)sizeof(tmp));
            out->year = atoi(tmp);
        }
    }
}

static void parse_vorbis_block(SceUID fd, long bstart, long blen,
                               ID3Tag *out, char *album_only, int album_sz,
                               int *got)
{
    unsigned char b4[4];
    unsigned int vendor_len, num_comments, i;
    long cur = bstart;
    long bend = bstart + blen;
    char fallback_artist[256];

    fallback_artist[0] = '\0';
    if (blen < 8) return;
    if (sceIoLseek32(fd, cur, PSP_SEEK_SET) < 0) return;
    if (sceIoRead(fd, b4, 4) != 4) return;
    vendor_len = le32(b4);
    cur += 4 + (long)vendor_len;
    if (cur + 4 > bend) return;
    if (sceIoLseek32(fd, cur, PSP_SEEK_SET) < 0) return;
    if (sceIoRead(fd, b4, 4) != 4) return;
    num_comments = le32(b4);
    cur += 4;

    if (num_comments > 4096) num_comments = 4096;
    for (i = 0; i < num_comments && cur + 4 <= bend; i++) {
        unsigned int elen;
        char entry[512];
        int rd_len;

        if (sceIoLseek32(fd, cur, PSP_SEEK_SET) < 0) break;
        if (sceIoRead(fd, b4, 4) != 4) break;
        elen = le32(b4);
        cur += 4;
        if (elen == 0 || cur + (long)elen > bend) {
            cur += (long)elen;
            continue;
        }

        rd_len = (elen < sizeof(entry) - 1) ? (int)elen : (int)(sizeof(entry) - 1);
        if (sceIoRead(fd, entry, rd_len) != rd_len) break;
        entry[rd_len] = '\0';
        cur += (long)elen;

        if (album_only) {
            int eq = -1, k;
            for (k = 0; k < rd_len; k++) {
                if (entry[k] == '=') { eq = k; break; }
            }
            if (eq > 0 && key_eq(entry, eq, "ALBUM")) {
                copy_utf8_trimmed(entry + eq + 1, rd_len - (eq + 1), album_only, album_sz);
                if (album_only[0]) {
                    if (got) *got = 1;
                    return;
                }
            }
        } else if (out) {
            parse_vorbis_comment(entry, rd_len, out, fallback_artist, (int)sizeof(fallback_artist));
            if (got) *got = 1;
        }
    }

    if (out && !out->artist[0] && fallback_artist[0]) {
        strncpy(out->artist, fallback_artist, sizeof(out->artist) - 1);
        out->artist[sizeof(out->artist) - 1] = '\0';
        if (got) *got = 1;
    }
}

static int flac_scan_blocks(const char *path, ID3Tag *out, int *duration_sec,
                            char *album_only, int album_sz)
{
    SceUID fd;
    unsigned char hdr[10];
    long start = 0;
    int got = 0;

    if (out) memset(out, 0, sizeof(*out));
    if (duration_sec) *duration_sec = 0;
    if (album_only && album_sz > 0) album_only[0] = '\0';
    if (!path || !path[0]) return 0;

    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;

    if (sceIoRead(fd, hdr, 10) == 10 &&
        hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == '3') {
        start = 10 + (((long)(hdr[6] & 0x7f) << 21) |
                      ((long)(hdr[7] & 0x7f) << 14) |
                      ((long)(hdr[8] & 0x7f) << 7)  |
                      (long)(hdr[9] & 0x7f));
        if (hdr[5] & 0x10) start += 10;
    }

    if (sceIoLseek32(fd, start, PSP_SEEK_SET) < 0 ||
        sceIoRead(fd, hdr, 4) != 4 ||
        memcmp(hdr, "fLaC", 4) != 0) {
        sceIoClose(fd);
        return 0;
    }

    start += 4;
    for (;;) {
        unsigned char bh[4];
        int is_last, btype;
        long blen, bstart;

        if (sceIoLseek32(fd, start, PSP_SEEK_SET) < 0) break;
        if (sceIoRead(fd, bh, 4) != 4) break;
        is_last = (bh[0] & 0x80) != 0;
        btype   = bh[0] & 0x7f;
        blen    = ((long)bh[1] << 16) | ((long)bh[2] << 8) | (long)bh[3];
        bstart  = start + 4;

        if (blen < 0 || btype == 127) break;

        if (btype == 0 && duration_sec && blen >= 18) {
            /* STREAMINFO block */
            unsigned char sb[18];
            if (sceIoRead(fd, sb, 18) == 18) {
                unsigned int sr = ((unsigned int)sb[10] << 12) |
                                  ((unsigned int)sb[11] << 4)  |
                                  ((unsigned int)sb[12] >> 4);
                unsigned long long tot =
                    ((unsigned long long)(sb[13] & 0x0F) << 32) |
                    ((unsigned long long)sb[14] << 24) |
                    ((unsigned long long)sb[15] << 16) |
                    ((unsigned long long)sb[16] << 8)  |
                    (unsigned long long)sb[17];
                if (sr > 0) {
                    *duration_sec = (int)((tot + (sr / 2)) / sr);
                    got = 1;
                }
            }
        } else if (btype == 4 && (out || album_only) && blen >= 8) {
            /* VORBIS_COMMENT block */
            parse_vorbis_block(fd, bstart, blen, out, album_only, album_sz, &got);
            if (album_only && album_only[0]) {
                sceIoClose(fd);
                return 1;
            }
        } else if (btype == 6 && out && !out->has_art && blen >= 32) {
            /* PICTURE block */
            unsigned char pb[8];
            unsigned int mime_len, desc_len, data_len;
            if (sceIoRead(fd, pb, 8) == 8) {
                mime_len = be32(pb + 4);
                if (mime_len > 0 && mime_len < 128 &&
                    (long)(8 + mime_len + 24) <= blen) {
                    if (sceIoLseek32(fd, bstart + 8 + (long)mime_len, PSP_SEEK_SET) >= 0 &&
                        sceIoRead(fd, pb, 4) == 4) {
                        desc_len = be32(pb);
                        if ((long)(12 + mime_len + desc_len + 20) <= blen) {
                            long dlen_pos = bstart + 12 + (long)mime_len + (long)desc_len + 16;
                            if (sceIoLseek32(fd, dlen_pos, PSP_SEEK_SET) >= 0 &&
                                sceIoRead(fd, pb, 4) == 4) {
                                data_len = be32(pb);
                                if (data_len > 0 &&
                                    (long)(12 + mime_len + desc_len + 20 + data_len) <= blen) {
                                    out->has_art    = 1;
                                    out->art_offset = dlen_pos + 4;
                                    out->art_len    = (long)data_len;
                                    got = 1;
                                }
                            }
                        }
                    }
                }
            }
        }

        if (is_last) break;
        start = bstart + blen;
    }

    sceIoClose(fd);
    return got;
}

int flac_read_metadata(const char *path, ID3Tag *out, int *duration_sec)
{
    return flac_scan_blocks(path, out, duration_sec, NULL, 0);
}

int flac_read_album(const char *path, char *out, int outsz)
{
    return flac_scan_blocks(path, NULL, NULL, out, outsz);
}

int flac_probe_duration_sec(const char *path)
{
    int dur = 0;
    flac_scan_blocks(path, NULL, &dur, NULL, 0);
    return dur;
}
