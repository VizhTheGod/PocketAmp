#ifndef AUDIO_H
#define AUDIO_H

typedef enum {
    AUDIO_STOPPED = 0,
    AUDIO_PLAYING,
    AUDIO_PAUSED
} AudioState;

typedef enum {
    EQ_OFF = 0,
    EQ_HEAVY,
    EQ_POP,
    EQ_JAZZ,
    EQ_UNIQUE,
    EQ_MEGABASS,
    EQ_COUNT
} AudioEqPreset;

int  audio_init(void);
void audio_shutdown(void);

void        audio_set_eq(int preset);
int         audio_get_eq(void);
int         audio_cycle_eq(int dir);
const char *audio_eq_name(void);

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
