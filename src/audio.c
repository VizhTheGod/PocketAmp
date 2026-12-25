#include <pspkernel.h>
#include <pspthreadman.h>
#include <pspaudio.h>
#include <pspmp3.h>
#include <pspiofilemgr.h>
#include <psputility.h>
#include <psppower.h>
#include <psprtc.h>

#include <malloc.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#include <opus/opusfile.h>

#include "audio.h"
#include "flac.h"
#include "m4a.h"
#include "opus.h"

#define MP3_BUF_SIZE (16 * 1024)
#define PCM_BUF_SIZE (9216)

enum { REQ_NONE = 0, REQ_PLAY, REQ_STOP, REQ_PAUSE, REQ_RESUME };

static SceUID  g_lock;
static SceUID  g_thread = -1;
static volatile int g_thread_run = 1;

static volatile int g_req = REQ_NONE;
static char         g_req_path[512];
static volatile int g_req_total = 0;

static volatile int g_seek_req = 0;
static volatile int g_seek_ms  = 0;

static volatile int g_state = AUDIO_STOPPED;
static volatile int g_elapsed_ms = 0;
static volatile int g_total_sec = 0;
static volatile int g_finished = 0;
static volatile int g_codec_fmt = 0;
static volatile int g_sample_rate = 44100;
static volatile int g_bit_depth = 16;
static volatile int g_bitrate_kbps = 320;
static volatile int g_channels = 2;

static volatile int g_level_q = 0;
static volatile int g_bass_q  = 0;

static volatile int g_band_q[AUDIO_BANDS];

enum {
    AERR_NONE = 0, AERR_OPEN, AERR_RESERVE, AERR_INIT,
    AERR_RESRC, AERR_ALLOC, AERR_THREAD, AERR_SRC, AERR_FLAC,
    AERR_M4A, AERR_ALAC, AERR_OPUS
};
static volatile int g_err_where = AERR_NONE;
static volatile int g_err_code  = 0;

static void set_err(int where, int code) { g_err_code = code; g_err_where = where; }

static unsigned char *g_mp3buf = NULL;
static unsigned char *g_pcmbuf = NULL;

static void lock(void)   { sceKernelWaitSema(g_lock, 1, NULL); }
static void unlock(void) { sceKernelSignalSema(g_lock, 1); }

static int g_src_spc  = 0;
static int g_src_rate = 0;

static int src_ensure(int spc, int rate)
{
    int r, tries, drain_us, old_rate;
    if (g_src_spc == spc && g_src_rate == rate) return 0;

    if (g_src_spc > 0) {

        old_rate = g_src_rate > 0 ? g_src_rate : 44100;
        drain_us = (int)((long long)g_src_spc * 2 * 1000000 / old_rate) + 20000;
        sceKernelDelayThread(drain_us);
        sceAudioSRCChRelease();
    }
    g_src_spc = 0; g_src_rate = 0;

    for (tries = 0; tries < 10; tries++) {
        r = sceAudioSRCChReserve(spc, rate, 2);
        if (r >= 0) { g_src_spc = spc; g_src_rate = rate; return 0; }
        sceKernelDelayThread(8000);
    }
    return r;
}

static int is_frame_header(const unsigned char *h)
{
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return 0;
    if (((h[1] >> 3) & 3) == 1) return 0;
    if (((h[1] >> 1) & 3) == 0) return 0;
    if (((h[2] >> 4) & 0xF) == 0xF) return 0;
    if (((h[2] >> 2) & 3) == 3) return 0;
    return 1;
}

static int find_frame_sync(SceUID fd, int from, int end)
{
    unsigned char win[2048];
    int n, i;
    if (from < 0) from = 0;
    sceIoLseek32(fd, from, PSP_SEEK_SET);
    n = sceIoRead(fd, win, sizeof(win));
    if (n < 4) return from;
    if (n > end - from) n = end - from;
    for (i = 0; i + 4 <= n; i++)
        if (is_frame_header(win + i)) return from + i;
    return from;
}

#define BAND_LP (AUDIO_BANDS - 1)

static const float BAND_A[BAND_LP] = {
    0.008f, 0.013f, 0.020f, 0.030f, 0.045f, 0.066f, 0.098f, 0.139f,
    0.192f, 0.269f, 0.366f, 0.481f, 0.604f, 0.723f, 0.819f
};

static const float BAND_GAIN[AUDIO_BANDS] = {
     5.0f,  6.0f,  7.5f,  9.0f, 11.0f, 13.0f, 16.0f, 19.0f,
    23.0f, 27.0f, 32.0f, 38.0f, 45.0f, 54.0f, 64.0f, 76.0f
};

static void publish_env(float lvl, float bass)
{
    float pl = g_level_q / 4096.0f, pb = g_bass_q / 4096.0f;
    pl += ((lvl  > pl) ? 0.50f : 0.12f) * (lvl  - pl);
    pb += ((bass > pb) ? 0.60f : 0.10f) * (bass - pb);
    g_level_q = (int)(pl * 4096.0f);
    g_bass_q  = (int)(pb * 4096.0f);
}

static void publish_bands(const float *band)
{
    int k;
    for (k = 0; k < AUDIO_BANDS; k++) {
        float p = g_band_q[k] / 4096.0f;
        p += ((band[k] > p) ? 0.55f : 0.14f) * (band[k] - p);
        g_band_q[k] = (int)(p * 4096.0f);
    }
}

/* -------------------------------------------------------------------------
 * 10-Band 32-bit Hardware Float TDF-II Biquad Equalizer (PSP Allegrex FPU)
 *   Winamp-standard bands: 60, 170, 310, 600, 1k, 3k, 6k, 12k, 14k, 16k Hz
 *   Band 0:    Low-shelf
 *   Bands 1-8: Peaking EQ (Q = 1.41f)
 *   Band 9:    High-shelf (all freqs clamped <= 0.42f * rate)
 *   Block-wise processing + active-band compaction + smooth peak limiter
 * ------------------------------------------------------------------------- */

#define EQ_BLOCK_MAX   2048
#define EQ_LIM_THRESH  0.92f

typedef struct {
    float b0, b1, b2;
    float a1, a2;
} BiquadCoeff;

typedef struct {
    float z1, z2;
} BiquadState;

typedef struct {
    const char *name;
    signed char bands[AUDIO_EQ_BANDS];
    float       stereo_side;
} EqPresetDef;

static const float EQ_FREQS[AUDIO_EQ_BANDS] = {
    60.0f, 170.0f, 310.0f, 600.0f, 1000.0f,
    3000.0f, 6000.0f, 12000.0f, 14000.0f, 16000.0f
};

static const char *const EQ_BAND_LABELS[AUDIO_EQ_BANDS] = {
    "60Hz", "170Hz", "310Hz", "600Hz", "1kHz",
    "3kHz", "6kHz", "12kHz", "14kHz", "16kHz"
};

