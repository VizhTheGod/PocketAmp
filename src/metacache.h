#ifndef METACACHE_H
#define METACACHE_H


typedef struct {
    char title[256];
    char artist[256];
    char album[256];
    int  track_no;
    int  year;
    int  duration_sec;
} TrackMeta;

void metacache_init(const char *eboot_argv0);
void metacache_load(void);
void metacache_save(void);
void metacache_free(void);

int  metacache_get(const char *path, TrackMeta *out);
void metacache_put(const char *path, const TrackMeta *in);

int  metacache_get_stat(const char *path, unsigned int size, unsigned int mtime, TrackMeta *out);
void metacache_put_stat(const char *path, unsigned int size, unsigned int mtime, const TrackMeta *in);

int  metacache_folder_get(const char *dir_path, unsigned int folder_hash,
                          unsigned int track_count, int *out_is_playlist);
void metacache_folder_put(const char *dir_path, unsigned int folder_hash,
                          unsigned int track_count, int is_playlist);

#endif
