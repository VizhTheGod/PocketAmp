#include <pspctrl.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "app.h"
#include "gfx.h"
#include "text.h"
#include "theme.h"
#include "widgets.h"
#include "glyphs.h"
#include "audio.h"
#include "viz.h"
#include "favorites.h"
#include "image.h"
#include "theme_json.h"
#include "config.h"

#define ANIM_DUR  0.45f
#define VIEW_ANIM_DUR 0.30f

#define ART_CX 240
#define ART_CY 117
#define ART_SZ (7 * GRID)

#define NP_MAIN_Y   GY(2)
#define NP_MAIN_H   (GY(11) - GY(2))

#if LYRICS_ENABLED

#define ART_CX_LEFT  (PAD + ART_SZ / 2)
#define LYR_X        (ART_CX_LEFT + ART_SZ / 2 + GRID)
#define LYR_PITCH    GRID
#define LYR_SPAN     3
#define LYR_ROW_MAX  2
#endif

#define SKIM_RATE     12.0f
#define SEEK_THROTTLE 0.30f
#define L_DOUBLE_S    0.50f

static float smoothstep01(float x)
{
    if (x < 0) x = 0;
    if (x > 1) x = 1;
    return x * x * (3.0f - 2.0f * x);
}

static void scrub_begin(int dir)
{
    if (g_app.scrub_dir == 0)
        g_app.scrub_ms = (float)(audio_elapsed_sec() * 1000);
    g_app.scrub_dir    = dir;
    g_app.scrub_seek_t = SEEK_THROTTLE;
}

static void scrub_end(void)
{
    if (g_app.scrub_dir == 0) return;
    g_app.scrub_dir = 0;
    audio_seek((int)g_app.scrub_ms);
}

static unsigned int fade(unsigned int col, float a)
{
    unsigned int al = (unsigned int)(((col >> 24) & 0xFFu) * a);
    return (col & 0x00FFFFFFu) | (al << 24);
}

#if LYRICS_ENABLED

static int lyr_wrap(const char *s, int maxw, char rows[LYR_ROW_MAX][128])
{
    int nr = 0;
    while (*s && nr < LYR_ROW_MAX) {
        while (*s == ' ') s++;
        if (!*s) break;

        if (nr == LYR_ROW_MAX - 1) {
            snprintf(rows[nr], sizeof(rows[nr]), "%s", s);
            nr++;
            break;
        }
        {
            char line[128];
            int  len = 0;
            line[0] = '\0';
            while (*s) {
                const char *we = s;
                char cand[160];
                int  wl;
                while (*we && *we != ' ') we++;
                wl = (int)(we - s);
                if (len) snprintf(cand, sizeof(cand), "%s %.*s", line, wl, s);
                else     snprintf(cand, sizeof(cand), "%.*s", wl, s);
                if (len > 0 && text_w(F_SM, cand) > maxw) break;
                snprintf(line, sizeof(line), "%s", cand);
                len = (int)strlen(line);
                s = we;
                while (*s == ' ') s++;
            }
            snprintf(rows[nr], sizeof(rows[nr]), "%s", line);
            nr++;
        }
    }
    if (nr == 0) { rows[0][0] = '\0'; nr = 1; }
    return nr;
}

static void lyr_put(int y, unsigned int col, const char *s, int maxw)
{
    if (y >= GY(2) + 2 && y + LYR_PITCH <= GY(11))
        text_put_clip(F_SM, LYR_X, y, col, s, maxw);
}