static const EqPresetDef EQ_PRESETS[EQ_COUNT] = {
    /* 0: OFF       */ { "OFF",       {  0,  0,  0,  0,  0,  0,  0,  0,  0,  0 }, 1.00f },
    /* 1: CUSTOM    */ { "CUSTOM",    {  0,  0,  0,  0,  0,  0,  0,  0,  0,  0 }, 1.00f },
    /* 2: HEAVY     */ { "HEAVY",     {  6,  5,  2, -1, -2,  0,  2,  4,  5,  4 }, 1.00f },
    /* 3: POP       */ { "POP",       {  2,  3,  2,  1,  2,  3,  2,  2,  3,  2 }, 1.00f },
    /* 4: JAZZ      */ { "JAZZ",      {  3,  2,  1,  2,  1,  0,  1,  2,  3,  2 }, 1.00f },
    /* 5: UNIQUE    */ { "UNIQUE",    {  4,  3,  0, -2, -1,  1,  3,  4,  4,  3 }, 1.22f },
    /* 6: MEGA BASS */ { "MEGA BASS", {  9,  6, -2,  0,  0,  1,  2,  2,  1,  1 }, 1.00f },
    /* 7: ROCK      */ { "ROCK",      {  5,  4,  2, -1, -2,  1,  3,  4,  5,  4 }, 1.00f }
};

static volatile int  g_eq_preset = EQ_OFF;
static volatile int  g_eq_custom_preamp = 0;
static volatile int  g_eq_custom_bands[AUDIO_EQ_BANDS] = { 0 };
static volatile unsigned int g_eq_gen = 1;

static int           g_eq_active_pres = -1;
static int           g_eq_active_rate = 0;
static unsigned int  g_eq_active_gen  = 0;
static float         g_eq_preamp      = 1.0f;
static float         g_eq_side_gain   = 1.0f;
static int           g_eq_active_cnt  = 0;
static int           g_eq_active_idx[AUDIO_EQ_BANDS];
static BiquadCoeff   g_eq_coeff[AUDIO_EQ_BANDS];
static BiquadState   g_eq_state[2][AUDIO_EQ_BANDS]; /* [channel L/R][band 0..9] */

/* Peak Envelope Limiter state */
static float         g_eq_lim_env = EQ_LIM_THRESH;
static float         g_eq_lim_inv = 1.0f / EQ_LIM_THRESH;
static float         g_eq_lim_att = 0.022f;
static float         g_eq_lim_rel = 0.00038f;

/* Block scratch buffers (16 KB total, PSP-1000 RAM safe) */
static float         g_eq_bufL[EQ_BLOCK_MAX];
static float         g_eq_bufR[EQ_BLOCK_MAX];

static int eq_clamp_db(int db)
{
    if (db < -12) return -12;
    if (db >  12) return  12;
    return db;
}

static void eq_reset_state(void)
{
    memset(g_eq_state, 0, sizeof(g_eq_state));
    g_eq_lim_env = EQ_LIM_THRESH;
    g_eq_lim_inv = 1.0f / EQ_LIM_THRESH;
}

static void biquad_calc_lowshelf(BiquadCoeff *c, float freq, int rate, float db_gain)
{
    float A     = powf(10.0f, db_gain / 40.0f);
    float w0    = 2.0f * 3.14159265f * freq / (float)rate;
    float cosw  = cosf(w0);
    float sinw  = sinf(w0);
    float alpha = sinw * 0.5f * 1.41421356f;
    float sqA2a = 2.0f * sqrtf(A) * alpha;
    float a0    = (A + 1.0f) + (A - 1.0f) * cosw + sqA2a;
    float inv   = 1.0f / a0;

    c->b0 = (A * ((A + 1.0f) - (A - 1.0f) * cosw + sqA2a)) * inv;
    c->b1 = (2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosw)) * inv;
    c->b2 = (A * ((A + 1.0f) - (A - 1.0f) * cosw - sqA2a)) * inv;
    c->a1 = (-2.0f * ((A - 1.0f) + (A + 1.0f) * cosw)) * inv;
    c->a2 = ((A + 1.0f) + (A - 1.0f) * cosw - sqA2a) * inv;
}

static void biquad_calc_peaking(BiquadCoeff *c, float freq, int rate, float Q, float db_gain)
{
    float A     = powf(10.0f, db_gain / 40.0f);
    float w0    = 2.0f * 3.14159265f * freq / (float)rate;
    float cosw  = cosf(w0);
    float sinw  = sinf(w0);
    float alpha = sinw / (2.0f * Q);
    float a0    = 1.0f + alpha / A;
    float inv   = 1.0f / a0;

    c->b0 = (1.0f + alpha * A) * inv;
    c->b1 = (-2.0f * cosw) * inv;
    c->b2 = (1.0f - alpha * A) * inv;
    c->a1 = (-2.0f * cosw) * inv;
    c->a2 = (1.0f - alpha / A) * inv;
}

static void biquad_calc_highshelf(BiquadCoeff *c, float freq, int rate, float db_gain)
{
    float A     = powf(10.0f, db_gain / 40.0f);
    float w0    = 2.0f * 3.14159265f * freq / (float)rate;
    float cosw  = cosf(w0);
    float sinw  = sinf(w0);
    float alpha = sinw * 0.5f * 1.41421356f;
    float sqA2a = 2.0f * sqrtf(A) * alpha;
    float a0    = (A + 1.0f) - (A - 1.0f) * cosw + sqA2a;
    float inv   = 1.0f / a0;

    c->b0 = (A * ((A + 1.0f) + (A - 1.0f) * cosw + sqA2a)) * inv;
    c->b1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosw)) * inv;
    c->b2 = (A * ((A + 1.0f) + (A - 1.0f) * cosw - sqA2a)) * inv;
    c->a1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * cosw)) * inv;
    c->a2 = ((A + 1.0f) - (A - 1.0f) * cosw - sqA2a) * inv;
}

static float eq_preset_auto_preamp_db(int preset)
{
    int b, max_boost = 0;
    float p_db;
    if (preset <= EQ_OFF || preset >= EQ_COUNT) return 0.0f;
    if (preset == EQ_CUSTOM) return (float)g_eq_custom_preamp;
    for (b = 0; b < AUDIO_EQ_BANDS; b++) {
        int g = (int)EQ_PRESETS[preset].bands[b];
        if (g > max_boost) max_boost = g;
    }
    p_db = -0.25f * (float)max_boost;
    if (p_db < -2.5f) p_db = -2.5f;
    return p_db;
}

