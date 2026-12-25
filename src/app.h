#ifndef APP_H
#define APP_H

#include "library.h"
#include "gfx.h"
#include "theme.h"
#include "lyrics.h"

#define COVER_TEX 176
#define REC_ART   72

typedef enum { SCREEN_LIBRARY = 0, SCREEN_RECORD, SCREEN_NOWPLAYING } Screen;
typedef enum { MODE_ALBUMS = 0, MODE_PLAYLISTS, MODE_TREES, MODE_COUNT } LibMode;

typedef enum { NP_VIEW_COVER = 0, NP_VIEW_LYRICS, NP_VIEW_VIZ } NpView;

typedef enum { LIBVIEW_LIST = 0, LIBVIEW_SHELF = 1 } LibView;
typedef enum { REPEAT_OFF = 0, REPEAT_ALL = 1, REPEAT_ONE = 2 } RepeatMode;

typedef struct {
    Library lib;
    Screen  screen;
    LibMode mode;

    int       lib_sel;
    int       lib_top;
    Texture  *preview_tex;
    int       preview_for;
    int       preview_mode;

    Record   *rec;
    int       rec_sel;
    int       rec_top;
    Texture  *rec_thumb_tex;

    Record   *play_rec;
    Texture  *play_tex;
    int       play_tex_is_placeholder;
    Screen    np_from;

    int       np_index;
    float     np_anim;
    int       scrub_dir;
    float     scrub_ms;
    float     scrub_seek_t;
    float     l_replay_t;

    int        tree_menu_open;
    int        tree_depth;
    FolderNode *tree_stack[MAX_TREE_DEPTH];
    int        tree_sel[MAX_TREE_DEPTH];

    int       shuffle;
    int       repeat_mode;

    NpView    np_view;
    int       viz_style;
    float     lyrics_anim;
    float     viz_anim;
    int       np_queue_open;
    int       np_queue_sel;
#if LYRICS_ENABLED

    Lyrics    lyrics;
#endif

    int       settings_open;
    float     settings_anim;
    int       settings_sel;
    int       settings_top;
    float     settings_scroll;
    int       theme_list_open;
    int       theme_list_sel;
    int       theme_list_top;
    int       wp_list_open;
    int       wp_list_sel;
    int       wp_list_top;

    int       controls_open;
    float     controls_anim;

    int       eq_edit_mode;
    int       eq_edit_col;
    float     eq_rep_t;
    int       eq_rep_dir;

    int       scrobble_enabled;

    float        time;
    unsigned int btn_prev;
} App;

extern App g_app;

extern unsigned int g_pressed;
extern unsigned int g_held;
#define PRESSED(b) ((g_pressed & (b)) != 0)
#define HELD(b)    ((g_held & (b)) != 0)

void scr_library(void);
void scr_record(void);
void scr_nowplaying(void);

void eq_focus_input(float dt);
void eq_focus_draw_overlay(void);

LibView libview_current(void);
void    libview_set(LibView v);

Record *lib_current_list(int *count);
void    update_preview(void);
Texture *ui_library_active_cover(void);
Texture *app_active_cover_for_screen(int screen_id);
Texture *app_load_cover(Record *r, int size);
Texture *app_load_track_cover(const Track *t, int size);
void    open_record(int index);
void    open_record_ptr(Record *r);
void    go_library(void);
void    favorites_attach(Library *lib);
void    app_toggle_favorite(const Track *t);
void    start_play(int index, int go_nowplaying, int animate);
void    play_record(Record *r, int index, int go_nowplaying, int animate);
void    goto_nowplaying(void);
int     playback_active(void);
int     playback_paused(void);
const char *playback_title(void);
int     next_track_index(int cur);
int     prev_track_index(int cur);
void    handle_auto_advance(void);
void    fmt_time(char *buf, int sz, int seconds);
unsigned int str_hash(const char *s);

#endif