static void draw_lyrics_panel(float la)
{
    int panelw = (SCR_W - PAD) - LYR_X;
    int ms, active, i, k, ar, activeTop, belowY, aboveY;
    char rows[LYR_ROW_MAX][128];

    if (g_app.lyrics.count == 0) {
        text_put(F_SM, LYR_X, ART_CY - font_ch(F_SM) / 2,
                 fade(TH.ink_mute, la), "NO LYRICS");
        return;
    }

    ms     = (g_app.scrub_dir != 0) ? (int)g_app.scrub_ms : audio_elapsed_ms();
    active = lyrics_index_at(&g_app.lyrics, ms);

    ar = (active >= 0)
         ? lyr_wrap(g_app.lyrics.lines[active].text, panelw, rows) : 0;
    activeTop = ART_CY - (ar * LYR_PITCH) / 2;
    for (k = 0; k < ar; k++)
        lyr_put(activeTop + k * LYR_PITCH, fade(TH.accent, la), rows[k], panelw);

    belowY = activeTop + ar * LYR_PITCH;
    for (i = 1; i <= LYR_SPAN; i++) {
        int li = active + i, nr;
        if (li < 0 || li >= g_app.lyrics.count || belowY >= GY(11)) break;
        nr = lyr_wrap(g_app.lyrics.lines[li].text, panelw, rows);
        for (k = 0; k < nr; k++)
            lyr_put(belowY + k * LYR_PITCH,
                    fade(i == 1 ? TH.ink_dim : TH.ink_mute, la), rows[k], panelw);
        belowY += nr * LYR_PITCH;
    }

    aboveY = activeTop;
    for (i = 1; i <= LYR_SPAN; i++) {
        int li = active - i, nr;
        if (li < 0 || aboveY <= GY(2) + 2) break;
        nr = lyr_wrap(g_app.lyrics.lines[li].text, panelw, rows);
        aboveY -= nr * LYR_PITCH;
        for (k = 0; k < nr; k++)
            lyr_put(aboveY + k * LYR_PITCH,
                    fade(i == 1 ? TH.ink_dim : TH.ink_mute, la), rows[k], panelw);
    }
}
#endif

static void corner(int x, int y, int dx, int dy, unsigned int col)
{
    gfx_quad((float)x, (float)y, (float)(dx * 12), 2, col);
    gfx_quad((float)x, (float)y, 2, (float)(dy * 12), col);
}

static void draw_queue_overlay(const Record *r)
{
    const int ow = 360, oh = 204;
    const int ox = (SCR_W - ow) / 2;
    const int oy = (SCR_H - oh) / 2;
    const int hdr_h = 24;
    const int rows = 8;
    const int row_h = (oh - hdr_h - 8) / rows;
    int sel, top, i;
    char hdr[32];

    if (!r || r->track_count <= 0) return;

    sel = g_app.np_queue_sel;
    if (sel < 0) sel = 0;
    if (sel >= r->track_count) sel = r->track_count - 1;

    top = 0;
    if (r->track_count > rows) {
        top = sel - rows / 2;
        if (top < 0) top = 0;
        if (top + rows > r->track_count)
            top = r->track_count - rows;
    }

    gfx_quad(0, 0, SCR_W, SCR_H, RGBA(0, 0, 0, 145));
    gfx_quad((float)ox, (float)oy, (float)ow, (float)oh, TH.panel);
    gfx_rect_outline((float)ox, (float)oy, (float)ow, (float)oh, 1.0f, TH.rule);
    gfx_quad((float)ox, (float)oy, 3.0f, (float)oh, TH.accent);

    snprintf(hdr, sizeof(hdr), "TRACKS (%d/%d)", sel + 1, r->track_count);
    text_put(F_SM, ox + 12, oy + 4, TH.ink, hdr);
    text_put_right(F_SM, ox + ow - 10, oy + 4, TH.ink_dim, "X PLAY  O CLOSE");
    ui_rule(ox + 6, oy + hdr_h, ow - 12);

    gfx_clip(ox + 4, oy + hdr_h + 2, ow - 8, oh - hdr_h - 6);
    for (i = 0; i < rows; i++) {
        int idx = top + i;
        int ry = oy + hdr_h + 4 + i * row_h;
        int is_sel = (idx == sel);
        int is_play = (idx == g_app.np_index);
        const Track *tk;
        char nbuf[10], dbuf[12];
        unsigned int col, dcol;
        int fav, tx = ox + 36, dx_r = ox + ow - 26, tmax;

        if (idx >= r->track_count) break;
        tk = &r->tracks[idx];

        if (is_sel) {
            gfx_quad((float)(ox + 6), (float)ry, (float)(ow - 12), (float)(row_h - 1), TH.sel_fill);
            col  = TH.sel_ink;
            dcol = TH.sel_ink;
        } else {
            col  = is_play ? TH.accent : TH.ink;
            dcol = is_play ? TH.accent : TH.ink_dim;
        }

        if (is_play)
            text_put(F_SM, ox + 12, ry + 1, col, ">");
        else {
            snprintf(nbuf, sizeof(nbuf), "%02d", tk->track_no > 0 ? tk->track_no : idx + 1);
            text_put(F_SM, ox + 12, ry + 1, dcol, nbuf);
        }

        tmax = dx_r - 44 - tx;
        if (tmax > 16)
            text_put_clip(F_SM, tx, ry + 1, col, tk->title[0] ? tk->title : "Unknown", tmax);

        fmt_time(dbuf, sizeof(dbuf), tk->duration_sec);
        text_put_right(F_SM, dx_r, ry + 1, dcol, dbuf);

        fav = favorites_contains(tk->path);
        ui_star(ox + ow - 20, ry + 3, 11, fav ? (is_sel ? TH.sel_ink : TH.accent) : TH.ink_mute);
    }
    gfx_clip_reset();
}