static void eq_update_coeffs(int preset, int rate, unsigned int gen)
{
    float max_fc, preamp_db;
    int b, active_cnt = 0;

    if (rate <= 0) rate = 44100;
    if (preset < 0 || preset >= EQ_COUNT) preset = EQ_OFF;

    max_fc = (float)rate * 0.42f;
    preamp_db = eq_preset_auto_preamp_db(preset);
    g_eq_preamp = powf(10.0f, preamp_db / 20.0f);
    g_eq_side_gain = EQ_PRESETS[preset].stereo_side;

    /* Limiter time constants: ~1 ms attack, ~60 ms release */
    g_eq_lim_att = 1.0f - expf(-1.0f / (0.001f * (float)rate));
    g_eq_lim_rel = 1.0f - expf(-1.0f / (0.060f * (float)rate));

    for (b = 0; b < AUDIO_EQ_BANDS; b++) {
        float db = (preset == EQ_CUSTOM)
                   ? (float)g_eq_custom_bands[b]
                   : (float)EQ_PRESETS[preset].bands[b];
        if (fabsf(db) < 0.1f) {
            /* Inactive band: skip in hot loop and clear its delay state */
            g_eq_state[0][b].z1 = 0.0f; g_eq_state[0][b].z2 = 0.0f;
            g_eq_state[1][b].z1 = 0.0f; g_eq_state[1][b].z2 = 0.0f;
            continue;
        }
        {
            float fc = EQ_FREQS[b];
            if (fc > max_fc) fc = max_fc;
            if (b == 0)
                biquad_calc_lowshelf(&g_eq_coeff[b], fc, rate, db);
            else if (b == AUDIO_EQ_BANDS - 1)
                biquad_calc_highshelf(&g_eq_coeff[b], fc, rate, db);
            else
                biquad_calc_peaking(&g_eq_coeff[b], fc, rate, 1.41f, db);
        }
        g_eq_active_idx[active_cnt++] = b;
    }

    g_eq_active_cnt  = active_cnt;
    g_eq_active_pres = preset;
    g_eq_active_rate = rate;
    g_eq_active_gen  = gen;
}

static void apply_eq_pcm(short *buf, int frames, int rate)
{
    int preset = g_eq_preset;
    unsigned int gen = g_eq_gen;
    float preamp_norm, side_gain;
    int do_widen, active_cnt;
    int offset = 0;

    if (!buf || frames <= 0) return;
    if (preset <= EQ_OFF || preset >= EQ_COUNT) return;

    if (rate <= 0) rate = 44100;
    if (preset != g_eq_active_pres || rate != g_eq_active_rate || gen != g_eq_active_gen)
        eq_update_coeffs(preset, rate, gen);

    active_cnt = g_eq_active_cnt;
    side_gain  = g_eq_side_gain;
    do_widen   = (side_gain > 1.01f);

    if (active_cnt == 0 && !do_widen && fabsf(g_eq_preamp - 1.0f) < 0.001f)
        return;

    preamp_norm = g_eq_preamp * (1.0f / 32768.0f);

    while (offset < frames) {
        int chunk = frames - offset;
        short *p = buf + offset * 2;
        int i, k;
        float env = g_eq_lim_env;
        float inv_env = g_eq_lim_inv;
        float att = g_eq_lim_att;
        float rel = g_eq_lim_rel;

        if (chunk > EQ_BLOCK_MAX) chunk = EQ_BLOCK_MAX;

        /* 1. Convert PCM block once to normalized float scratch buffers */
        for (i = 0; i < chunk; i++) {
            g_eq_bufL[i] = (float)p[2 * i]     * preamp_norm;
            g_eq_bufR[i] = (float)p[2 * i + 1] * preamp_norm;
        }

        /* 2. Run each active band across the full block (TDF-II in FPU regs) */
        for (k = 0; k < active_cnt; k++) {
            int b = g_eq_active_idx[k];
            float b0 = g_eq_coeff[b].b0;
            float b1 = g_eq_coeff[b].b1;
            float b2 = g_eq_coeff[b].b2;
            float a1 = g_eq_coeff[b].a1;
            float a2 = g_eq_coeff[b].a2;
            float z1, z2;

            z1 = g_eq_state[0][b].z1;
            z2 = g_eq_state[0][b].z2;
            for (i = 0; i < chunk; i++) {
                float x = g_eq_bufL[i];
                float y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                g_eq_bufL[i] = y;
            }
            if (fabsf(z1) < 1e-15f) z1 = 0.0f;
            if (fabsf(z2) < 1e-15f) z2 = 0.0f;
            g_eq_state[0][b].z1 = z1;
            g_eq_state[0][b].z2 = z2;

            z1 = g_eq_state[1][b].z1;
            z2 = g_eq_state[1][b].z2;
            for (i = 0; i < chunk; i++) {
                float x = g_eq_bufR[i];
                float y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                g_eq_bufR[i] = y;
            }
            if (fabsf(z1) < 1e-15f) z1 = 0.0f;
            if (fabsf(z2) < 1e-15f) z2 = 0.0f;
            g_eq_state[1][b].z1 = z1;
            g_eq_state[1][b].z2 = z2;
        }

        /* 3. Optional Mid/Side Stereo Widening (UNIQUE preset) */
        if (do_widen) {
            for (i = 0; i < chunk; i++) {
                float yL = g_eq_bufL[i];
                float yR = g_eq_bufR[i];
                float mid  = 0.5f * (yL + yR);
                float side = 0.5f * (yL - yR) * side_gain;
                g_eq_bufL[i] = mid + side;
                g_eq_bufR[i] = mid - side;
            }
        }

        /* 4. Smooth Peak Envelope Limiter (no per-sample division) + int16 pack */
        for (i = 0; i < chunk; i++) {
            float yL = g_eq_bufL[i];
            float yR = g_eq_bufR[i];
            float aL = (yL < 0.0f) ? -yL : yL;
            float aR = (yR < 0.0f) ? -yR : yR;
            float pk = (aL > aR) ? aL : aR;
            float target = (pk > EQ_LIM_THRESH) ? pk : EQ_LIM_THRESH;
            float gain;
            int outL, outR;

            env += ((target > env) ? att : rel) * (target - env);
            if (env > 16.0f) env = 16.0f;
            /* 1-step Newton-Raphson reciprocal update (zero division in hot loop) */
            inv_env = inv_env * (2.0f - env * inv_env);
            gain = EQ_LIM_THRESH * inv_env;
            if (gain > 1.0f) gain = 1.0f;

            yL *= gain;
            yR *= gain;

            outL = (int)(yL * 32767.0f);
            outR = (int)(yR * 32767.0f);
            if (outL >  32767) outL =  32767;
            if (outL < -32768) outL = -32768;
            if (outR >  32767) outR =  32767;
            if (outR < -32768) outR = -32768;

            p[2 * i]     = (short)outL;
            p[2 * i + 1] = (short)outR;
        }

        if (env < EQ_LIM_THRESH) env = EQ_LIM_THRESH;
        g_eq_lim_env = env;
        g_eq_lim_inv = 1.0f / env;

        offset += chunk;
    }
}

void audio_set_eq(int preset)
{
    if (preset < 0 || preset >= EQ_COUNT)
        preset = EQ_OFF;
    g_eq_preset = preset;
    g_eq_gen++;
}

int audio_get_eq(void)
{
    return g_eq_preset;
}

