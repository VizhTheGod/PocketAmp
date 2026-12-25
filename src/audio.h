#ifndef AUDIO_H
#define AUDIO_H

typedef enum {
    AUDIO_STOPPED = 0,
    AUDIO_PLAYING,
    AUDIO_PAUSED
} AudioState;

#define AUDIO_EQ_BANDS 10

typedef enum {
    EQ_OFF = 0,
    EQ_CUSTOM,
    EQ_HEAVY,
    EQ_POP,
    EQ_JAZZ,
    EQ_UNIQUE,
    EQ_MEGABASS,
    EQ_ROCK,
    EQ_COUNT
} AudioEqPreset;

int  audio_init(void);
void audio_shutdown(void);

void        audio_set_eq(int preset);
int         audio_get_eq(void);
int         audio_cycle_eq(int dir);
const char *audio_eq_name(void);
const char *audio_eq_preset_name(int preset);

int         audio_eq_get_preamp(void);
void        audio_eq_set_preamp(int db);
int         audio_eq_get_band(int band);
void        audio_eq_set_band(int band, int db);
void        audio_eq_get_effective(int *out_preamp_db, int out_bands[AUDIO_EQ_BANDS]);
void        audio_eq_set_custom_all(int preamp_db, const int bands[AUDIO_EQ_BANDS]);
void        audio_eq_reset_custom(void);
const char *audio_eq_band_label(int band);

void audio_play_file(const char *path, int total_sec);
void audio_pause(void);
void audio_resume(void);
void audio_toggle_pause(void);
void audio_stop(void);

void audio_seek(int target_ms);

AudioState audio_state(void);
int   audio_elapsed_sec(void);
int   audio_elapsed_ms(void);
int   audio_total_sec(void);
float audio_progress(void);

int   audio_finished(void);
void  audio_clear_finished(void);

float audio_level(void);
float audio_bass(void);

#define AUDIO_BANDS 16
int   audio_bands(float *out, int n);

int   audio_last_error(char *out, int n);

/* Track / hardware info getters for UI & JSON Custom Theme Engine */
const char *audio_codec(void);
int         audio_sample_rate(void);
int         audio_bit_depth(void);
int         audio_bitrate_kbps(void);
int         audio_channels(void);
const char *audio_state_str(void);
int         audio_battery_percent(void);
int         audio_clock_localtime(int *hour, int *minute, int *second);
void        audio_clock_str(char *out, int outsz);

#endif