void scr_nowplaying(void)
{
    Record *r = g_app.play_rec;
    Track *t;
    float dt = gfx_dt();
    float a, cx, cy, sz;
    int y0, half;
    const char *status;
    unsigned int status_col;
    char buf[40], el[12], to[12], times[28];
    AudioState st;
    int total_ms, can_scrub, disp_ms;
    float disp_prog;

    if (!r || g_app.np_index < 0 || g_app.np_index >= r->track_count) {
        g_app.screen = SCREEN_LIBRARY;
        return;
    }
    if (!r->meta_loaded) {
        int focus = g_app.np_queue_open ? g_app.np_queue_sel : g_app.np_index;
        int vtop = focus - 2;
        if (vtop < 0) vtop = 0;
        record_load_metadata_step(r, vtop, 8, 3);
    }
    t = &r->tracks[g_app.np_index];

    st       = audio_state();
    total_ms = audio_total_sec() * 1000;
    can_scrub = (total_ms > 0) &&
                (st == AUDIO_PLAYING || st == AUDIO_PAUSED);

    if (g_app.np_queue_open) {
        if (g_app.np_queue_sel < 0) g_app.np_queue_sel = 0;
        if (g_app.np_queue_sel >= r->track_count) g_app.np_queue_sel = r->track_count - 1;

        if (PRESSED(PSP_CTRL_CIRCLE)) {
            g_app.np_queue_open = 0;
        }
        if (PRESSED(PSP_CTRL_UP) && g_app.np_queue_sel > 0)
            g_app.np_queue_sel--;
        if (PRESSED(PSP_CTRL_DOWN) && g_app.np_queue_sel < r->track_count - 1)
            g_app.np_queue_sel++;
        if (PRESSED(PSP_CTRL_LEFT)) {
            g_app.np_queue_sel -= 5;
            if (g_app.np_queue_sel < 0) g_app.np_queue_sel = 0;
        }
        if (PRESSED(PSP_CTRL_RIGHT)) {
            g_app.np_queue_sel += 5;
            if (g_app.np_queue_sel >= r->track_count) g_app.np_queue_sel = r->track_count - 1;
        }
        if (PRESSED(PSP_CTRL_CROSS))
            start_play(g_app.np_queue_sel, 1, 0);
    } else {
        if (PRESSED(PSP_CTRL_CIRCLE)) { scrub_end(); g_app.screen = g_app.np_from; return; }

        if (PRESSED(PSP_CTRL_CROSS)) {
            if (g_app.scrub_dir != 0) scrub_end();
            else                      audio_toggle_pause();
        }

        if (can_scrub && PRESSED(PSP_CTRL_RIGHT)) scrub_begin(+1);
        if (can_scrub && PRESSED(PSP_CTRL_LEFT))  scrub_begin(-1);

        if (PRESSED(PSP_CTRL_UP) || PRESSED(PSP_CTRL_DOWN)) {
            char toast[48];
            audio_cycle_eq(PRESSED(PSP_CTRL_UP) ? +1 : -1);
            config_save();
            snprintf(toast, sizeof(toast), "SOUND: %s", audio_eq_name());
            theme_json_set_toast(toast, 0);
        }
    }

    if (HELD(PSP_CTRL_LTRIGGER) && HELD(PSP_CTRL_RTRIGGER) && PRESSED(PSP_CTRL_SELECT)) {
        theme_json_reload();
        config_save();
        return;
    }

    if (PRESSED(PSP_CTRL_SELECT)) {
        app_toggle_favorite(&r->tracks[g_app.np_index]);
        if (!g_app.play_rec) { scrub_end(); g_app.screen = SCREEN_LIBRARY; return; }
        r = g_app.play_rec;
        if (g_app.np_index >= r->track_count) g_app.np_index = r->track_count - 1;
        if (g_app.np_index < 0) g_app.np_index = 0;
        if (g_app.np_queue_sel >= r->track_count) g_app.np_queue_sel = r->track_count - 1;
        if (g_app.np_queue_sel < 0) g_app.np_queue_sel = 0;
    }

    if (PRESSED(PSP_CTRL_START))  { scrub_end(); audio_toggle_pause(); }

    if (PRESSED(PSP_CTRL_TRIANGLE)) {
        if (g_app.np_view == NP_VIEW_COVER) {
#if LYRICS_ENABLED
            g_app.np_view = NP_VIEW_LYRICS;
#elif VIZ_ENABLED
            g_app.np_view = NP_VIEW_VIZ;
#endif
        } else if (g_app.np_view == NP_VIEW_LYRICS) {
#if VIZ_ENABLED
            g_app.np_view = NP_VIEW_VIZ;
#else
            g_app.np_view = NP_VIEW_COVER;
#endif
        } else {
            g_app.np_view = NP_VIEW_COVER;
        }
    }

    if ((HELD(PSP_CTRL_LTRIGGER) && PRESSED(PSP_CTRL_SQUARE)) ||
        (HELD(PSP_CTRL_SQUARE)   && PRESSED(PSP_CTRL_LTRIGGER))) {
        g_app.shuffle = !g_app.shuffle;
        g_pressed &= ~(PSP_CTRL_SQUARE | PSP_CTRL_LTRIGGER);
        theme_json_set_toast(g_app.shuffle ? "SHUFFLE: ON" : "SHUFFLE: OFF", 0);
    }

    if ((HELD(PSP_CTRL_RTRIGGER) && PRESSED(PSP_CTRL_SQUARE)) ||
        (HELD(PSP_CTRL_SQUARE)   && PRESSED(PSP_CTRL_RTRIGGER))) {
        g_app.repeat_mode = (g_app.repeat_mode + 1) % 3;
        g_pressed &= ~(PSP_CTRL_SQUARE | PSP_CTRL_RTRIGGER);
        config_save();
        theme_json_set_toast(g_app.repeat_mode == REPEAT_ONE ? "REPEAT: ONE" :
                             g_app.repeat_mode == REPEAT_ALL ? "REPEAT: ALL" :
                                                               "REPEAT: OFF", 0);
    }

    if (PRESSED(PSP_CTRL_SQUARE) && !HELD(PSP_CTRL_LTRIGGER) && !HELD(PSP_CTRL_RTRIGGER)) {
        g_app.np_queue_open = !g_app.np_queue_open;
        if (g_app.np_queue_open) {
            g_app.np_queue_sel = g_app.np_index;
            scrub_end();
        }
    }

    if (PRESSED(PSP_CTRL_LTRIGGER) && !HELD(PSP_CTRL_SQUARE)) {
        int can_prev = g_app.shuffle ? (r->track_count > 1)
                     : (g_app.np_index > 0 || (g_app.repeat_mode == REPEAT_ALL && r->track_count > 1));
        if (can_prev && g_app.l_replay_t > 0.0f &&
            (g_app.time - g_app.l_replay_t) <= L_DOUBLE_S) {
            start_play(prev_track_index(g_app.np_index), 1, 0);
            g_app.l_replay_t = 0.0f;
        } else {
            start_play(g_app.np_index, 1, 0);
            g_app.l_replay_t = g_app.time;
        }
    }

    if (PRESSED(PSP_CTRL_RTRIGGER) && !HELD(PSP_CTRL_SQUARE)) {
        if (g_app.shuffle && r->track_count > 1)
            start_play(next_track_index(g_app.np_index), 1, 0);
        else if (g_app.np_index < r->track_count - 1)
            start_play(g_app.np_index + 1, 1, 0);
        else if (g_app.repeat_mode != REPEAT_OFF && r->track_count > 0)
            start_play(0, 1, 0);
    }

    if (can_scrub && !g_app.np_queue_open) {
        /* LEFT / RIGHT handled above when queue is closed */
    }

    if (g_app.scrub_dir != 0) {
        g_app.scrub_ms += (float)g_app.scrub_dir * SKIM_RATE * 1000.0f * dt;
        if (g_app.scrub_ms <= 0.0f) {
            g_app.scrub_ms = 0.0f; scrub_end();
        } else if (g_app.scrub_ms >= (float)total_ms) {
            g_app.scrub_ms = (float)total_ms; scrub_end();
        } else {
            g_app.scrub_seek_t += dt;
            if (g_app.scrub_seek_t >= SEEK_THROTTLE) {
                audio_seek((int)g_app.scrub_ms);
                g_app.scrub_seek_t = 0.0f;
            }
        }
    }

    t = &r->tracks[g_app.np_index];

    if (g_app.np_anim < 1.0f) {
        g_app.np_anim += dt / ANIM_DUR;
        if (g_app.np_anim > 1.0f) g_app.np_anim = 1.0f;
    }

    {
        float step = dt / VIEW_ANIM_DUR;
        float lt = (g_app.np_view == NP_VIEW_LYRICS) ? 1.0f : 0.0f;
        float vt = (g_app.np_view == NP_VIEW_VIZ)    ? 1.0f : 0.0f;
        if (g_app.lyrics_anim < lt) {
            g_app.lyrics_anim += step;
            if (g_app.lyrics_anim > lt) g_app.lyrics_anim = lt;
        } else if (g_app.lyrics_anim > lt) {
            g_app.lyrics_anim -= step;
            if (g_app.lyrics_anim < lt) g_app.lyrics_anim = lt;
        }
        if (g_app.viz_anim < vt) {
            g_app.viz_anim += step;
            if (g_app.viz_anim > vt) g_app.viz_anim = vt;
        } else if (g_app.viz_anim > vt) {
            g_app.viz_anim -= step;
            if (g_app.viz_anim < vt) g_app.viz_anim = vt;
        }
    }

    if (theme_json_has_nowplaying()) {
        theme_json_render_nowplaying(dt);
        if (g_app.np_queue_open && !theme_json_has_track_list())
            draw_queue_overlay(r);
        return;
    }

    if (g_app.scrub_dir > 0)      { status = "SKIM >>"; status_col = TH.accent; }
    else if (g_app.scrub_dir < 0) { status = "<< SKIM"; status_col = TH.accent; }
    else if (st == AUDIO_PAUSED)  { status = "PAUSED";  status_col = TH.accent; }
    else if (st == AUDIO_PLAYING) { status = "PLAYING"; status_col = TH.accent; }
    else                          { status = "STOPPED"; status_col = TH.ink_mute; }

    if (st == AUDIO_PLAYING && g_app.scrub_dir == 0) {
        float ph = 0.5f + 0.5f * sinf(g_app.time * 3.2f);
        unsigned int a = (unsigned int)((0.25f + 0.75f * ph) * 255.0f);
        status_col = (status_col & 0x00FFFFFFu) | (a << 24);
    }

    ui_statusbar("POCKETAMP", "NOW PLAYING");

    snprintf(buf, sizeof(buf), "TRK %02d/%02d", g_app.np_index + 1, r->track_count);
    text_put(F_SM, PAD, CONTENT_TOP, TH.ink_dim, buf);
    if (g_app.repeat_mode != REPEAT_OFF) {
        int rx = PAD + text_w(F_SM, buf) + 10;
        text_put(F_SM, rx, CONTENT_TOP, TH.accent,
                 g_app.repeat_mode == REPEAT_ONE ? "REP 1" : "REP");
    }
    text_put_right(F_SM, SCR_W - PAD, CONTENT_TOP, status_col, status);
    ui_rule(0, GY(2), SCR_W);

    {
        char err[48];
        if (audio_last_error(err, sizeof(err)))
            text_put(F_SM, PAD, GY(2) + 6, TH.accent, err);
    }

    {
        float la = smoothstep01(g_app.lyrics_anim);
        float va = smoothstep01(g_app.viz_anim);
        float coverA = 1.0f - va;

#if VIZ_ENABLED

        if (va > 0.001f)
            viz_render(0, NP_MAIN_Y, SCR_W, NP_MAIN_H, dt,
                       audio_level(), audio_bass(), va, g_app.viz_style);
#endif

        if (coverA > 0.001f) {
            float restcx = ART_CX;
            unsigned int cc = fade(TH.accent, coverA);
#if LYRICS_ENABLED
            restcx = ART_CX + (ART_CX_LEFT - ART_CX) * la;
#endif

            half = ART_SZ / 2 + 6;
            corner((int)restcx - half, ART_CY - half,  1,  1, cc);
            corner((int)restcx + half, ART_CY - half, -1,  1, cc);
            corner((int)restcx - half, ART_CY + half,  1, -1, cc);
            corner((int)restcx + half, ART_CY + half, -1, -1, cc);

            a  = smoothstep01(g_app.np_anim);
            cx = (SCR_W - 64.0f) + (restcx - (SCR_W - 64.0f)) * a;
            cy = 58.0f + (ART_CY - 58.0f) * a;
            sz = 64.0f + (ART_SZ - 64.0f) * a;

            if (g_app.play_tex) {
                if (image_dither())
                    gfx_blit_nn(g_app.play_tex, cx - sz * 0.5f, cy - sz * 0.5f, sz, sz,
                                fade(RGB(255, 255, 255), coverA));
                else
                    gfx_blit(g_app.play_tex, cx - sz * 0.5f, cy - sz * 0.5f, sz, sz,
                             fade(RGB(255, 255, 255), coverA));
            }

#if LYRICS_ENABLED
            if (la > 0.001f) draw_lyrics_panel(la * coverA);
#endif
        }
    }

    y0 = GY(11);
    ui_rule(0, y0, SCR_W);

    text_put_clip(F_LG, PAD, y0, TH.ink, t->title, SCR_W - 2 * PAD - 22);
    {
        int ss = 15;
        ui_star(SCR_W - PAD - ss, y0 + (font_ch(F_LG) - ss) / 2, ss,
                favorites_contains(t->path) ? TH.accent : TH.ink_mute);
    }

    if (g_app.scrub_dir != 0) {
        disp_ms   = (int)g_app.scrub_ms;
        disp_prog = (total_ms > 0) ? (float)disp_ms / (float)total_ms : 0.0f;
    } else {
        disp_ms   = audio_elapsed_sec() * 1000;
        disp_prog = audio_progress();
    }

    fmt_time(el, sizeof(el), disp_ms / 1000);
    fmt_time(to, sizeof(to), audio_total_sec());
    snprintf(times, sizeof(times), "%s / %s", el, to);
    text_put_clip(F_SM, PAD, y0 + 36, TH.accent,
                  t->artist[0] ? t->artist : r->artist, SCR_W - 2 * PAD - 110);
    text_put_right(F_SM, SCR_W - PAD, y0 + 36, TH.ink_dim, times);

    ui_meter(F_SM, PAD, y0 + 54, (SCR_W - 2 * PAD) / font_cw(F_SM),
             disp_prog, TH.accent, TH.meter_off);

    if (g_app.np_queue_open)
        draw_queue_overlay(r);
}