int audio_cycle_eq(int dir)
{
    int cur = g_eq_preset;
    int next;
    if (dir == 0) dir = 1;
    next = (cur + dir) % EQ_COUNT;
    if (next < 0) next += EQ_COUNT;
    g_eq_preset = next;
    g_eq_gen++;
    return next;
}

const char *audio_eq_preset_name(int preset)
{
    if (preset < 0 || preset >= EQ_COUNT) preset = EQ_OFF;
    return EQ_PRESETS[preset].name;
}

const char *audio_eq_name(void)
{
    return audio_eq_preset_name(g_eq_preset);
}

static void eq_promote_to_custom(void)
{
    int cur = g_eq_preset;
    int b;
    if (cur == EQ_CUSTOM) return;
    if (cur > EQ_OFF && cur < EQ_COUNT) {
        float auto_p = eq_preset_auto_preamp_db(cur);
        g_eq_custom_preamp = eq_clamp_db((int)(auto_p >= 0.0f ? (auto_p + 0.5f) : (auto_p - 0.5f)));
        for (b = 0; b < AUDIO_EQ_BANDS; b++)
            g_eq_custom_bands[b] = (int)EQ_PRESETS[cur].bands[b];
    }
    g_eq_preset = EQ_CUSTOM;
}

int audio_eq_get_preamp(void)
{
    return g_eq_custom_preamp;
}

void audio_eq_set_preamp(int db)
{
    eq_promote_to_custom();
    g_eq_custom_preamp = eq_clamp_db(db);
    g_eq_gen++;
}

int audio_eq_get_band(int band)
{
    if (band < 0 || band >= AUDIO_EQ_BANDS) return 0;
    return g_eq_custom_bands[band];
}

void audio_eq_set_band(int band, int db)
{
    if (band < 0 || band >= AUDIO_EQ_BANDS) return;
    eq_promote_to_custom();
    g_eq_custom_bands[band] = eq_clamp_db(db);
    g_eq_gen++;
}

void audio_eq_get_effective(int *out_preamp_db, int out_bands[AUDIO_EQ_BANDS])
{
    int p = g_eq_preset;
    int b;
    if (p < 0 || p >= EQ_COUNT) p = EQ_OFF;
    if (out_preamp_db) {
        if (p == EQ_CUSTOM) {
            *out_preamp_db = g_eq_custom_preamp;
        } else if (p == EQ_OFF) {
            *out_preamp_db = 0;
        } else {
            float ap = eq_preset_auto_preamp_db(p);
            *out_preamp_db = eq_clamp_db((int)(ap >= 0.0f ? (ap + 0.5f) : (ap - 0.5f)));
        }
    }
    if (out_bands) {
        for (b = 0; b < AUDIO_EQ_BANDS; b++) {
            out_bands[b] = (p == EQ_CUSTOM)
                           ? g_eq_custom_bands[b]
                           : (int)EQ_PRESETS[p].bands[b];
        }
    }
}

void audio_eq_set_custom_all(int preamp_db, const int bands[AUDIO_EQ_BANDS])
{
    int b;
    g_eq_custom_preamp = eq_clamp_db(preamp_db);
    if (bands) {
        for (b = 0; b < AUDIO_EQ_BANDS; b++)
            g_eq_custom_bands[b] = eq_clamp_db(bands[b]);
    }
    g_eq_gen++;
}

void audio_eq_reset_custom(void)
{
    int b;
    g_eq_custom_preamp = 0;
    for (b = 0; b < AUDIO_EQ_BANDS; b++)
        g_eq_custom_bands[b] = 0;
    g_eq_preset = EQ_CUSTOM;
    g_eq_gen++;
}

const char *audio_eq_band_label(int band)
{
    if (band < 0 || band >= AUDIO_EQ_BANDS) return "PRE";
    return EQ_BAND_LABELS[band];
}

static void analyze_pcm(const short *buf, int frames, float *lp, float *lpb)
{
    long sum = 0, bsum = 0;
    long bacc[AUDIO_BANDS];
    int i, k;
    float lpv = *lp;
    float lvl, bass, band[AUDIO_BANDS];
    if (frames <= 0) return;
    for (k = 0; k < AUDIO_BANDS; k++) bacc[k] = 0;
    for (i = 0; i < frames; i++) {
        int   m = ((int)buf[2 * i] + (int)buf[2 * i + 1]) >> 1;
        int   a = m < 0 ? -m : m;
        float fm = (float)m, d;
        float b;
        sum += a;
        lpv += 0.018f * (fm - lpv);
        b = lpv < 0 ? -lpv : lpv;
        bsum += (long)b;

        for (k = 0; k < BAND_LP; k++) {
            lpb[k] += BAND_A[k] * (fm - lpb[k]);
            d = (k == 0) ? lpb[0] : (lpb[k] - lpb[k - 1]);
            bacc[k] += (long)(d < 0 ? -d : d);
        }
        d = fm - lpb[BAND_LP - 1];
        bacc[BAND_LP] += (long)(d < 0 ? -d : d);
    }
    *lp = lpv;
    lvl  = (float)sum  / frames / 32768.0f * 3.2f;
    bass = (float)bsum / frames / 32768.0f * 6.5f;
    if (lvl  > 1.0f) lvl  = 1.0f;
    if (bass > 1.0f) bass = 1.0f;
    publish_env(lvl, bass);
    for (k = 0; k < AUDIO_BANDS; k++) {
        float v = (float)bacc[k] / frames / 32768.0f * BAND_GAIN[k];
        band[k] = v > 1.0f ? 1.0f : v;
    }
    publish_bands(band);
}

