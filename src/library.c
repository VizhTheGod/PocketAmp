#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "library.h"
#include "fatread.h"
#include "id3.h"
#include "mp3meta.h"
#include "metacache.h"
#include "flac.h"
#include "m4a.h"
#include "opus.h"

#define MAX_TRACKS_PER_RECORD 4000

typedef struct {
    char path[MAX_PATH_LEN];
    char name[NAME_LEN];
} SubDirEntry;

static void scopy(char *dst, int sz, const char *src)
{
    int i = 0;
    if (sz <= 0) return;
    while (src[i] && i < sz - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void path_join(char *out, int sz, const char *a, const char *b)
{
    int n = (int)strlen(a);
    if (n > 0 && a[n - 1] == '/')
        snprintf(out, sz, "%s%s", a, b);
    else
        snprintf(out, sz, "%s/%s", a, b);
}

static void base_name(char *out, int sz, const char *path)
{
    const char *s = strrchr(path, '/');
    s = s ? s + 1 : path;
    scopy(out, sz, s);
}

static void dir_of(char *out, int sz, const char *path)
{
    char *s;
    scopy(out, sz, path);
    s = strrchr(out, '/');
    if (s) *s = '\0';
    else out[0] = '\0';
}

static void strip_ext(char *s)
{
    char *d = strrchr(s, '.');
    if (d) *d = '\0';
}

static void filename_title(char *out, int sz, const char *name)
{
    int i;
    base_name(out, sz, name);
    strip_ext(out);
    for (i = 0; out[i]; i++)
        if (out[i] == '_') out[i] = ' ';
}

static int has_ext(const char *name, const char *ext)
{
    size_t n, e, i;
    if (!name || !ext) return 0;
    n = strlen(name);
    e = strlen(ext);
    while (n > 0 && (name[n - 1] == ' ' || name[n - 1] == '\r' || name[n - 1] == '\n'))
        n--;
    if (n < e + 1 || name[n - e - 1] != '.') return 0;
    for (i = 0; i < e; i++)
        if (tolower((unsigned char)name[n - e + i]) != tolower((unsigned char)ext[i]))
            return 0;
    return 1;
}

static int is_audio_file(const char *name)
{
    return has_ext(name, "mp3")  ||
           has_ext(name, "flac") || has_ext(name, "fla") ||
           has_ext(name, "m4a")  || has_ext(name, "m4b") ||
           has_ext(name, "aac")  ||
           has_ext(name, "opus") || has_ext(name, "opu");
}

static int is_playlist_file(const char *name)
{
    return has_ext(name, "m3u") || has_ext(name, "m3u8") || has_ext(name, "pls");
}

static int ci_starts(const char *s, const char *prefix)
{
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
        s++; prefix++;
    }
    return 1;
}

static int ci_cmp(const char *a, const char *b)
{
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d) return d;
        a++; b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int rec_cmp(const void *x, const void *y)
{
    return ci_cmp(((const Record *)x)->name, ((const Record *)y)->name);
}

static int node_cmp(const void *x, const void *y)
{
    return ci_cmp(((const FolderNode *)x)->name, ((const FolderNode *)y)->name);
}

static int is_hidden(const char *name)
{
    return !name || name[0] == '\0' || name[0] == '.';
}

static int track_cmp(const void *x, const void *y)
{
    const Track *a = (const Track *)x;
    const Track *b = (const Track *)y;
    int c = ci_cmp(a->title, b->title);
    return c ? c : ci_cmp(a->path, b->path);
}

static int entry_is_audio(const FatDirEntry *ent)
{
    if (ent->long_name[0]  && is_audio_file(ent->long_name))  return 1;
    if (ent->short_name[0] && is_audio_file(ent->short_name)) return 1;
    return 0;
}

static int entry_is_playlist(const FatDirEntry *ent)
{
    if (ent->long_name[0]  && is_playlist_file(ent->long_name))  return 1;
    if (ent->short_name[0] && is_playlist_file(ent->short_name)) return 1;
    return 0;
}

static Record *push_record(Record **arr, int *count)
{
    Record *n = (Record *)realloc(*arr, (size_t)(*count + 1) * sizeof(Record));
    Record *r;
    if (!n) return NULL;
    *arr = n;
    r = &n[*count];
    memset(r, 0, sizeof(Record));
    (*count)++;
    return r;
}

static Track *push_track(Record *r)
{
    if (r->track_count >= MAX_TRACKS_PER_RECORD) return NULL;
    if (r->track_count >= r->track_cap) {
        int ncap = r->track_cap ? r->track_cap * 2 : 16;
        Track *n;
        if (ncap > MAX_TRACKS_PER_RECORD) ncap = MAX_TRACKS_PER_RECORD;
        n = (Track *)realloc(r->tracks, (size_t)ncap * sizeof(Track));
        if (!n) return NULL;
        r->tracks = n;
        r->track_cap = ncap;
    }
    memset(&r->tracks[r->track_count], 0, sizeof(Track));
    return &r->tracks[r->track_count++];
}

static FolderNode *push_node(FolderNode **arr, int *count)
{
    FolderNode *n = (FolderNode *)realloc(*arr, (size_t)(*count + 1) * sizeof(FolderNode));
    FolderNode *r;
    if (!n) return NULL;
    *arr = n;
    r = &n[*count];
    memset(r, 0, sizeof(FolderNode));
    (*count)++;
    return r;
}

static int cover_rank(const char *name)
{
    if (is_hidden(name)) return -1;
    if (!has_ext(name, "jpg") && !has_ext(name, "jpeg") && !has_ext(name, "png"))
        return -1;
    if (ci_starts(name, "cover"))    return 3;
    if (ci_starts(name, "folder"))   return 2;
    if (ci_starts(name, "front") || ci_starts(name, "albumart")) return 1;
    return 0;
}

static void find_cover_in_dir(const char *dir, char *out, int outsz)
{
    FatDir d;
    FatDirEntry ent;
    int best = -1;

    out[0] = '\0';
    if (fatdir_open(&d, dir) < 0) return;
    while (fatdir_read(&d, &ent)) {
        if (!is_hidden(ent.long_name) && !is_hidden(ent.short_name) && !ent.is_dir) {
            int r = cover_rank(ent.long_name);
            if (r > best) {
                best = r;
                scopy(out, outsz, ent.short_path);
            }
        }
    }
    fatdir_close(&d);
}

static int has_album_path(const Library *lib, const char *path)
{
    int i;
    for (i = 0; i < lib->album_count; i++) {
        if (ci_cmp(lib->albums[i].path, path) == 0)
            return 1;
    }
    return 0;
}

static unsigned int fnv_u32(unsigned int h, unsigned int v)
{
    h ^= (v & 0xFFu);         h *= 16777619u;
    h ^= ((v >> 8) & 0xFFu);  h *= 16777619u;
    h ^= ((v >> 16) & 0xFFu); h *= 16777619u;
    h ^= ((v >> 24) & 0xFFu); h *= 16777619u;
    return h;
}

static unsigned int compute_folder_hash(const Record *r)
{
    unsigned int h = 2166136261u;
    int i;
    if (!r) return h;
    for (i = 0; i < r->track_count; i++) {
        const char *p = r->tracks[i].path;
        while (*p) { h ^= (unsigned char)*p++; h *= 16777619u; }
        h ^= 0xFFu; h *= 16777619u;
        h = fnv_u32(h, r->tracks[i].filesize);
        h = fnv_u32(h, r->tracks[i].mtime_sig);
    }
    return h;
}

#define CLASSIFY_PROBE_MAX 16
static int record_is_mixed_album(const Record *r)
{
    char first[NAME_LEN];
    int have_first = 0;
    int i;
    int n = r->track_count;
    if (n > CLASSIFY_PROBE_MAX) n = CLASSIFY_PROBE_MAX;

    for (i = 0; i < n; i++) {
        const Track *t = &r->tracks[i];
        TrackMeta m;
        char album[NAME_LEN];
        album[0] = '\0';
        if (metacache_get_stat(t->path, t->filesize, t->mtime_sig, &m)) {
            scopy(album, sizeof(album), m.album);
        } else {
            id3_read_album(t->path, album, sizeof(album));
        }
        if (album[0]) {
            if (!have_first) { scopy(first, sizeof(first), album); have_first = 1; }
            else if (ci_cmp(first, album) != 0) return 1;
        }
    }
    return 0;
}

static int classify_record(const Record *r)
{
    unsigned int fhash;
    int cached = 0;
    int mixed;
    if (!r || r->track_count <= 0) return 0;
    fhash = compute_folder_hash(r);
    if (metacache_folder_get(r->path, fhash, (unsigned int)r->track_count, &cached))
        return cached;
    mixed = record_is_mixed_album(r);
    metacache_folder_put(r->path, fhash, (unsigned int)r->track_count, mixed);
    return mixed;
}

/* Places a folder Record into lib->albums so it is ALWAYS visible in the
 * main ALBUMS tab (even if its tracks have mixed ALBUM tags). Sets is_playlist
 * when mixed so Now Playing reloads per-track embedded cover art. */
static void place_album_record(Library *lib, Record *tmp)
{
    Record *dst;
    int mixed;

    if (has_album_path(lib, tmp->path)) {
        free(tmp->tracks);
        tmp->tracks = NULL;
        tmp->track_cap = 0;
        return;
    }
    mixed = classify_record(tmp);
    dst = push_record(&lib->albums, &lib->album_count);
    if (!dst) {
        free(tmp->tracks);
        tmp->tracks = NULL;
        tmp->track_cap = 0;
        return;
    }
    *dst = *tmp;
    dst->is_playlist = mixed;
}

/* Clones a Record (with an independent copy of tracks) into lib->albums so
 * nested album folders in TREES also show up in the main ALBUMS view. */
static void clone_record_to_albums(Library *lib, const Record *src)
{
    Record *dst;
    Track *tracks_copy;
    if (!src || src->track_count <= 0) return;
    if (has_album_path(lib, src->path)) return;

    tracks_copy = (Track *)malloc((size_t)src->track_count * sizeof(Track));
    if (!tracks_copy) return;
    memcpy(tracks_copy, src->tracks, (size_t)src->track_count * sizeof(Track));

    dst = push_record(&lib->albums, &lib->album_count);
    if (!dst) {
        free(tracks_copy);
        return;
    }
    *dst = *src;
    dst->tracks    = tracks_copy;
    dst->track_cap = src->track_count;
}

static void place_playlist_record(Library *lib, Record *tmp)
{
    Record *dst = push_record(&lib->playlists, &lib->playlist_count);
    if (!dst) {
        free(tmp->tracks);
        tmp->tracks = NULL;
        return;
    }
    *dst = *tmp;
    dst->is_playlist = 1;
}

static void scan_album(Record *r, const char *dir, const char *display_name, int *out_has_subdirs)
{
    FatDir d;
    FatDirEntry ent;
    int best_cover = -1;

    if (out_has_subdirs) *out_has_subdirs = 0;
    scopy(r->name, NAME_LEN, display_name);
    scopy(r->path, MAX_PATH_LEN, dir);
    r->is_playlist = 0;
    r->cover_path[0] = '\0';

    if (fatdir_open(&d, dir) < 0) return;
    while (fatdir_read(&d, &ent)) {
        if (is_hidden(ent.long_name) || is_hidden(ent.short_name))
            continue;
        if (ent.is_dir) {
            if (out_has_subdirs) *out_has_subdirs = 1;
        } else if (entry_is_audio(&ent)) {
            Track *t = push_track(r);
            if (t) {
                scopy(t->path, MAX_PATH_LEN, ent.short_path);
                filename_title(t->title, NAME_LEN, ent.long_name);
                t->filesize  = ent.filesize;
                t->mtime_sig = ent.mtime_sig;
                t->meta_ok   = 0;
            }
        } else {
            int cr = cover_rank(ent.long_name);
            if (cr > best_cover) {
                best_cover = cr;
                scopy(r->cover_path, MAX_PATH_LEN, ent.short_path);
            }
        }
    }
    fatdir_close(&d);

    if (r->track_count > 1)
        qsort(r->tracks, (size_t)r->track_count, sizeof(Track), track_cmp);
}

static int scan_folder_tree(Library *lib, FolderNode *node, const char *dir,
                            const char *name, int depth)
{
    FatDir d;
    FatDirEntry ent;
    Record *rec = NULL;
    char cover[MAX_PATH_LEN];
    int  best_cover = -1;
    SubDirEntry *subdirs = NULL;
    int  nsub = 0;
    int  i;

    scopy(node->name, NAME_LEN, name);
    scopy(node->path, MAX_PATH_LEN, dir);
    node->children = NULL;
    node->child_count = 0;
    node->record = NULL;

    if (fatdir_open(&d, dir) < 0) return 0;

    cover[0] = '\0';
    while (fatdir_read(&d, &ent)) {
        if (is_hidden(ent.long_name) || is_hidden(ent.short_name))
            continue;
        if (ent.is_dir) {
            SubDirEntry *n2 = (SubDirEntry *)realloc(subdirs, (size_t)(nsub + 1) * sizeof(SubDirEntry));
            if (n2) {
                subdirs = n2;
                scopy(subdirs[nsub].path, MAX_PATH_LEN, ent.short_path);
                scopy(subdirs[nsub].name, NAME_LEN, ent.long_name);
                nsub++;
            }
        } else if (entry_is_audio(&ent)) {
            if (!rec) {
                rec = (Record *)calloc(1, sizeof(Record));
                if (rec) {
                    scopy(rec->name, NAME_LEN, name);
                    scopy(rec->path, MAX_PATH_LEN, dir);
                }
            }
            if (rec) {
                Track *t = push_track(rec);
                if (t) {
                    scopy(t->path, MAX_PATH_LEN, ent.short_path);
                    filename_title(t->title, NAME_LEN, ent.long_name);
                    t->filesize  = ent.filesize;
                    t->mtime_sig = ent.mtime_sig;
                    t->meta_ok   = 0;
                }
            }
        } else {
            int cr = cover_rank(ent.long_name);
            if (cr > best_cover) {
                best_cover = cr;
                scopy(cover, MAX_PATH_LEN, ent.short_path);
            }
        }
    }
    fatdir_close(&d);

    if (rec && rec->track_count > 0) {
        scopy(rec->cover_path, MAX_PATH_LEN, cover);
        if (rec->track_count > 1)
            qsort(rec->tracks, (size_t)rec->track_count, sizeof(Track), track_cmp);
        rec->is_playlist = classify_record(rec);
        node->record = rec;
        /* Also surface nested album folders in the main ALBUMS view */
        if (lib && depth > 0)
            clone_record_to_albums(lib, rec);
    } else if (rec) {
        free(rec->tracks);
        free(rec);
        rec = NULL;
    }

    if (depth + 1 < MAX_TREE_DEPTH) {
        for (i = 0; i < nsub; i++) {
            FolderNode *child = push_node(&node->children, &node->child_count);
            if (!child) break;
            if (!scan_folder_tree(lib, child, subdirs[i].path, subdirs[i].name, depth + 1)) {
                free(child->children);
                node->child_count--;
            }
        }
    }
    free(subdirs);

    if (node->child_count > 1)
        qsort(node->children, (size_t)node->child_count, sizeof(FolderNode), node_cmp);

    return (node->record != NULL) || (node->child_count > 0);
}

static void normalize_slashes(char *s)
{
    for (; *s; s++) if (*s == '\\') *s = '/';
}

static int looks_absolute(const char *p)
{
    if (p[0] == '/') return 1;
    if (p[0] && p[1] == ':') return 1;
    if (strstr(p, ":/")) return 1;
    return 0;
}

static int file_exists(const char *path)
{
    SceIoStat st;
    return sceIoGetstat(path, &st) >= 0;
}

static int find_by_basename(const char *dir, const char *want,
                            char *out, int outsz, int *budget)
{
    FatDir d;
    FatDirEntry ent;
    int found = 0;

    if (fatdir_open(&d, dir) < 0) return 0;
    while (!found && *budget > 0 && fatdir_read(&d, &ent)) {
        if (!is_hidden(ent.long_name) && !is_hidden(ent.short_name)) {
            (*budget)--;
            if (ent.is_dir) {
                if (find_by_basename(ent.short_path, want, out, outsz, budget))
                    found = 1;
            } else if (ci_cmp(ent.long_name, want) == 0 ||
                       ci_cmp(ent.short_name, want) == 0) {
                scopy(out, outsz, ent.short_path);
                found = 1;
            }
        }
    }
    fatdir_close(&d);
    return found;
}

static void add_playlist_track(Record *r, const char *base_dir,
                               const char *raw, const char *title)
{
    char line[MAX_PATH_LEN];
    Track *t;
    scopy(line, sizeof(line), raw);
    normalize_slashes(line);

    {
        char *s = line;
        char *e;
        while (*s == ' ' || *s == '\t') s++;
        if (s != line) memmove(line, s, strlen(s) + 1);
        e = line + strlen(line);
        while (e > line && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
            *--e = '\0';
    }
    if (!line[0]) return;

    t = push_track(r);
    if (!t) return;
    if (looks_absolute(line)) scopy(t->path, MAX_PATH_LEN, line);
    else path_join(t->path, MAX_PATH_LEN, base_dir, line);

    if (!file_exists(t->path)) {
        char want[NAME_LEN];
        char cand[MAX_PATH_LEN];
        base_name(want, sizeof(want), line);
        path_join(cand, sizeof(cand), base_dir, want);
        if (file_exists(cand)) {
            scopy(t->path, MAX_PATH_LEN, cand);
        } else {
            int budget = 3000;
            if (find_by_basename(base_dir, want, cand, sizeof(cand), &budget))
                scopy(t->path, MAX_PATH_LEN, cand);
        }
    }

    if (title && title[0]) scopy(t->title, NAME_LEN, title);
    else filename_title(t->title, NAME_LEN, line);
}

static void scan_playlist(Record *r, const char *plpath, const char *display_name)
{
    char dir[MAX_PATH_LEN];
    char line[1024];
    char pend_title[NAME_LEN];
    FILE *f;
    int is_pls;

    base_name(r->name, NAME_LEN, display_name ? display_name : plpath);
    strip_ext(r->name);
    scopy(r->path, MAX_PATH_LEN, plpath);
    r->is_playlist = 1;
    pend_title[0] = '\0';

    dir_of(dir, sizeof(dir), plpath);
    is_pls = (display_name && has_ext(display_name, "pls")) || has_ext(plpath, "pls");

    f = fopen(plpath, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';

        {
            unsigned char *u = (unsigned char *)line;
            if (u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF)
                memmove(line, line + 3, strlen(line + 3) + 1);
        }

        if (is_pls) {
            if (ci_starts(line, "File")) {
                char *eq = strchr(line, '=');
                if (eq) add_playlist_track(r, dir, eq + 1, NULL);
            } else if (ci_starts(line, "Title")) {
                char *eq = strchr(line, '=');
                if (eq && r->track_count > 0)
                    scopy(r->tracks[r->track_count - 1].title, NAME_LEN, eq + 1);
            }
        } else {
            if (line[0] == '#') {
                if (ci_starts(line, "#EXTINF:")) {
                    char *c = strchr(line, ',');
                    if (c) scopy(pend_title, NAME_LEN, c + 1);
                }
                continue;
            }
            if (!line[0]) continue;
            add_playlist_track(r, dir, line, pend_title[0] ? pend_title : NULL);
            pend_title[0] = '\0';
        }
    }
    fclose(f);

    r->cover_path[0] = '\0';
    {
        char cand[MAX_PATH_LEN];
        const char *exts[3] = { "jpg", "jpeg", "png" };
        int k, blen;
        for (k = 0; k < 3; k++) {
            SceIoStat st;
            scopy(cand, sizeof(cand), plpath);
            strip_ext(cand);
            blen = (int)strlen(cand);
            snprintf(cand + blen, sizeof(cand) - blen, ".%s", exts[k]);
            if (sceIoGetstat(cand, &st) >= 0) {
                scopy(r->cover_path, MAX_PATH_LEN, cand);
                break;
            }
        }
    }
}

void library_init(Library *lib)
{
    memset(lib, 0, sizeof(*lib));
}

static void scan_root(Library *lib, const char *root, Record *loose, int *have_loose)
{
    FatDir d;
    FatDirEntry ent;

    if (fatdir_open(&d, root) < 0) return;

    while (fatdir_read(&d, &ent)) {
        if (is_hidden(ent.long_name) || is_hidden(ent.short_name))
            continue;

        if (ent.is_dir) {
            Record tmp;
            int has_subdirs = 0;

            memset(&tmp, 0, sizeof(tmp));
            scan_album(&tmp, ent.short_path, ent.long_name, &has_subdirs);
            if (tmp.track_count > 0) {
                place_album_record(lib, &tmp);
            } else {
                free(tmp.tracks);
            }

            if (has_subdirs || tmp.track_count == 0) {
                FolderNode *root_node = push_node(&lib->trees, &lib->tree_count);
                if (root_node) {
                    if (!scan_folder_tree(lib, root_node, ent.short_path, ent.long_name, 0) ||
                        (root_node->child_count == 0 && tmp.track_count > 0)) {
                        if (root_node->record) {
                            free(root_node->record->tracks);
                            free(root_node->record);
                            root_node->record = NULL;
                        }
                        free(root_node->children);
                        root_node->children = NULL;
                        lib->tree_count--;
                    }
                }
            }
        } else if (entry_is_playlist(&ent)) {
            Record tmp;
            memset(&tmp, 0, sizeof(tmp));
            scan_playlist(&tmp, ent.short_path, ent.long_name);
            if (tmp.track_count > 0) place_playlist_record(lib, &tmp);
            else free(tmp.tracks);
        } else if (entry_is_audio(&ent)) {
            Track *t;
            if (!*have_loose) {
                scopy(loose->name, NAME_LEN, "UNSORTED");
                scopy(loose->path, MAX_PATH_LEN, root);
                find_cover_in_dir(root, loose->cover_path, MAX_PATH_LEN);
                *have_loose = 1;
            }
            if ((t = push_track(loose)) != NULL) {
                scopy(t->path, MAX_PATH_LEN, ent.short_path);
                filename_title(t->title, NAME_LEN, ent.long_name);
                t->filesize  = ent.filesize;
                t->mtime_sig = ent.mtime_sig;
                t->meta_ok   = 0;
            }
        }
    }
    fatdir_close(&d);
}

int library_scan(Library *lib, const char *const *roots, int nroots)
{
    Record loose;
    int have_loose = 0;
    int i;

    library_free(lib);
    library_init(lib);
    memset(&loose, 0, sizeof(loose));

    fat_scan_begin();
    for (i = 0; i < nroots; i++)
        if (roots[i]) scan_root(lib, roots[i], &loose, &have_loose);
    fat_scan_end();

    if (have_loose && loose.track_count > 0) {
        if (loose.track_count > 1)
            qsort(loose.tracks, (size_t)loose.track_count, sizeof(Track), track_cmp);
        place_album_record(lib, &loose);
    } else {
        free(loose.tracks);
    }

    if (lib->album_count > 1)
        qsort(lib->albums, (size_t)lib->album_count, sizeof(Record), rec_cmp);
    if (lib->playlist_count > 1)
        qsort(lib->playlists, (size_t)lib->playlist_count, sizeof(Record), rec_cmp);
    if (lib->tree_count > 1)
        qsort(lib->trees, (size_t)lib->tree_count, sizeof(FolderNode), node_cmp);

    metacache_save();
    lib->scanned = 1;
    return lib->album_count + lib->playlist_count + lib->tree_count;
}

enum { LIB_FMT_MP3 = 0, LIB_FMT_FLAC = 1, LIB_FMT_M4A = 2, LIB_FMT_OPUS = 3 };

static int detect_track_format(const char *path)
{
    SceUID fd;

    /* Fast path: check known extensions first to avoid an extra sceIoOpen */
    if (has_ext(path, "flac") || has_ext(path, "fla"))
        return LIB_FMT_FLAC;
    if (has_ext(path, "m4a") || has_ext(path, "m4b") || has_ext(path, "aac"))
        return LIB_FMT_M4A;
    if (has_ext(path, "opus") || has_ext(path, "opu"))
        return LIB_FMT_OPUS;
    if (has_ext(path, "mp3"))
        return LIB_FMT_MP3;

    /* Fallback: probe header magic only for unknown extensions */
    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        unsigned char h[64];
        int rd = sceIoRead(fd, h, sizeof(h));
        if (rd >= 4 && h[0] == 'f' && h[1] == 'L' && h[2] == 'a' && h[3] == 'C') {
            sceIoClose(fd);
            return LIB_FMT_FLAC;
        }
        if (rd >= 10 && h[0] == 'I' && h[1] == 'D' && h[2] == '3') {
            long start = 10 + (((long)(h[6] & 0x7f) << 21) |
                               ((long)(h[7] & 0x7f) << 14) |
                               ((long)(h[8] & 0x7f) << 7)  |
                               (long)(h[9] & 0x7f));
            unsigned char sig[4];
            if (h[5] & 0x10) start += 10;
            if (start > 0 &&
                sceIoLseek32(fd, start, PSP_SEEK_SET) == start &&
                sceIoRead(fd, sig, 4) == 4 &&
                sig[0] == 'f' && sig[1] == 'L' && sig[2] == 'a' && sig[3] == 'C') {
                sceIoClose(fd);
                return LIB_FMT_FLAC;
            }
        }
        if (rd >= 8 &&
            (memcmp(h + 4, "ftyp", 4) == 0 ||
             memcmp(h + 4, "moov", 4) == 0 ||
             memcmp(h + 4, "wide", 4) == 0 ||
             memcmp(h + 4, "free", 4) == 0 ||
             memcmp(h + 4, "skip", 4) == 0)) {
            sceIoClose(fd);
            return LIB_FMT_M4A;
        }
        if (rd >= 36 && memcmp(h, "OggS", 4) == 0) {
            int seg = (int)h[26];
            int off = 27 + seg;
            if (off + 8 <= rd && memcmp(h + off, "OpusHead", 8) == 0) {
                sceIoClose(fd);
                return LIB_FMT_OPUS;
            }
        }
        sceIoClose(fd);
    }

    return LIB_FMT_MP3;
}

static void apply_track_meta(Record *r, int idx, const TrackMeta *m)
{
    Track *t = &r->tracks[idx];
    if (m->title[0])  scopy(t->title, NAME_LEN, m->title);
    if (m->artist[0]) scopy(t->artist, NAME_LEN, m->artist);
    if (m->track_no > 0) t->track_no = m->track_no;
    if (t->track_no <= 0) t->track_no = idx + 1;
    t->duration_sec = m->duration_sec;
    t->meta_ok = 1;

    if (!r->year && m->year) r->year = m->year;
    if (!r->artist[0] && m->artist[0]) scopy(r->artist, NAME_LEN, m->artist);
}

static void load_track_meta_disk(Record *r, int idx)
{
    Track *t = &r->tracks[idx];
    TrackMeta m;
    ID3Tag tag;
    int fmt = detect_track_format(t->path);

    memset(&m, 0, sizeof(m));
    if (fmt == LIB_FMT_FLAC) {
        int dur = 0;
        if (flac_read_metadata(t->path, &tag, &dur)) {
            scopy(m.title,  NAME_LEN, tag.title);
            scopy(m.artist, NAME_LEN, tag.artist);
            scopy(m.album,  NAME_LEN, tag.album);
            m.track_no = tag.track;
            m.year     = tag.year;
        }
        m.duration_sec = dur;
    } else if (fmt == LIB_FMT_M4A) {
        int dur = 0;
        if (m4a_read_metadata(t->path, &tag, &dur)) {
            scopy(m.title,  NAME_LEN, tag.title);
            scopy(m.artist, NAME_LEN, tag.artist);
            scopy(m.album,  NAME_LEN, tag.album);
            m.track_no = tag.track;
            m.year     = tag.year;
        }
        m.duration_sec = dur;
    } else if (fmt == LIB_FMT_OPUS) {
        int dur = 0;
        if (opus_read_metadata(t->path, &tag, &dur)) {
            scopy(m.title,  NAME_LEN, tag.title);
            scopy(m.artist, NAME_LEN, tag.artist);
            scopy(m.album,  NAME_LEN, tag.album);
            m.track_no = tag.track;
            m.year     = tag.year;
        }
        m.duration_sec = dur;
    } else {
        if (id3_read(t->path, &tag)) {
            scopy(m.title,  NAME_LEN, tag.title);
            scopy(m.artist, NAME_LEN, tag.artist);
            scopy(m.album,  NAME_LEN, tag.album);
            m.track_no = tag.track;
            m.year     = tag.year;
        }
        m.duration_sec = mp3_estimate_duration_sec(t->path);
    }

    metacache_put_stat(t->path, t->filesize, t->mtime_sig, &m);
    apply_track_meta(r, idx, &m);
}

static void finalize_record_meta(Record *r)
{
    int i;
    int artist_set = 0;
    int various = 0;

    r->artist[0] = '\0';
    for (i = 0; i < r->track_count; i++) {
        Track *t = &r->tracks[i];
        if (t->track_no <= 0) t->track_no = i + 1;
        if (t->artist[0]) {
            if (!artist_set) { scopy(r->artist, NAME_LEN, t->artist); artist_set = 1; }
            else if (!various && ci_cmp(r->artist, t->artist) != 0) various = 1;
        }
    }
    if (various) scopy(r->artist, NAME_LEN, "VARIOUS ARTISTS");
    if (!artist_set && r->is_playlist) scopy(r->artist, NAME_LEN, "PLAYLIST");
    r->meta_loaded = 1;
}

void record_load_metadata_cached(Record *r)
{
    int i;
    int all_ok = 1;

    if (!r || r->meta_loaded) return;

    for (i = 0; i < r->track_count; i++) {
        Track *t = &r->tracks[i];
        TrackMeta m;
        if (t->track_no <= 0) t->track_no = i + 1;
        if (t->meta_ok) continue;
        if (metacache_get_stat(t->path, t->filesize, t->mtime_sig, &m)) {
            apply_track_meta(r, i, &m);
        } else {
            all_ok = 0;
        }
    }

    if (all_ok)
        finalize_record_meta(r);
}

int record_load_metadata_step(Record *r, int vis_top, int vis_rows, int budget)
{
    int i, loaded = 0;
    int v0, v1;
    int remaining = 0;

    if (!r || r->meta_loaded) return 0;
    if (budget <= 0) budget = 1;

    /* 1. Prioritize visible rows [vis_top .. vis_top + vis_rows] */
    v0 = vis_top;
    if (v0 < 0) v0 = 0;
    v1 = v0 + (vis_rows > 0 ? vis_rows : 0);
    if (v1 >= r->track_count) v1 = r->track_count - 1;

    for (i = v0; i <= v1 && loaded < budget; i++) {
        Track *t = &r->tracks[i];
        TrackMeta m;
        if (t->meta_ok) continue;
        if (metacache_get_stat(t->path, t->filesize, t->mtime_sig, &m))
            apply_track_meta(r, i, &m);
        else
            load_track_meta_disk(r, i);
        loaded++;
    }

    /* 2. Fill remaining budget from any uncached track */
    for (i = 0; i < r->track_count && loaded < budget; i++) {
        Track *t = &r->tracks[i];
        TrackMeta m;
        if (t->meta_ok) continue;
        if (metacache_get_stat(t->path, t->filesize, t->mtime_sig, &m))
            apply_track_meta(r, i, &m);
        else
            load_track_meta_disk(r, i);
        loaded++;
    }

    /* 3. Check if all tracks are now loaded */
    for (i = 0; i < r->track_count; i++) {
        if (!r->tracks[i].meta_ok) { remaining = 1; break; }
    }

    if (!remaining) {
        finalize_record_meta(r);
        metacache_save();
    }

    return loaded;
}

void record_load_metadata(Record *r)
{
    if (!r || r->meta_loaded) return;
    record_load_metadata_cached(r);
    if (!r->meta_loaded)
        record_load_metadata_step(r, 0, r->track_count, r->track_count > 0 ? r->track_count : 1);
}

static void free_records(Record *arr, int n)
{
    int i;
    for (i = 0; i < n; i++) free(arr[i].tracks);
    free(arr);
}

static void free_node(FolderNode *n)
{
    int i;
    for (i = 0; i < n->child_count; i++) free_node(&n->children[i]);
    free(n->children);
    if (n->record) { free(n->record->tracks); free(n->record); }
}

static void free_trees(FolderNode *arr, int n)
{
    int i;
    for (i = 0; i < n; i++) free_node(&arr[i]);
    free(arr);
}

void library_free(Library *lib)
{
    if (!lib) return;
    free_records(lib->albums, lib->album_count);
    free_records(lib->playlists, lib->playlist_count);
    free_trees(lib->trees, lib->tree_count);
    lib->albums = NULL;     lib->album_count = 0;
    lib->playlists = NULL;  lib->playlist_count = 0;
    lib->trees = NULL;      lib->tree_count = 0;
    lib->scanned = 0;
}
