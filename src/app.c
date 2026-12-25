#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "image.h"
#include "id3.h"
#include "flac.h"
#include "m4a.h"
#include "opus.h"
#include "metacache.h"
#include "audio.h"
#include "viz.h"
#include "favorites.h"
#include "theme_json.h"
#include "scrobbler.h"

App g_app;
unsigned int g_pressed = 0;
unsigned int g_held = 0;

unsigned int str_hash(const char *s)
{
    unsigned int h = 2166136261u;
    while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; }
    return h;
}

void fmt_time(char *buf, int sz, int seconds)
{
    if (seconds < 0) seconds = 0;
    snprintf(buf, sz, "%d:%02d", seconds / 60, seconds % 60);
}

Record *lib_current_list(int *count)
{
    if (g_app.mode == MODE_ALBUMS) {
        if (count) *count = g_app.lib.album_count;
        return g_app.lib.albums;
    }
    if (g_app.mode == MODE_PLAYLISTS) {
        if (count) *count = g_app.lib.playlist_count;
        return g_app.lib.playlists;
    }
    if (count) *count = 0;
    return NULL;
}

static Texture *load_embedded_art(const char *path, int size)
{
    Texture *t = NULL;
    ID3Tag tag;
    int ok = id3_read(path, &tag) && tag.has_art && tag.art_len > 0;
    if (!ok && flac_is_file(path))
        ok = flac_read_metadata(path, &tag, NULL) && tag.has_art && tag.art_len > 0;
    if (!ok && m4a_is_file(path))
        ok = m4a_read_metadata(path, &tag, NULL) && tag.has_art && tag.art_len > 0;
    if (!ok && opus_is_file(path)) {
        unsigned char *obuf = NULL;
        unsigned long olen = 0;
        if (opus_read_cover(path, &obuf, &olen) && obuf && olen > 0) {
            t = image_load_cover_mem(obuf, olen, size);
            free(obuf);
            return t;
        }
    }

    if (ok) {
        SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
        if (fd >= 0) {
            unsigned char *b = (unsigned char *)malloc((size_t)tag.art_len);
            if (b) {
                if (sceIoLseek32(fd, tag.art_offset, PSP_SEEK_SET) >= 0 &&
                    sceIoRead(fd, b, (SceSize)tag.art_len) == tag.art_len)
                    t = image_load_cover_mem(b, (unsigned long)tag.art_len, size);
                free(b);
            }
            sceIoClose(fd);
        }
    }
    return t;
}

static Texture *load_cover_for_record_ex(Record *r, int size, int *is_placeholder)
{
    Texture *t = NULL;
    if (is_placeholder) *is_placeholder = 0;

    if (r->cover_path[0])
        t = image_load_cover_file(r->cover_path, size);

    if (!t && r->track_count > 0)
        t = load_embedded_art(r->tracks[0].path, size);

    if (!t) {
        if (is_placeholder) *is_placeholder = 1;
        t = image_make_placeholder(size, str_hash(r->name));
    }
    return t;
}

static Texture *load_cover_for_record(Record *r, int size)
{
    return load_cover_for_record_ex(r, size, NULL);
}

static Texture *load_cover_for_track_ex(const Track *t, int size, int *is_placeholder)
{
    Texture *tex = load_embedded_art(t->path, size);
    if (is_placeholder) *is_placeholder = 0;
    if (!tex) {
        if (is_placeholder) *is_placeholder = 1;
        tex = image_make_placeholder(size, str_hash(t->path));
    }
    return tex;
}

Texture *app_load_track_cover(const Track *t, int size)
{
    return t ? load_cover_for_track_ex(t, size, &g_app.play_tex_is_placeholder) : NULL;
}

void update_preview(void)
{
    int count = 0;
    Record *list = lib_current_list(&count);

    if (g_app.preview_for == g_app.lib_sel &&
        g_app.preview_mode == (int)g_app.mode && g_app.preview_tex)
        return;

    if (g_app.preview_tex) { tex_free(g_app.preview_tex); g_app.preview_tex = NULL; }

    if (list && count > 0 && g_app.lib_sel >= 0 && g_app.lib_sel < count)
        g_app.preview_tex = load_cover_for_record(&list[g_app.lib_sel], COVER_TEX);

    g_app.preview_for  = g_app.lib_sel;
    g_app.preview_mode = (int)g_app.mode;
}

Texture *app_load_cover(Record *r, int size)
{
    return r ? load_cover_for_record_ex(r, size, &g_app.play_tex_is_placeholder) : NULL;
}