static void play_mp3_file(const char *path, int total)
{
    float lpf = 0.0f;
    float lpb[BAND_LP] = {0};
    SceUID fd;
    int handle, rate, eof = 0;
    int stream_start = 0, stream_end;
    int spf;
    long long played = 0;

    unsigned char id3[10];
    SceMp3InitArg arg;

    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) { set_err(AERR_OPEN, fd); g_state = AUDIO_STOPPED; return; }

    stream_end = sceIoLseek32(fd, 0, PSP_SEEK_END);
    sceIoLseek32(fd, 0, PSP_SEEK_SET);

    if (sceIoRead(fd, id3, 10) == 10 &&
        id3[0] == 'I' && id3[1] == 'D' && id3[2] == '3') {
        stream_start = 10 + (((int)(id3[6] & 0x7f) << 21) |
                             ((id3[7] & 0x7f) << 14) |
                             ((id3[8] & 0x7f) << 7) |
                             (id3[9] & 0x7f));

        if (id3[5] & 0x10) stream_start += 10;
    }
    if (stream_start < 0 || stream_start >= stream_end) stream_start = 0;

    stream_start = find_frame_sync(fd, stream_start, stream_end);

    memset(&arg, 0, sizeof(arg));
    arg.mp3StreamStart = stream_start;
    arg.mp3StreamEnd   = stream_end;
    arg.mp3Buf     = g_mp3buf;
    arg.mp3BufSize = MP3_BUF_SIZE;
    arg.pcmBuf     = g_pcmbuf;
    arg.pcmBufSize = PCM_BUF_SIZE;

    handle = sceMp3ReserveMp3Handle(&arg);
    if (handle < 0) {
        set_err(AERR_RESERVE, handle);
        sceIoClose(fd); g_state = AUDIO_STOPPED; return;
    }

    {
        SceUChar8 *dst; SceInt32 towrite, srcpos; int rd;
        if (sceMp3GetInfoToAddStreamData(handle, &dst, &towrite, &srcpos) >= 0) {
            sceIoLseek32(fd, srcpos, PSP_SEEK_SET);
            rd = sceIoRead(fd, dst, towrite);
            if (rd < 0) rd = 0;
            if (rd == 0 || srcpos + rd >= stream_end) eof = 1;
            sceMp3NotifyAddStreamData(handle, rd);
        }
    }

    {
        int ir = sceMp3Init(handle);
        if (ir < 0) {
            set_err(AERR_INIT, ir);
            sceMp3ReleaseMp3Handle(handle);
            sceIoClose(fd);
            g_state = AUDIO_STOPPED;
            return;
        }
    }

    rate = sceMp3GetSamplingRate(handle);
    if (rate <= 0) rate = 44100;
    spf = sceMp3GetMaxOutputSample(handle);
    if (spf <= 0) spf = 1152;

    sceMp3SetLoopNum(handle, 0);

    g_codec_fmt   = 0; /* AFMT_MP3 */
    g_sample_rate = rate;
    g_bit_depth   = 16;
    {
        int br = sceMp3GetBitRate(handle);
        if (br > 0) g_bitrate_kbps = br;
        else if (total > 0 && stream_end > stream_start)
            g_bitrate_kbps = (int)((long long)(stream_end - stream_start) * 8 / ((long long)total * 1000));
        else
            g_bitrate_kbps = 320;
    }
    {
        int ch = sceMp3GetMp3ChannelNum(handle);
        g_channels = (ch == 1) ? 1 : 2;
    }
    g_total_sec   = (total > 0) ? total : 0;
    g_elapsed_ms  = 0;
    g_finished    = 0;
    set_err(AERR_NONE, 0);
    eq_reset_state();
    g_state       = AUDIO_PLAYING;
    lock(); g_seek_req = 0; unlock();

    for (;;) {
        int req, do_seek, seek_ms;
        short *buf = NULL;
        int dec, spc;

        lock();
        req = g_req;
        if (req == REQ_STOP) { g_req = REQ_NONE; unlock(); break; }
        if (req == REQ_PLAY) { unlock(); break; }
        if (req == REQ_PAUSE)  { g_req = REQ_NONE; g_state = AUDIO_PAUSED; }
        else if (req == REQ_RESUME) { g_req = REQ_NONE; g_state = AUDIO_PLAYING; }
        do_seek = g_seek_req; seek_ms = g_seek_ms; g_seek_req = 0;
        unlock();

        if (do_seek) {

            long long tframe = (long long)seek_ms * rate / 1000 / spf;
            int frames = sceMp3GetFrameNum(handle);
            if (tframe < 0) tframe = 0;
            if (frames > 0 && tframe > frames - 1) tframe = frames - 1;
            if (sceMp3ResetPlayPositionByFrame(handle, (SceUInt32)tframe) >= 0) {
                played = tframe * spf;
                g_elapsed_ms = (int)(played * 1000 / rate);
                eof = 0;
                eq_reset_state();
            }
        }

        if (g_state == AUDIO_PAUSED) { sceKernelDelayThread(12000); continue; }

        while (sceMp3CheckStreamDataNeeded(handle) > 0) {
            SceUChar8 *dst; SceInt32 towrite, srcpos; int rd;
            if (sceMp3GetInfoToAddStreamData(handle, &dst, &towrite, &srcpos) < 0)
                break;
            sceIoLseek32(fd, srcpos, PSP_SEEK_SET);
            rd = sceIoRead(fd, dst, towrite);
            if (rd <= 0) { eof = 1; sceMp3NotifyAddStreamData(handle, 0); break; }
            sceMp3NotifyAddStreamData(handle, rd);

            if (srcpos + rd >= stream_end) eof = 1;
        }

        dec = sceMp3Decode(handle, &buf);
        if (dec <= 0) {

            if (eof) { g_finished = 1; break; }
            sceKernelDelayThread(2000);
            continue;
        }

        spc = dec / 4;
        if (spc <= 0) continue;
        if (g_eq_preset != EQ_OFF) {
            apply_eq_pcm(buf, spc, rate);
            sceKernelDcacheWritebackRange(buf, spc * 2 * sizeof(short));
        }
        analyze_pcm(buf, spc, &lpf, lpb);
        {
            int sr = src_ensure(spc, rate);
            if (sr < 0) { set_err(AERR_SRC, sr); sceKernelDelayThread(2000); continue; }
        }
        sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, buf);

        played += spc;
        g_elapsed_ms = (int)(played * 1000 / rate);
    }

    sceMp3ReleaseMp3Handle(handle);
    sceIoClose(fd);
    g_state = AUDIO_STOPPED;
    g_level_q = 0; g_bass_q = 0;
    { int k; for (k = 0; k < AUDIO_BANDS; k++) g_band_q[k] = 0; }
}

