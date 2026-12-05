#include <pspiofilemgr.h>
#include <string.h>
#include <stdlib.h>

#include "metacache.h"

#define MC_MAGIC   0x434D5432u 
#define MC_VERSION 5u
#define MC_PATH    512
#define MC_STR     256
#define MC_MAX     8000
#define MC_FMAX    2000

typedef struct {
    char path[MC_PATH];
    unsigned int size;
    unsigned int mtime;
    char title[MC_STR];
    char artist[MC_STR];
    char album[MC_STR];
    int  track_no;
    int  year;
    int  duration_sec;
} McEntry;

typedef struct {
    char          dir_path[MC_PATH];
    unsigned int  folder_hash;
    unsigned int  track_count;
    unsigned char is_playlist;
} McFolder;

static McEntry  *g_ent    = NULL;
static int       g_count  = 0;
static int       g_cap    = 0;
static int      *g_hash   = NULL;
static int       g_hcap   = 0;

static McFolder *g_fent   = NULL;
static int       g_fcount = 0;
static int       g_fcap   = 0;
static int      *g_fhash  = NULL;
static int       g_fhcap  = 0;

static int       g_dirty  = 0;
static int       g_ready  = 0;
static char      g_file[256] = "ms0:/PSP/GAME/PocketAmp/meta.cache";

