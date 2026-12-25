#include <pspiofilemgr.h>
#include <psprtc.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "scrobbler.h"
#include "audio.h"
#include "app.h"

/* Seconds between 0001-01-01 00:00:00 and 1970-01-01 00:00:00 (Unix epoch) */
#define PSP_RTC_EPOCH_DIFF_SEC 62135596800ULL

static char g_scrob_path[64] = "ms0:/.scrobbler.log";

typedef struct {
    int       active;
    int       scrobbled;
    char      artist[NAME_LEN];
    char      album[NAME_LEN];
    char      title[NAME_LEN];
    int       track_no;
    int       duration_sec;
    float     listened_sec;
    long long start_unix;
} ScrobSession;

static ScrobSession g_sess;

static long long scrob_unix_now(void)
{
    u64 tick = 0;
    ScePspDateTime dt;
    time_t t = 0;

    if (sceRtcGetCurrentTick(&tick) < 0)
        return 0;

    if (sceRtcSetTick(&dt, &tick) >= 0 && sceRtcGetTime_t(&dt, &t) >= 0 && t > 0)
        return (long long)t;

    {
        u64 sec = tick / 1000000ULL;
        if (sec > PSP_RTC_EPOCH_DIFF_SEC)
            return (long long)(sec - PSP_RTC_EPOCH_DIFF_SEC);
    }
    return 0;
}

static void sanitize_field(const char *src, char *dst, size_t dstsz)
{
    size_t i = 0;
    if (!dst || dstsz == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (*src && i + 1 < dstsz) {
        char c = *src++;
        if (c == '\t' || c == '\r' || c == '\n')
            c = ' ';
        dst[i++] = c;
    }
    dst[i] = '\0';
}

static void scrob_write_record(const ScrobSession *s)
{
    static const char k_header[] =
        "#AUDIOSCROBBLER/1.1\n"
        "#TZ/UNKNOWN\n"
        "#CLIENT/PocketAmp 1.2\n";
    char artist[NAME_LEN];
    char album[NAME_LEN];
    char title[NAME_LEN];
    char track_str[16];
    char line[1024];
    int exists = 0;
    int len;
    SceUID fd;

    if (!s || !s->title[0]) return;

    sanitize_field(s->artist, artist, sizeof(artist));
    sanitize_field(s->album,  album,  sizeof(album));
    sanitize_field(s->title,  title,  sizeof(title));

    if (s->track_no > 0)
        snprintf(track_str, sizeof(track_str), "%d", s->track_no);
    else
        track_str[0] = '\0';

    len = snprintf(line, sizeof(line), "%s\t%s\t%s\t%s\t%d\tL\t%lld\n",
                   artist, album, title, track_str,
                   s->duration_sec, s->start_unix);
    if (len <= 0) return;

    fd = sceIoOpen(g_scrob_path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
        sceIoClose(fd);
        exists = (sz > 0);
    }

    if (!exists) {
        fd = sceIoOpen(g_scrob_path,
                       PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (fd < 0) return;
        sceIoWrite(fd, k_header, (SceSize)(sizeof(k_header) - 1));
    } else {
        fd = sceIoOpen(g_scrob_path,
                       PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
        if (fd < 0) return;
    }

    sceIoWrite(fd, line, (SceSize)len);
    sceIoClose(fd);
}

static void scrob_try_commit(int is_finish)
{
    int dur;
    float listened;

    if (!g_sess.active || g_sess.scrobbled) return;
    if (!g_app.scrobble_enabled) {
        g_sess.active = 0;
        return;
    }

    dur = g_sess.duration_sec;
    if (dur <= 0) dur = audio_total_sec();
    g_sess.duration_sec = dur;

    listened = g_sess.listened_sec;
    if (is_finish && dur > 0 && listened < (float)dur * 0.5f) {
        /* If audio reached natural EOF, also consider elapsed time in case of short dt */
        float el = (float)audio_elapsed_sec();
        if (el > listened) listened = el;
    }

    if (dur >= 30 && (listened >= (float)dur * 0.5f || listened >= 240.0f)) {
        scrob_write_record(&g_sess);
        g_sess.scrobbled = 1;
    }
    g_sess.active = 0;
}

void scrobbler_init(const char *eboot_argv0)
{
    memset(&g_sess, 0, sizeof(g_sess));
    if (eboot_argv0 && strncasecmp(eboot_argv0, "ef0:", 4) == 0)
        strcpy(g_scrob_path, "ef0:/.scrobbler.log");
    else
        strcpy(g_scrob_path, "ms0:/.scrobbler.log");
}

void scrobbler_on_track_start(const Track *t, const Record *r)
{
    /* Evaluate previous track (e.g. user skipped after >= 50% or >= 240s) */
    scrob_try_commit(0);

    memset(&g_sess, 0, sizeof(g_sess));
    if (!t) return;

    if (t->artist[0])
        snprintf(g_sess.artist, sizeof(g_sess.artist), "%s", t->artist);
    else if (r && r->artist[0])
        snprintf(g_sess.artist, sizeof(g_sess.artist), "%s", r->artist);

    if (r && !r->is_playlist && r->name[0])
        snprintf(g_sess.album, sizeof(g_sess.album), "%s", r->name);

    if (t->title[0])
        snprintf(g_sess.title, sizeof(g_sess.title), "%s", t->title);

    g_sess.track_no     = t->track_no;
    g_sess.duration_sec = t->duration_sec;
    g_sess.listened_sec = 0.0f;
    g_sess.start_unix   = scrob_unix_now();
    g_sess.active       = 1;
    g_sess.scrobbled    = 0;
}

void scrobbler_update(float dt)
{
    if (!g_sess.active || g_sess.scrobbled) return;
    if (audio_state() == AUDIO_PLAYING) {
        if (dt > 0.5f) dt = 0.5f;
        if (dt > 0.0f) g_sess.listened_sec += dt;
        if (g_sess.duration_sec <= 0) {
            int tot = audio_total_sec();
            if (tot > 0) g_sess.duration_sec = tot;
        }
    }
}

void scrobbler_on_track_finish(void)
{
    scrob_try_commit(1);
}

void scrobbler_flush(void)
{
    scrob_try_commit(0);
}
