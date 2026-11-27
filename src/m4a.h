#ifndef M4A_DEC_H
#define M4A_DEC_H

#include "id3.h"

/* AAC frame size: 1024 stereo 16-bit PCM frames per decoded AAC-LC block */
#define M4A_OUT_SPC 1024

/* Error codes for m4a_open() / m4a_last_open_error() */
#define M4A_ERR_NONE   0
#define M4A_ERR_IO    -1
#define M4A_ERR_PARSE -2
#define M4A_ERR_ALAC  -3
#define M4A_ERR_CODEC -4

int  m4a_is_file(const char *path);

int  m4a_open(const char *path);
void m4a_close(void);
int  m4a_last_open_error(void);

int  m4a_decode(short **out_buf, int *out_spc);
int  m4a_seek_ms(int target_ms);

int  m4a_sample_rate(void);
int  m4a_source_rate(void);
int  m4a_bit_depth(void);
int  m4a_channels(void);
int  m4a_is_alac(void);
int  m4a_bitrate_kbps(void);
int  m4a_duration_sec(void);
int  m4a_eof(void);

int  m4a_read_metadata(const char *path, ID3Tag *out, int *duration_sec);
int  m4a_read_album(const char *path, char *out, int outsz);
int  m4a_probe_duration_sec(const char *path);

#endif