static void play_flac_file(const char *path, int total)
{
    static short __attribute__((aligned(64))) out_buf[2][FLAC_OUT_SPC * 2];
    int buf_idx = 0;
    float lpf = 0.0f;
    float lpb[BAND_LP] = {0};
    int rate, dur, rc;
    long long played = 0;

    /* Ensure PSP CPU runs at full 333 MHz during FLAC software decoding */
    scePowerSetClockFrequency(333, 333, 166);

    rc = flac_open(path);
    if (rc < 0) {
        int ferr = flac_last_open_error();
        set_err(AERR_FLAC, ferr ? ferr : rc);
        g_state = AUDIO_STOPPED;
        return;
    }

    rate = flac_sample_rate();
    if (rate <= 0) rate = 44100;
    dur = flac_duration_sec();

    g_codec_fmt    = 1; /* AFMT_FLAC */
    g_sample_rate  = flac_source_rate();
    g_bit_depth    = flac_bit_depth();
    g_bitrate_kbps = flac_bitrate_kbps();
    g_channels     = flac_channels();
    g_total_sec  = (total > 0) ? total : ((dur > 0) ? dur : 0);
    g_elapsed_ms = 0;
    g_finished   = 0;
    set_err(AERR_NONE, 0);
    eq_reset_state();
    g_state      = AUDIO_PLAYING;
    lock(); g_seek_req = 0; unlock();

    for (;;) {
        int req, do_seek, seek_ms;
        short *buf = NULL;
        short *dma_buf;
        int valid_frames, spc = 0;

        lock();
        req = g_req;
        if (req == REQ_STOP) { g_req = REQ_NONE; unlock(); break; }
        if (req == REQ_PLAY) { unlock(); break; }
        if (req == REQ_PAUSE)       { g_req = REQ_NONE; g_state = AUDIO_PAUSED; }
        else if (req == REQ_RESUME) { g_req = REQ_NONE; g_state = AUDIO_PLAYING; }
        do_seek = g_seek_req; seek_ms = g_seek_ms; g_seek_req = 0;
        unlock();

        if (do_seek) {
            if (flac_seek_ms(seek_ms) >= 0) {
                played = (long long)seek_ms * rate / 1000;
                g_elapsed_ms = seek_ms;
                eq_reset_state();
            }
        }

        if (g_state == AUDIO_PAUSED) { sceKernelDelayThread(12000); continue; }

        valid_frames = flac_decode(&buf, &spc);
        if (valid_frames <= 0) {
            if (flac_eof()) { g_finished = 1; break; }
            sceKernelDelayThread(2000);
            continue;
        }

        if (spc <= 0 || !buf) continue;
        rate = flac_sample_rate();
        if (rate <= 0) rate = 44100;
        g_sample_rate = flac_source_rate();
        g_bit_depth   = flac_bit_depth();

        dma_buf = out_buf[buf_idx];
        memcpy(dma_buf, buf, (size_t)FLAC_OUT_SPC * 2 * sizeof(short));
        apply_eq_pcm(dma_buf, valid_frames, rate);
        sceKernelDcacheWritebackRange(dma_buf, FLAC_OUT_SPC * 2 * sizeof(short));
        buf_idx ^= 1;

        analyze_pcm(dma_buf, valid_frames, &lpf, lpb);
        {
            int sr = src_ensure(FLAC_OUT_SPC, rate);
            if (sr < 0) { set_err(AERR_SRC, sr); sceKernelDelayThread(2000); continue; }
        }
        sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, dma_buf);

        played += valid_frames;
        g_elapsed_ms = (int)(played * 1000 / rate);
    }

    flac_close();
    g_state = AUDIO_STOPPED;
    g_level_q = 0; g_bass_q = 0;
    { int k; for (k = 0; k < AUDIO_BANDS; k++) g_band_q[k] = 0; }
}

static void play_m4a_file(const char *path, int total)
{
    float lpf = 0.0f;
    float lpb[BAND_LP] = {0};
    int rate, dur, rc;
    long long played = 0;

    /* Ensure PSP CPU runs at full 333 MHz during M4A/ALAC decoding */
    scePowerSetClockFrequency(333, 333, 166);

    rc = m4a_open(path);
    if (rc < 0) {
        int merr = m4a_last_open_error();
        if (merr == M4A_ERR_ALAC)
            set_err(AERR_ALAC, merr);
        else
            set_err(AERR_M4A, merr ? merr : rc);
        g_state = AUDIO_STOPPED;
        return;
    }

    rate = m4a_sample_rate();
    if (rate <= 0) rate = 44100;
    dur = m4a_duration_sec();

    g_codec_fmt    = m4a_is_alac() ? 3 : 2; /* 3 = ALAC, 2 = AAC/M4A */
    g_sample_rate  = m4a_source_rate();
    g_bit_depth    = m4a_bit_depth();
    g_bitrate_kbps = m4a_bitrate_kbps();
    g_channels     = m4a_channels();
    g_total_sec  = (total > 0) ? total : ((dur > 0) ? dur : 0);
    g_elapsed_ms = 0;
    g_finished   = 0;
    set_err(AERR_NONE, 0);
    eq_reset_state();
    g_state      = AUDIO_PLAYING;
    lock(); g_seek_req = 0; unlock();

    for (;;) {
        int req, do_seek, seek_ms;
        short *buf = NULL;
        int valid_frames, spc = 0;

        lock();
        req = g_req;
        if (req == REQ_STOP) { g_req = REQ_NONE; unlock(); break; }
        if (req == REQ_PLAY) { unlock(); break; }
        if (req == REQ_PAUSE)       { g_req = REQ_NONE; g_state = AUDIO_PAUSED; }
        else if (req == REQ_RESUME) { g_req = REQ_NONE; g_state = AUDIO_PLAYING; }
        do_seek = g_seek_req; seek_ms = g_seek_ms; g_seek_req = 0;
        unlock();

        if (do_seek) {
            if (m4a_seek_ms(seek_ms) >= 0) {
                played = (long long)seek_ms * rate / 1000;
                g_elapsed_ms = seek_ms;
                eq_reset_state();
            }
        }

        if (g_state == AUDIO_PAUSED) { sceKernelDelayThread(12000); continue; }

        valid_frames = m4a_decode(&buf, &spc);
        if (valid_frames <= 0) {
            if (m4a_eof()) { g_finished = 1; break; }
            sceKernelDelayThread(2000);
            continue;
        }

        if (spc <= 0 || !buf) continue;
        if (g_eq_preset != EQ_OFF) {
            apply_eq_pcm(buf, valid_frames, rate);
            sceKernelDcacheWritebackRange(buf, spc * 2 * sizeof(short));
        }
        analyze_pcm(buf, valid_frames, &lpf, lpb);
        {
            int sr = src_ensure(spc, rate);
            if (sr < 0) { set_err(AERR_SRC, sr); sceKernelDelayThread(2000); continue; }
        }
        sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, buf);

        played += valid_frames;
        g_elapsed_ms = (int)(played * 1000 / rate);
    }

    m4a_close();
    g_state = AUDIO_STOPPED;
    g_level_q = 0; g_bass_q = 0;
    { int k; for (k = 0; k < AUDIO_BANDS; k++) g_band_q[k] = 0; }
}

#define OPUS_OUT_SPC 1024