Texture *app_active_cover_for_screen(int screen_id)
{
    if (screen_id == SCREEN_NOWPLAYING) {
        if (g_app.play_tex)      return g_app.play_tex;
        if (g_app.rec_thumb_tex) return g_app.rec_thumb_tex;
        return g_app.preview_tex;
    }
    if (screen_id == SCREEN_RECORD) {
        if (g_app.rec_thumb_tex) return g_app.rec_thumb_tex;
        if (g_app.play_tex)      return g_app.play_tex;
        return g_app.preview_tex;
    }
    {
        Texture *lib_tex = ui_library_active_cover();
        if (lib_tex)             return lib_tex;
        if (g_app.preview_tex)   return g_app.preview_tex;
        if (g_app.play_tex)      return g_app.play_tex;
        return g_app.rec_thumb_tex;
    }
}

void open_record_ptr(Record *r)
{
    if (!r) return;

    g_app.rec = r;
    record_load_metadata_cached(g_app.rec);
    g_app.rec_sel = 0;
    g_app.rec_top = 0;

    
    if (g_app.rec_thumb_tex) { tex_free(g_app.rec_thumb_tex); g_app.rec_thumb_tex = NULL; }
    g_app.rec_thumb_tex = load_cover_for_record(g_app.rec, REC_ART);

    g_app.screen = SCREEN_RECORD;
}

void open_record(int index)
{
    int count = 0;
    Record *list = lib_current_list(&count);
    if (!list || index < 0 || index >= count) return;
    open_record_ptr(&list[index]);
}

void go_library(void)
{
    metacache_save();
    if (g_app.rec_thumb_tex) { tex_free(g_app.rec_thumb_tex); g_app.rec_thumb_tex = NULL; }
    g_app.rec = NULL;
    g_app.screen = SCREEN_LIBRARY;

    g_app.preview_for = -1;
}

static int pl_index(Record *p, Record *base, int n)
{
    if (p && base && p >= base && p < base + n) return (int)(p - base);
    return -1;
}

static void fav_prepend(Library *lib)
{
    Record *old = lib->playlists;
    int n  = lib->playlist_count;
    int ri = pl_index(g_app.rec, old, n);
    int pi = pl_index(g_app.play_rec, old, n);
    Record *arr = (Record *)realloc(old, (size_t)(n + 1) * sizeof(Record));
    if (!arr) return;
    memmove(&arr[1], &arr[0], (size_t)n * sizeof(Record));
    favorites_fill_record(&arr[0]);
    lib->playlists = arr;
    lib->playlist_count = n + 1;
    lib->has_fav = 1;
    if (ri >= 0) g_app.rec      = &arr[ri + 1];
    if (pi >= 0) g_app.play_rec = &arr[pi + 1];
}

static void fav_remove(Library *lib)
{
    Record *old = lib->playlists;
    int n  = lib->playlist_count;
    int ri = pl_index(g_app.rec, old, n);
    int pi = pl_index(g_app.play_rec, old, n);
    Record *arr;
    if (n <= 0) return;
    free(old[0].tracks);
    memmove(&old[0], &old[1], (size_t)(n - 1) * sizeof(Record));
    arr = (Record *)realloc(old, (size_t)(n - 1 > 0 ? n - 1 : 1) * sizeof(Record));
    if (!arr) arr = old;
    lib->playlists = arr;
    lib->playlist_count = n - 1;
    lib->has_fav = 0;
    if (ri == 0)     g_app.rec = NULL;
    else if (ri > 0) g_app.rec = &arr[ri - 1];
    if (pi == 0)     g_app.play_rec = NULL;
    else if (pi > 0) g_app.play_rec = &arr[pi - 1];
}

static void fav_sync(Library *lib)
{
    int want = favorites_count() > 0;
    if (want && lib->has_fav) {
        free(lib->playlists[0].tracks);
        favorites_fill_record(&lib->playlists[0]);
    } else if (want && !lib->has_fav) {
        fav_prepend(lib);
    } else if (!want && lib->has_fav) {
        fav_remove(lib);
    }
}

void favorites_attach(Library *lib)
{
    if (favorites_count() > 0 && !lib->has_fav) fav_prepend(lib);
}

void app_toggle_favorite(const Track *t)
{
    if (!t) return;
    favorites_toggle(t);
    favorites_save();        
    fav_sync(&g_app.lib);
}

#if LYRICS_ENABLED

