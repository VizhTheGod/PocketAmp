#ifndef FLAC_DEC_H
#define FLAC_DEC_H

#include "id3.h"

/* Streaming configuration:
 * - FLAC_PCM_BUF_FRAMES: 32768 stereo 16-bit frames = 128 KB ring buffer
 *   (within the 64 KB - 256 KB streaming buffer target; never loads full file).
 * - FLAC_OUT_SPC: 1024 stereo frames per sceAudioSRCOutputBlocking chunk.
 */
#define FLAC_OUT_SPC        1024
#define FLAC_PCM_BUF_FRAMES 32768

int  flac_is_file(const char *path);

int  flac_open(const char *path);
void flac_close(void);
int  flac_last_open_error(void);

int  flac_decode(short **out_buf, int *out_spc);
int  flac_seek_ms(int target_ms);

int  flac_sample_rate(void);
int  flac_source_rate(void);
int  flac_bit_depth(void);
int  flac_channels(void);
int  flac_bitrate_kbps(void);
int  flac_duration_sec(void);
int  flac_eof(void);

int  flac_read_metadata(const char *path, ID3Tag *out, int *duration_sec);
int  flac_read_album(const char *path, char *out, int outsz);
int  flac_probe_duration_sec(const char *path);

#endif