static void play_opus_file(const char *path, int total)
{
    static short __attribute__((aligned(64))) out_buf[2][OPUS_OUT_SPC * 2];
    int buf_idx = 0;
    float lpf = 0.0f;
    float lpb[BAND_LP] = {0};
    OggOpusFile *of;
    ogg_int64_t total_pcm;
    int err = 0, dur = 0, br, ch;
    long long played = 0;

    /* Ensure PSP CPU runs at full 333 MHz during Opus software decoding */
    scePowerSetClockFrequency(333, 333, 166);

    of = op_open_file(path, &err);
    if (!of) {
        set_err(AERR_OPUS, err);
        g_state = AUDIO_STOPPED;
        return;
    }

    total_pcm = op_pcm_total(of, -1);
    if (total_pcm > 0)
        dur = (int)(total_pcm / 48000);

    br = (int)op_bitrate(of, -1);
    if (br > 0) br /= 1000;
    else        br = 128;

    ch = op_channel_count(of, -1);

    g_codec_fmt    = 4; /* AFMT_OPUS */
    g_sample_rate  = 48000;
    g_bit_depth    = 16;
    g_bitrate_kbps = br;
    g_channels     = (ch == 1) ? 1 : 2;
    g_total_sec    = (total > 0) ? total : ((dur > 0) ? dur : 0);
    g_elapsed_ms   = 0;
    g_finished     = 0;
    set_err(AERR_NONE, 0);
    eq_reset_state();
    g_state        = AUDIO_PLAYING;
    lock(); g_seek_req = 0; unlock();

    for (;;) {
        int req, do_seek, seek_ms;
        short *dma_buf;
        int filled = 0, eof = 0;

        lock();
        req = g_req;
        if (req == REQ_STOP) { g_req = REQ_NONE; unlock(); break; }
        if (req == REQ_PLAY) { unlock(); break; }
        if (req == REQ_PAUSE)       { g_req = REQ_NONE; g_state = AUDIO_PAUSED; }
        else if (req == REQ_RESUME) { g_req = REQ_NONE; g_state = AUDIO_PLAYING; }
        do_seek = g_seek_req; seek_ms = g_seek_ms; g_seek_req = 0;
        unlock();

        if (do_seek) {
            ogg_int64_t target_pcm = (ogg_int64_t)seek_ms * 48;
            if (target_pcm < 0) target_pcm = 0;
            if (total_pcm > 0 && target_pcm > total_pcm) target_pcm = total_pcm;
            if (op_pcm_seek(of, target_pcm) == 0) {
                played = (long long)target_pcm;
                g_elapsed_ms = seek_ms;
                eq_reset_state();
            }
        }

        if (g_state == AUDIO_PAUSED) { sceKernelDelayThread(12000); continue; }

        dma_buf = out_buf[buf_idx];
        while (filled < OPUS_OUT_SPC) {
            int got = op_read_stereo(of, dma_buf + filled * 2, (OPUS_OUT_SPC - filled) * 2);
            if (got > 0) {
                filled += got;
            } else if (got == 0) {
                eof = 1;
                break;
            } else if (got == OP_HOLE) {
                continue;
            } else {
                eof = 1;
                break;
            }
        }

        if (filled <= 0) {
            if (eof) { g_finished = 1; break; }
            sceKernelDelayThread(2000);
            continue;
        }

        if (filled < OPUS_OUT_SPC)
            memset(dma_buf + filled * 2, 0, (size_t)(OPUS_OUT_SPC - filled) * 2 * sizeof(short));

        if (g_eq_preset != EQ_OFF)
            apply_eq_pcm(dma_buf, filled, 48000);
        sceKernelDcacheWritebackRange(dma_buf, OPUS_OUT_SPC * 2 * sizeof(short));
        buf_idx ^= 1;

        analyze_pcm(dma_buf, filled, &lpf, lpb);
        {
            int sr = src_ensure(OPUS_OUT_SPC, 48000);
            if (sr < 0) { set_err(AERR_SRC, sr); sceKernelDelayThread(2000); continue; }
        }
        sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, dma_buf);

        played += filled;
        g_elapsed_ms = (int)(played * 1000 / 48000);

        if (eof) { g_finished = 1; break; }
    }

    op_free(of);
    g_state = AUDIO_STOPPED;
    g_level_q = 0; g_bass_q = 0;
    { int k; for (k = 0; k < AUDIO_BANDS; k++) g_band_q[k] = 0; }
}

enum { AFMT_MP3 = 0, AFMT_FLAC = 1, AFMT_M4A = 2, AFMT_ALAC = 3, AFMT_OPUS = 4 };

static int detect_audio_format(const char *path)
{
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        unsigned char h[64];
        int rd = sceIoRead(fd, h, sizeof(h));
        if (rd >= 4 && h[0] == 'f' && h[1] == 'L' && h[2] == 'a' && h[3] == 'C') {
            sceIoClose(fd);
            return AFMT_FLAC;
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
                return AFMT_FLAC;
            }
        }
        if (rd >= 8 &&
            (memcmp(h + 4, "ftyp", 4) == 0 ||
             memcmp(h + 4, "moov", 4) == 0 ||
             memcmp(h + 4, "wide", 4) == 0 ||
             memcmp(h + 4, "free", 4) == 0 ||
             memcmp(h + 4, "skip", 4) == 0)) {
            sceIoClose(fd);
            return AFMT_M4A;
        }
        if (rd >= 36 && memcmp(h, "OggS", 4) == 0) {
            int seg = (int)h[26];
            int off = 27 + seg;
            if (off + 8 <= rd && memcmp(h + off, "OpusHead", 8) == 0) {
                sceIoClose(fd);
                return AFMT_OPUS;
            }
        }
        sceIoClose(fd);
    }

    if (flac_is_file(path))
        return AFMT_FLAC;
    if (m4a_is_file(path))
        return AFMT_M4A;
    if (opus_is_file(path))
        return AFMT_OPUS;
    return AFMT_MP3;
}

static void play_file(const char *path, int total)
{
    int fmt = detect_audio_format(path);
    g_codec_fmt = fmt;
    if (fmt == AFMT_FLAC)
        play_flac_file(path, total);
    else if (fmt == AFMT_M4A)
        play_m4a_file(path, total);
    else if (fmt == AFMT_OPUS)
        play_opus_file(path, total);
    else
        play_mp3_file(path, total);
}

static int audio_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    while (g_thread_run) {
        int req = REQ_NONE;
        char path[512];
        int total = 0;

        lock();
        if (g_req == REQ_PLAY) {
            req = REQ_PLAY;
            g_req = REQ_NONE;
            strncpy(path, g_req_path, sizeof(path) - 1);
            path[sizeof(path) - 1] = '\0';
            total = g_req_total;
        } else if (g_req == REQ_STOP) {
            g_req = REQ_NONE;
        }
        unlock();

        if (req == REQ_PLAY)
            play_file(path, total);
        else
            sceKernelDelayThread(15000);
    }
    return 0;
}

int audio_init(void)
{
    int r;

    sceUtilityLoadModule(PSP_MODULE_AV_MPEGBASE);
    sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC);
    sceUtilityLoadModule(PSP_MODULE_AV_MP3);

    r = sceMp3InitResource();
    if (r < 0) {

        sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC);
        r = sceMp3InitResource();
        if (r < 0) { set_err(AERR_RESRC, r); return -1; }
    }

    g_mp3buf = (unsigned char *)memalign(64, MP3_BUF_SIZE);
    g_pcmbuf = (unsigned char *)memalign(64, PCM_BUF_SIZE);
    if (!g_mp3buf || !g_pcmbuf) { set_err(AERR_ALLOC, 0); return -1; }

    g_lock = sceKernelCreateSema("audio_lock", 0, 1, 1, NULL);
    if (g_lock < 0) { set_err(AERR_THREAD, g_lock); return -1; }

    g_thread_run = 1;
    g_thread = sceKernelCreateThread("audio_thread", audio_thread,
                                     0x12, 0x20000, 0, NULL);
    if (g_thread < 0) { set_err(AERR_THREAD, g_thread); return -1; }
    sceKernelStartThread(g_thread, 0, NULL);
    return 0;
}