static void lrc_path_for(const char *mp3, char *out, int n)
{
    int len = (int)strlen(mp3), dot = len, i;
    for (i = len - 1; i >= 0; i--) {
        if (mp3[i] == '/' || mp3[i] == '\\') break;
        if (mp3[i] == '.') { dot = i; break; }
    }
    if (dot > n - 5) dot = n - 5;
    memcpy(out, mp3, (size_t)dot);
    out[dot]   = '.'; out[dot + 1] = 'l';
    out[dot + 2] = 'r'; out[dot + 3] = 'c';
    out[dot + 4] = '\0';
}
#endif

void start_play(int index, int go_nowplaying, int animate)
{
    Record *r = g_app.play_rec;
    if (!r || index < 0 || index >= r->track_count) return;

    g_app.np_index = index;
    g_app.scrub_dir = 0;
    scrobbler_on_track_start(&r->tracks[index], r);
    audio_play_file(r->tracks[index].path, r->tracks[index].duration_sec);

    /* Playlists show each song's own embedded art, so reload the cover per
       track. Albums share one cover, loaded once in play_record(). */
    if (r->is_playlist) {
        int saved_dith = image_dither();
        int saved_rad  = image_corner_radius();
        if (theme_json_is_active()) {
            image_set_dither(theme_json_np_dither());
            image_set_corner_radius(theme_json_np_radius());
        }
        if (g_app.play_tex) { tex_free(g_app.play_tex); g_app.play_tex = NULL; }
        g_app.play_tex = load_cover_for_track_ex(&r->tracks[index], COVER_TEX,
                                                 &g_app.play_tex_is_placeholder);
        image_set_corner_radius(saved_rad);
        image_set_dither(saved_dith);
    }

#if LYRICS_ENABLED
    {
        char lp[MAX_PATH_LEN];
        lrc_path_for(r->tracks[index].path, lp, sizeof(lp));
        lyrics_free(&g_app.lyrics);
        lyrics_load(&g_app.lyrics, lp);
    }
#endif

    if (go_nowplaying) {
        g_app.screen = SCREEN_NOWPLAYING;
        g_app.np_anim = animate ? 0.0f : 1.0f;

        if (animate) {
            g_app.np_view       = NP_VIEW_COVER;
            g_app.viz_style     = VIZ_STYLE_FIELD;
            g_app.lyrics_anim   = 0.0f;
            g_app.viz_anim      = 0.0f;
            g_app.np_queue_open = 0;
        }
    }
    if (!g_app.np_queue_open)
        g_app.np_queue_sel = index;
}

void play_record(Record *r, int index, int go_nowplaying, int animate)
{
    if (!r || index < 0 || index >= r->track_count) return;

    g_app.play_rec = r;

    if (!r->is_playlist) {
        int saved_dith = image_dither();
        int saved_rad  = image_corner_radius();
        if (theme_json_is_active()) {
            image_set_dither(theme_json_np_dither());
            image_set_corner_radius(theme_json_np_radius());
        }
        if (g_app.play_tex) { tex_free(g_app.play_tex); g_app.play_tex = NULL; }
        g_app.play_tex = load_cover_for_record_ex(r, COVER_TEX,
                                                  &g_app.play_tex_is_placeholder);
        image_set_corner_radius(saved_rad);
        image_set_dither(saved_dith);
    }

    if (go_nowplaying) g_app.np_from = g_app.screen;

    start_play(index, go_nowplaying, animate);
}

void goto_nowplaying(void)
{
    if (!playback_active()) return;
    g_app.np_from       = g_app.screen;
    g_app.screen        = SCREEN_NOWPLAYING;
    g_app.np_anim       = 1.0f;
    g_app.np_queue_open = 0;
    g_app.np_queue_sel  = g_app.np_index;
}

int playback_active(void)
{
    AudioState st;
    if (!g_app.play_rec) return 0;
    st = audio_state();
    return st == AUDIO_PLAYING || st == AUDIO_PAUSED;
}

int playback_paused(void)
{
    return audio_state() == AUDIO_PAUSED;
}

const char *playback_title(void)
{
    if (g_app.play_rec && g_app.np_index >= 0 &&
        g_app.np_index < g_app.play_rec->track_count)
        return g_app.play_rec->tracks[g_app.np_index].title;
    return "";
}

