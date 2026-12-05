#ifndef OPUS_DEC_H
#define OPUS_DEC_H

#include "id3.h"

int opus_is_file(const char *path);
int opus_read_metadata(const char *path, ID3Tag *out, int *duration_sec);
int opus_read_album(const char *path, char *out, int outsz);
int opus_read_cover(const char *path, unsigned char **out_buf, unsigned long *out_len);

#endif