void audio_shutdown(void)
{
    lock(); g_req = REQ_STOP; unlock();
    g_thread_run = 0;
    if (g_thread >= 0) {
        sceKernelWaitThreadEnd(g_thread, NULL);
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
    }
    if (g_lock >= 0) { sceKernelDeleteSema(g_lock); g_lock = -1; }

    if (g_src_spc > 0) { sceAudioSRCChRelease(); g_src_spc = 0; g_src_rate = 0; }
    sceMp3TermResource();
    free(g_mp3buf); g_mp3buf = NULL;
    free(g_pcmbuf); g_pcmbuf = NULL;
}

void audio_play_file(const char *path, int total_sec)
{
    lock();
    g_req = REQ_PLAY;
    strncpy(g_req_path, path, sizeof(g_req_path) - 1);
    g_req_path[sizeof(g_req_path) - 1] = '\0';
    g_req_total = total_sec;
    g_finished = 0;
    unlock();
}

void audio_pause(void)
{
    lock();
    if (g_state == AUDIO_PLAYING) g_req = REQ_PAUSE;
    unlock();
}

void audio_resume(void)
{
    lock();
    if (g_state == AUDIO_PAUSED) g_req = REQ_RESUME;
    unlock();
}

void audio_toggle_pause(void)
{
    int st = g_state;
    if (st == AUDIO_PLAYING) audio_pause();
    else if (st == AUDIO_PAUSED) audio_resume();
}

void audio_stop(void)
{
    lock(); g_req = REQ_STOP; unlock();
}

void audio_seek(int target_ms)
{
    if (target_ms < 0) target_ms = 0;
    lock();
    if (g_state == AUDIO_PLAYING || g_state == AUDIO_PAUSED) {
        g_seek_ms  = target_ms;
        g_seek_req = 1;
    }
    unlock();
}

AudioState audio_state(void)   { return (AudioState)g_state; }
int audio_total_sec(void)      { return g_total_sec; }
int audio_elapsed_sec(void)    { return g_elapsed_ms / 1000; }
int audio_elapsed_ms(void)     { return g_elapsed_ms; }

float audio_progress(void)
{
    int tot = g_total_sec;
    if (tot <= 0) return 0.0f;
    {
        float p = (float)(g_elapsed_ms / 1000.0f) / (float)tot;
        if (p < 0) p = 0;
        if (p > 1) p = 1;
        return p;
    }
}

int  audio_finished(void)       { return g_finished; }
void audio_clear_finished(void) { g_finished = 0; }

float audio_level(void) { return g_level_q / 4096.0f; }
float audio_bass(void)  { return g_bass_q  / 4096.0f; }

int audio_bands(float *out, int n)
{
    int k;
    if (!out || n <= 0) return 0;
    if (n > AUDIO_BANDS) n = AUDIO_BANDS;
    for (k = 0; k < n; k++) out[k] = g_band_q[k] / 4096.0f;
    return n;
}

int audio_last_error(char *out, int n)
{
    int where = g_err_where;
    int code  = g_err_code;
    const char *label;

    if (!out || n <= 0) return 0;
    if (where == AERR_NONE) { out[0] = '\0'; return 0; }

    switch (where) {
        case AERR_OPEN:    label = "FILE OPEN FAILED";  break;
        case AERR_RESERVE: label = "MP3 HANDLE FAILED"; break;
        case AERR_INIT:    label = "MP3 NO FRAME SYNC"; break;
        case AERR_RESRC:   label = "CODEC INIT FAILED"; break;
        case AERR_ALLOC:   label = "OUT OF MEMORY";     break;
        case AERR_THREAD:  label = "AUDIO THREAD FAIL"; break;
        case AERR_SRC:     label = "AUDIO OUT FAILED";   break;
        case AERR_FLAC:    label = "FLAC DECODE FAIL";   break;
        case AERR_M4A:     label = "M4A DECODE FAIL";    break;
        case AERR_ALAC:    label = "ALAC NOT SUPPORTED"; break;
        case AERR_OPUS:    label = "OPUS DECODE FAIL";   break;
        default:           label = "AUDIO ERROR";        break;
    }
    if (code) snprintf(out, n, "%s (%08X)", label, (unsigned int)code);
    else      snprintf(out, n, "%s", label);
    return 1;
}

const char *audio_codec(void)
{
    int fmt = g_codec_fmt;
    if (fmt == AFMT_OPUS) return "OPUS";
    if (fmt == AFMT_ALAC) return "ALAC";
    if (fmt == AFMT_FLAC) return "FLAC";
    if (fmt == AFMT_M4A)  return "AAC";
    return "MP3";
}

int audio_sample_rate(void)
{
    int r = g_sample_rate;
    return (r > 0) ? r : 44100;
}

int audio_bit_depth(void)
{
    int b = g_bit_depth;
    return (b > 0) ? b : 16;
}

int audio_bitrate_kbps(void)
{
    int br = g_bitrate_kbps;
    return (br > 0) ? br : 320;
}

int audio_channels(void)
{
    int ch = g_channels;
    return (ch == 1) ? 1 : 2;
}

const char *audio_state_str(void)
{
    int st = g_state;
    if (st == AUDIO_PLAYING) return "playing";
    if (st == AUDIO_PAUSED)  return "paused";
    return "stopped";
}

int audio_battery_percent(void)
{
    static int64_t s_last_us = 0;
    static int     s_pct = 100;
    int64_t now = sceKernelGetSystemTimeWide();

    if (s_last_us == 0 || (now - s_last_us) >= 1000000) {
        int p = scePowerGetBatteryLifePercent();
        if (p < 0)   p = 100;
        if (p > 100) p = 100;
        s_pct = p;
        s_last_us = now;
    }
    return s_pct;
}

int audio_clock_localtime(int *hour, int *minute, int *second)
{
    static int64_t        s_last_us = 0;
    static ScePspDateTime s_dt;
    static int            s_ok = 0;
    int64_t now = sceKernelGetSystemTimeWide();

    if (!s_ok || (now - s_last_us) >= 500000) {
        if (sceRtcGetCurrentClockLocalTime(&s_dt) >= 0) {
            s_ok = 1;
            s_last_us = now;
        }
    }
    if (s_ok) {
        if (hour)   *hour   = (int)s_dt.hour;
        if (minute) *minute = (int)s_dt.minute;
        if (second) *second = (int)s_dt.second;
        return 1;
    }
    if (hour)   *hour   = 0;
    if (minute) *minute = 0;
    if (second) *second = 0;
    return 0;
}

void audio_clock_str(char *out, int outsz)
{
    int h = 0, m = 0;
    if (!out || outsz <= 0) return;
    audio_clock_localtime(&h, &m, NULL);
    snprintf(out, (size_t)outsz, "%02d:%02d", h, m);
}