static unsigned int rng_state = 0;
static unsigned int rng_next(void)
{
    if (rng_state == 0)
        rng_state = (unsigned int)(g_app.time * 1000.0f) | 1u;
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static int    *shuf_order = NULL;
static int     shuf_cap   = 0;
static Record *shuf_rec   = NULL;
static int     shuf_n     = 0;
static int     shuf_pos   = 0;

static int shuffle_alloc(void)
{
    int n = g_app.play_rec ? g_app.play_rec->track_count : 0;
    shuf_rec = g_app.play_rec;
    if (n <= 0) { shuf_n = 0; return 0; }
    if (n > shuf_cap) {
        int *p = (int *)realloc(shuf_order, (size_t)n * sizeof(int));
        if (!p) { shuf_n = 0; return 0; }
        shuf_order = p; shuf_cap = n;
    }
    shuf_n = n;
    return n;
}

static void shuffle_fill(int n)
{
    int i;
    for (i = 0; i < n; i++) shuf_order[i] = i;
    for (i = n - 1; i > 0; i--) {
        int j = (int)(rng_next() % (unsigned int)(i + 1));
        int t = shuf_order[i]; shuf_order[i] = shuf_order[j]; shuf_order[j] = t;
    }
}

static void shuffle_build(int cur)
{
    int n = shuffle_alloc(), i;
    shuf_pos = 0;
    if (n <= 0) return;
    shuffle_fill(n);
    for (i = 0; i < n; i++) if (shuf_order[i] == cur) break;
    if (i < n) { int t = shuf_order[0]; shuf_order[0] = shuf_order[i]; shuf_order[i] = t; }
}

static void shuffle_newpass(int last)
{
    int n = shuffle_alloc();
    shuf_pos = 0;
    if (n <= 0) return;
    shuffle_fill(n);
    if (n > 1 && shuf_order[0] == last) {
        int j = 1 + (int)(rng_next() % (unsigned int)(n - 1));
        int t = shuf_order[0]; shuf_order[0] = shuf_order[j]; shuf_order[j] = t;
    }
}

static void shuffle_sync(int cur)
{
    int n = g_app.play_rec ? g_app.play_rec->track_count : 0;
    int i;
    if (shuf_rec != g_app.play_rec || shuf_n != n) { shuffle_build(cur); return; }
    if (shuf_pos < 0 || shuf_pos >= n || shuf_order[shuf_pos] != cur)
        for (i = 0; i < n; i++) if (shuf_order[i] == cur) { shuf_pos = i; break; }
}

int next_track_index(int cur)
{
    int n = g_app.play_rec ? g_app.play_rec->track_count : 0;
    if (n <= 0) return cur;
    if (!g_app.shuffle) {
        if (cur + 1 < n) return cur + 1;
        if (g_app.repeat_mode != REPEAT_OFF) return 0;
        return cur + 1;
    }
    if (n <= 1) return cur;

    shuffle_sync(cur);
    if (shuf_n <= 1)
        return (cur + 1 + (int)(rng_next() % (unsigned int)(n - 1))) % n;
    if (++shuf_pos >= shuf_n) {
        shuffle_newpass(cur);
        if (shuf_n <= 1)
            return (cur + 1 + (int)(rng_next() % (unsigned int)(n - 1))) % n;

    }
    return shuf_order[shuf_pos];
}

int prev_track_index(int cur)
{
    int n = g_app.play_rec ? g_app.play_rec->track_count : 0;
    if (n <= 0) return cur;
    if (!g_app.shuffle) {
        if (cur > 0) return cur - 1;
        if (g_app.repeat_mode == REPEAT_ALL) return n - 1;
        return 0;
    }
    if (n <= 1) return cur;

    shuffle_sync(cur);
    if (shuf_n <= 1) return cur > 0 ? cur - 1 : cur;
    if (shuf_pos > 0) shuf_pos--;
    return shuf_order[shuf_pos];
}

void handle_auto_advance(void)
{
    if (!audio_finished()) return;
    audio_clear_finished();
    scrobbler_on_track_finish();
    if (!g_app.play_rec || g_app.play_rec->track_count <= 0) return;

    if (g_app.repeat_mode == REPEAT_ONE) {
        start_play(g_app.np_index, 0, 0);
    } else if (g_app.shuffle && g_app.play_rec->track_count > 1) {
        start_play(next_track_index(g_app.np_index), 0, 0);
    } else if (g_app.np_index < g_app.play_rec->track_count - 1) {
        start_play(g_app.np_index + 1, 0, 0);
    } else if (g_app.repeat_mode == REPEAT_ALL) {
        start_play(0, 0, 0);
    }
}