static void scopy(char *dst, int sz, const char *src)
{
    int i = 0;
    if (sz <= 0) return;
    while (src[i] && i < sz - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static unsigned int fnv_bytes(const void *p, int n)
{
    const unsigned char *b = (const unsigned char *)p;
    unsigned int h = 2166136261u;
    int i;
    for (i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

static unsigned int fnv_str(const char *s)
{
    unsigned int h = 2166136261u;
    while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; }
    return h;
}

static int stat_key(const char *path, unsigned int *size, unsigned int *mtime)
{
    SceIoStat st;
    if (sceIoGetstat(path, &st) < 0) return 0;
    *size  = (unsigned int)st.st_size;
    *mtime = fnv_bytes(&st.sce_st_mtime, (int)sizeof(st.sce_st_mtime));
    return 1;
}


static void hash_add(int idx)
{
    unsigned int h;
    if (!g_hash || g_hcap == 0) return;
    h = fnv_str(g_ent[idx].path) & (unsigned int)(g_hcap - 1);
    while (g_hash[h]) h = (h + 1) & (unsigned int)(g_hcap - 1);
    g_hash[h] = idx + 1;
}

static int hash_find(const char *path)
{
    unsigned int h;
    if (!g_hash || g_hcap == 0) return -1;
    h = fnv_str(path) & (unsigned int)(g_hcap - 1);
    while (g_hash[h]) {
        int idx = g_hash[h] - 1;
        if (strcmp(g_ent[idx].path, path) == 0) return idx;
        h = (h + 1) & (unsigned int)(g_hcap - 1);
    }
    return -1;
}

static void hash_rebuild(int newcap)
{
    int i;
    free(g_hash);
    g_hash = (int *)calloc((size_t)newcap, sizeof(int));
    g_hcap = g_hash ? newcap : 0;
    if (!g_hash) return;
    for (i = 0; i < g_count; i++) hash_add(i);
}

static int ensure_cap(void)
{
    if (g_count < g_cap) {
        if (g_hcap < (g_count + 1) * 2) {
            int hc = g_hcap ? g_hcap : 512;
            while (hc < (g_count + 1) * 2) hc <<= 1;
            hash_rebuild(hc);
        }
        return 1;
    }
    {
        int ncap = g_cap ? g_cap * 2 : 256;
        McEntry *n = (McEntry *)realloc(g_ent, (size_t)ncap * sizeof(McEntry));
        if (!n) return 0;
        g_ent = n; g_cap = ncap;
    }
    {
        int hc = g_hcap ? g_hcap : 512;
        while (hc < g_cap * 2) hc <<= 1;
        hash_rebuild(hc);
    }
    return 1;
}

static void fhash_add(int idx)
{
    unsigned int h;
    if (!g_fhash || g_fhcap == 0) return;
    h = fnv_str(g_fent[idx].dir_path) & (unsigned int)(g_fhcap - 1);
    while (g_fhash[h]) h = (h + 1) & (unsigned int)(g_fhcap - 1);
    g_fhash[h] = idx + 1;
}

static int fhash_find(const char *dir_path)
{
    unsigned int h;
    if (!g_fhash || g_fhcap == 0) return -1;
    h = fnv_str(dir_path) & (unsigned int)(g_fhcap - 1);
    while (g_fhash[h]) {
        int idx = g_fhash[h] - 1;
        if (strcmp(g_fent[idx].dir_path, dir_path) == 0) return idx;
        h = (h + 1) & (unsigned int)(g_fhcap - 1);
    }
    return -1;
}

static void fhash_rebuild(int newcap)
{
    int i;
    free(g_fhash);
    g_fhash = (int *)calloc((size_t)newcap, sizeof(int));
    g_fhcap = g_fhash ? newcap : 0;
    if (!g_fhash) return;
    for (i = 0; i < g_fcount; i++) fhash_add(i);
}

static int ensure_fcap(void)
{
    if (g_fcount < g_fcap) {
        if (g_fhcap < (g_fcount + 1) * 2) {
            int hc = g_fhcap ? g_fhcap : 128;
            while (hc < (g_fcount + 1) * 2) hc <<= 1;
            fhash_rebuild(hc);
        }
        return 1;
    }
    {
        int ncap = g_fcap ? g_fcap * 2 : 64;
        McFolder *n = (McFolder *)realloc(g_fent, (size_t)ncap * sizeof(McFolder));
        if (!n) return 0;
        g_fent = n; g_fcap = ncap;
    }
    {
        int hc = g_fhcap ? g_fhcap : 128;
        while (hc < g_fcap * 2) hc <<= 1;
        fhash_rebuild(hc);
    }
    return 1;
}

typedef struct { const unsigned char *b; long n, p; int ok; } Rd;

static unsigned int rd8(Rd *r)
{
    if (!r->ok || r->p + 1 > r->n) { r->ok = 0; return 0; }
    return (unsigned int)r->b[r->p++];
}

static unsigned int rd32(Rd *r)
{
    unsigned int v;
    if (!r->ok || r->p + 4 > r->n) { r->ok = 0; return 0; }
    v = (unsigned int)r->b[r->p] | ((unsigned int)r->b[r->p + 1] << 8) |
        ((unsigned int)r->b[r->p + 2] << 16) | ((unsigned int)r->b[r->p + 3] << 24);
    r->p += 4;
    return v;
}

static unsigned int rd16(Rd *r)
{
    unsigned int v;
    if (!r->ok || r->p + 2 > r->n) { r->ok = 0; return 0; }
    v = (unsigned int)r->b[r->p] | ((unsigned int)r->b[r->p + 1] << 8);
    r->p += 2;
    return v;
}

static void rdstr(Rd *r, char *out, int outsz)
{
    unsigned int len = rd16(r);
    unsigned int i;
    int cap;
    if (!r->ok || r->p + (long)len > r->n) { r->ok = 0; if (outsz) out[0] = '\0'; return; }
    for (i = 0; i < len && (int)i < outsz - 1; i++) out[i] = (char)r->b[r->p + i];
    cap = ((int)len < outsz - 1) ? (int)len : outsz - 1;
    out[cap] = '\0';
    r->p += len;
}

typedef struct { unsigned char *b; long n, cap; int ok; } Wr;

static void wneed(Wr *w, long extra)
{
    if (!w->ok) return;
    if (w->n + extra > w->cap) {
        long nc = w->cap ? w->cap * 2 : 8192;
        unsigned char *nb;
        while (nc < w->n + extra) nc *= 2;
        nb = (unsigned char *)realloc(w->b, (size_t)nc);
        if (!nb) { w->ok = 0; return; }
        w->b = nb; w->cap = nc;
    }
}

static void w32(Wr *w, unsigned int v)
{
    wneed(w, 4);
    if (!w->ok) return;
    w->b[w->n++] = (unsigned char)(v & 0xff);
    w->b[w->n++] = (unsigned char)((v >> 8) & 0xff);
    w->b[w->n++] = (unsigned char)((v >> 16) & 0xff);
    w->b[w->n++] = (unsigned char)((v >> 24) & 0xff);
}

static void w8(Wr *w, unsigned int v)
{
    wneed(w, 1);
    if (!w->ok) return;
    w->b[w->n++] = (unsigned char)(v & 0xff);
}

static void w16(Wr *w, unsigned int v)
{
    wneed(w, 2);
    if (!w->ok) return;
    w->b[w->n++] = (unsigned char)(v & 0xff);
    w->b[w->n++] = (unsigned char)((v >> 8) & 0xff);
}

static void wstr(Wr *w, const char *s)
{
    int len = (int)strlen(s);
    if (len > 0xffff) len = 0xffff;
    w16(w, (unsigned int)len);
    wneed(w, len);
    if (!w->ok) return;
    memcpy(w->b + w->n, s, (size_t)len);
    w->n += len;
}


void metacache_init(const char *eboot)
{
    const char *slash;
    int dirlen;
    if (!eboot || !eboot[0]) return;
    slash = strrchr(eboot, '/');
    if (!slash) return;
    dirlen = (int)(slash - eboot);
    if (dirlen <= 0 || dirlen > (int)sizeof(g_file) - 16) return;
    memcpy(g_file, eboot, (size_t)dirlen);
    strcpy(g_file + dirlen, "/meta.cache");
}

void metacache_load(void)
{
    SceIoStat st;
    SceUID fd;
    long fsize, got;
    unsigned char *buf;
    unsigned int magic, ver, cnt, i;
    Rd r;

    g_ready = 1;                     
    if (sceIoGetstat(g_file, &st) < 0) return;
    fsize = (long)st.st_size;
    if (fsize < 12) return;

    fd = sceIoOpen(g_file, PSP_O_RDONLY, 0777);
    if (fd < 0) return;
    buf = (unsigned char *)malloc((size_t)fsize);
    if (!buf) { sceIoClose(fd); return; }
    got = sceIoRead(fd, buf, fsize);
    sceIoClose(fd);
    if (got != fsize) { free(buf); return; }

    r.b = buf; r.n = fsize; r.p = 0; r.ok = 1;
    magic = rd32(&r); ver = rd32(&r); cnt = rd32(&r);
    if (!r.ok || magic != MC_MAGIC || ver != MC_VERSION || cnt > MC_MAX) {
        free(buf);
        return;
    }

    g_cap = (int)cnt < 256 ? 256 : (int)cnt;
    g_ent = (McEntry *)malloc((size_t)g_cap * sizeof(McEntry));
    if (!g_ent) { g_cap = 0; free(buf); return; }
    {
        int hc = 512;
        while (hc < g_cap * 2) hc <<= 1;
        g_hash = (int *)calloc((size_t)hc, sizeof(int));
        g_hcap = g_hash ? hc : 0;
    }

    for (i = 0; i < cnt && r.ok; i++) {
        char path[MC_PATH], ti[MC_STR], ar[MC_STR], al[MC_STR];
        unsigned int size, mtime;
        int tn, yr, du;
        McEntry *e;

        rdstr(&r, path, MC_PATH);
        size = rd32(&r); mtime = rd32(&r);
        rdstr(&r, ti, MC_STR); rdstr(&r, ar, MC_STR); rdstr(&r, al, MC_STR);
        tn = (int)rd32(&r); yr = (int)rd32(&r); du = (int)rd32(&r);
        if (!r.ok || !path[0]) continue;

        e = &g_ent[g_count];
        scopy(e->path, MC_PATH, path);
        e->size = size; e->mtime = mtime;
        scopy(e->title, MC_STR, ti);
        scopy(e->artist, MC_STR, ar);
        scopy(e->album, MC_STR, al);
        e->track_no = tn; e->year = yr; e->duration_sec = du;
        hash_add(g_count);
        g_count++;
    }

    if (r.ok && r.p + 4 <= r.n) {
        unsigned int fcnt = rd32(&r);
        if (r.ok && fcnt > 0 && fcnt <= MC_FMAX) {
            g_fcap = (int)fcnt < 64 ? 64 : (int)fcnt;
            g_fent = (McFolder *)malloc((size_t)g_fcap * sizeof(McFolder));
            if (g_fent) {
                int hc = 128;
                while (hc < g_fcap * 2) hc <<= 1;
                g_fhash = (int *)calloc((size_t)hc, sizeof(int));
                g_fhcap = g_fhash ? hc : 0;
                for (i = 0; i < fcnt && r.ok; i++) {
                    char dpath[MC_PATH];
                    unsigned int fhash, tcnt, ispl;
                    McFolder *fe;
                    rdstr(&r, dpath, MC_PATH);
                    fhash = rd32(&r);
                    tcnt  = rd32(&r);
                    ispl  = rd8(&r);
                    if (!r.ok || !dpath[0]) continue;
                    fe = &g_fent[g_fcount];
                    scopy(fe->dir_path, MC_PATH, dpath);
                    fe->folder_hash = fhash;
                    fe->track_count = tcnt;
                    fe->is_playlist = (unsigned char)(ispl ? 1 : 0);
                    fhash_add(g_fcount);
                    g_fcount++;
                }
            } else {
                g_fcap = 0;
            }
        }
    }

    free(buf);
    g_dirty = 0;
}

void metacache_save(void)
{
    Wr w;
    SceUID fd;
    int i;

    if (!g_ready || !g_dirty) return;

    w.b = NULL; w.n = 0; w.cap = 0; w.ok = 1;
    w32(&w, MC_MAGIC); w32(&w, MC_VERSION); w32(&w, (unsigned int)g_count);
    for (i = 0; i < g_count; i++) {
        wstr(&w, g_ent[i].path);
        w32(&w, g_ent[i].size);
        w32(&w, g_ent[i].mtime);
        wstr(&w, g_ent[i].title);
        wstr(&w, g_ent[i].artist);
        wstr(&w, g_ent[i].album);
        w32(&w, (unsigned int)g_ent[i].track_no);
        w32(&w, (unsigned int)g_ent[i].year);
        w32(&w, (unsigned int)g_ent[i].duration_sec);
    }
    w32(&w, (unsigned int)g_fcount);
    for (i = 0; i < g_fcount; i++) {
        wstr(&w, g_fent[i].dir_path);
        w32(&w, g_fent[i].folder_hash);
        w32(&w, g_fent[i].track_count);
        w8(&w, (unsigned int)g_fent[i].is_playlist);
    }
    if (!w.ok) { free(w.b); return; }

    fd = sceIoOpen(g_file, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, w.b, w.n);
        sceIoClose(fd);
        g_dirty = 0;
    }
    free(w.b);
}

void metacache_free(void)
{
    free(g_ent);   g_ent = NULL;   g_count = 0;  g_cap = 0;
    free(g_hash);  g_hash = NULL;  g_hcap = 0;
    free(g_fent);  g_fent = NULL;  g_fcount = 0; g_fcap = 0;
    free(g_fhash); g_fhash = NULL; g_fhcap = 0;
    g_dirty = 0;   g_ready = 0;
}

int metacache_get_stat(const char *path, unsigned int size, unsigned int mtime, TrackMeta *out)
{
    int idx;
    if (!g_ready || !path || !path[0] || !out) return 0;
    if (size == 0 && mtime == 0) {
        if (!stat_key(path, &size, &mtime)) return 0;
    }
    idx = hash_find(path);
    if (idx < 0) return 0;
    if (g_ent[idx].size != size || g_ent[idx].mtime != mtime) return 0;

    scopy(out->title,  (int)sizeof(out->title),  g_ent[idx].title);
    scopy(out->artist, (int)sizeof(out->artist), g_ent[idx].artist);
    scopy(out->album,  (int)sizeof(out->album),  g_ent[idx].album);
    out->track_no     = g_ent[idx].track_no;
    out->year         = g_ent[idx].year;
    out->duration_sec = g_ent[idx].duration_sec;
    return 1;
}

void metacache_put_stat(const char *path, unsigned int size, unsigned int mtime, const TrackMeta *in)
{
    int idx;
    if (!g_ready || !path || !path[0] || !in) return;
    if ((int)strlen(path) >= MC_PATH) return;
    if (size == 0 && mtime == 0) {
        if (!stat_key(path, &size, &mtime)) return;
    }

    idx = hash_find(path);
    if (idx < 0) {
        if (g_count >= MC_MAX) return;
        if (!ensure_cap()) return;
        idx = g_count++;
        scopy(g_ent[idx].path, MC_PATH, path);
        hash_add(idx);
    }
    g_ent[idx].size  = size;
    g_ent[idx].mtime = mtime;
    scopy(g_ent[idx].title,  MC_STR, in->title);
    scopy(g_ent[idx].artist, MC_STR, in->artist);
    scopy(g_ent[idx].album,  MC_STR, in->album);
    g_ent[idx].track_no     = in->track_no;
    g_ent[idx].year         = in->year;
    g_ent[idx].duration_sec = in->duration_sec;
    g_dirty = 1;
}

int metacache_get(const char *path, TrackMeta *out)
{
    return metacache_get_stat(path, 0, 0, out);
}

void metacache_put(const char *path, const TrackMeta *in)
{
    metacache_put_stat(path, 0, 0, in);
}

int metacache_folder_get(const char *dir_path, unsigned int folder_hash,
                         unsigned int track_count, int *out_is_playlist)
{
    int idx;
    if (!g_ready || !dir_path || !dir_path[0]) return 0;
    idx = fhash_find(dir_path);
    if (idx < 0) return 0;
    if (g_fent[idx].folder_hash != folder_hash ||
        g_fent[idx].track_count != track_count)
        return 0;
    if (out_is_playlist) *out_is_playlist = (int)g_fent[idx].is_playlist;
    return 1;
}

void metacache_folder_put(const char *dir_path, unsigned int folder_hash,
                          unsigned int track_count, int is_playlist)
{
    int idx;
    unsigned char pl = is_playlist ? 1 : 0;
    if (!g_ready || !dir_path || !dir_path[0]) return;
    if ((int)strlen(dir_path) >= MC_PATH) return;

    idx = fhash_find(dir_path);
    if (idx < 0) {
        if (g_fcount >= MC_FMAX) return;
        if (!ensure_fcap()) return;
        idx = g_fcount++;
        scopy(g_fent[idx].dir_path, MC_PATH, dir_path);
        fhash_add(idx);
    } else if (g_fent[idx].folder_hash == folder_hash &&
               g_fent[idx].track_count == track_count &&
               g_fent[idx].is_playlist == pl) {
        return;
    }
    g_fent[idx].folder_hash = folder_hash;
    g_fent[idx].track_count = track_count;
    g_fent[idx].is_playlist = pl;
    g_dirty = 1;
}
