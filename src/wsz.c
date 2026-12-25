#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <setjmp.h>
#include <zlib.h>
#include <png.h>
#include <jpeglib.h>

#include "wsz.h"
#include "theme.h"

/* Maximum single entry size extracted into temporary RAM on PSP-1000 (2 MB) */
#define WSZ_MAX_ENTRY_BYTES (2 * 1024 * 1024)
#define WSZ_MAX_IMG_DIM     2048

/* -------------------------------------------------------------------------
 * Little-Endian Binary Readers
 * ------------------------------------------------------------------------- */

static inline uint16_t rd_u16(const unsigned char *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd_u32(const unsigned char *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static inline int32_t rd_s32(const unsigned char *p)
{
    return (int32_t)rd_u32(p);
}

/* -------------------------------------------------------------------------
 * Basename Helper (strips leading directory paths with '/' or '\')
 * ------------------------------------------------------------------------- */

static const char *entry_basename(const char *path)
{
    const char *base = path;
    const char *p;
    if (!path) return "";
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }
    return base;
}

/* -------------------------------------------------------------------------
 * Low-RAM ZIP (.wsz) Single-Entry Extractor via SceUID + zlib
 * ------------------------------------------------------------------------- */

static unsigned char *inflate_zip_entry(const unsigned char *comp,
                                        size_t comp_len,
                                        size_t uncomp_len,
                                        int window_bits)
{
    z_stream strm;
    unsigned char *out;
    int ret;

    if (uncomp_len == 0 || uncomp_len > WSZ_MAX_ENTRY_BYTES)
        return NULL;

    out = (unsigned char *)malloc(uncomp_len + 1);
    if (!out) return NULL;

    memset(&strm, 0, sizeof(strm));
    strm.next_in  = (Bytef *)comp;
    strm.avail_in = (uInt)comp_len;
    strm.next_out = (Bytef *)out;
    strm.avail_out = (uInt)uncomp_len;

    if (inflateInit2(&strm, window_bits) != Z_OK) {
        free(out);
        return NULL;
    }

    ret = inflate(&strm, Z_FINISH);
    if (ret != Z_STREAM_END && ret != Z_OK && strm.total_out < uncomp_len) {
        inflateEnd(&strm);
        free(out);
        return NULL;
    }

    inflateEnd(&strm);
    out[uncomp_len] = '\0';
    return out;
}

static unsigned char *extract_at_local_header(SceUID fd,
                                              uint32_t lh_offset,
                                              uint16_t cd_method,
                                              uint32_t cd_comp_sz,
                                              uint32_t cd_uncomp_sz,
                                              size_t *out_len)
{
    unsigned char lhdr[30];
    uint16_t method, fn_len, ex_len;
    uint32_t comp_sz, uncomp_sz, data_off;
    unsigned char *comp_buf = NULL;
    unsigned char *out_buf = NULL;

    if (out_len) *out_len = 0;

    if (sceIoLseek(fd, (SceOff)lh_offset, PSP_SEEK_SET) < 0)
        return NULL;
    if (sceIoRead(fd, lhdr, 30) != 30)
        return NULL;
    if (rd_u32(lhdr) != 0x04034B50u)
        return NULL;

    method    = rd_u16(lhdr + 8);
    comp_sz   = rd_u32(lhdr + 18);
    uncomp_sz = rd_u32(lhdr + 22);
    fn_len    = rd_u16(lhdr + 26);
    ex_len    = rd_u16(lhdr + 28);

    /* If local header uses data descriptor (bit 3), sizes come from Central Dir */
    if (comp_sz == 0 && cd_comp_sz > 0)     comp_sz   = cd_comp_sz;
    if (uncomp_sz == 0 && cd_uncomp_sz > 0) uncomp_sz = cd_uncomp_sz;
    if (method == 0 && cd_method != 0)      method    = cd_method;
    if (method == 0 && uncomp_sz == 0)      uncomp_sz = comp_sz;

    if (uncomp_sz == 0 || uncomp_sz > WSZ_MAX_ENTRY_BYTES ||
        comp_sz == 0   || comp_sz > WSZ_MAX_ENTRY_BYTES)
        return NULL;

    data_off = lh_offset + 30u + (uint32_t)fn_len + (uint32_t)ex_len;
    if (sceIoLseek(fd, (SceOff)data_off, PSP_SEEK_SET) < 0)
        return NULL;

    if (method == 0) {
        /* Stored (uncompressed) */
        out_buf = (unsigned char *)malloc((size_t)uncomp_sz + 1);
        if (!out_buf) return NULL;
        if (sceIoRead(fd, out_buf, (SceSize)uncomp_sz) != (int)uncomp_sz) {
            free(out_buf);
            return NULL;
        }
        out_buf[uncomp_sz] = '\0';
        if (out_len) *out_len = (size_t)uncomp_sz;
        return out_buf;
    }

    if (method == 8) {
        /* Deflated: read compressed stream, inflate, and free compressed buffer */
        comp_buf = (unsigned char *)malloc((size_t)comp_sz);
        if (!comp_buf) return NULL;
        if (sceIoRead(fd, comp_buf, (SceSize)comp_sz) != (int)comp_sz) {
            free(comp_buf);
            return NULL;
        }
        /* Try raw deflate (-MAX_WBITS) first, then zlib wrapper (MAX_WBITS) */
        out_buf = inflate_zip_entry(comp_buf, (size_t)comp_sz,
                                    (size_t)uncomp_sz, -MAX_WBITS);
        if (!out_buf) {
            out_buf = inflate_zip_entry(comp_buf, (size_t)comp_sz,
                                        (size_t)uncomp_sz, MAX_WBITS);
        }
        free(comp_buf);
        if (out_buf && out_len)
            *out_len = (size_t)uncomp_sz;
        return out_buf;
    }

    return NULL;
}

static int str_contains_ci(const char *hay, const char *needle)
{
    size_t nlen;
    if (!hay || !needle || !needle[0]) return 0;
    nlen = strlen(needle);
    for (; *hay; hay++) {
        if (strncasecmp(hay, needle, nlen) == 0)
            return 1;
    }
    return 0;
}

static int is_macos_junk_entry(const char *full_path, const char *base)
{
    if (!base || !base[0]) return 1;
    if (base[0] == '.' && base[1] == '_') return 1;
    if (full_path &&
        (str_contains_ci(full_path, "__MACOSX/") ||
         str_contains_ci(full_path, "__MACOSX\\")))
        return 1;
    return 0;
}

typedef struct {
    char     base[64];
    uint32_t lh_off;
    uint16_t method;
    uint32_t comp_sz;
    uint32_t uncomp_sz;
} WszZipEntry;

struct WszArchive {
    SceUID       fd;
    SceOff       file_sz;
    WszZipEntry *entries;
    int          count;
    int          cap;
};

static void wsz_arc_push(WszArchive *arc, const char *full_path,
                         uint32_t lh_off, uint16_t method,
                         uint32_t comp_sz, uint32_t uncomp_sz)
{
    const char *base = entry_basename(full_path);
    WszZipEntry *e;
    if (is_macos_junk_entry(full_path, base))
        return;
    if (arc->count >= arc->cap) {
        int ncap = (arc->cap > 0) ? (arc->cap * 2) : 64;
        WszZipEntry *na;
        if (ncap > 2048) return;
        na = (WszZipEntry *)realloc(arc->entries, (size_t)ncap * sizeof(WszZipEntry));
        if (!na) return;
        arc->entries = na;
        arc->cap = ncap;
    }
    e = &arc->entries[arc->count++];
    strncpy(e->base, base, sizeof(e->base) - 1);
    e->base[sizeof(e->base) - 1] = '\0';
    e->lh_off    = lh_off;
    e->method    = method;
    e->comp_sz   = comp_sz;
    e->uncomp_sz = uncomp_sz;
}

WszArchive *wsz_archive_open(const char *wsz_path)
{
    SceUID fd;
    SceOff file_sz;
    uint32_t tail_sz;
    unsigned char *tail_buf = NULL;
    int32_t eocd_pos = -1;
    int32_t i;
    WszArchive *arc;
    int parsed_cd = 0;

    if (!wsz_path || !wsz_path[0]) return NULL;

    fd = sceIoOpen(wsz_path, PSP_O_RDONLY, 0777);
    if (fd < 0) return NULL;

    file_sz = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (file_sz < 22 || file_sz > 32 * 1024 * 1024) {
        sceIoClose(fd);
        return NULL;
    }

    arc = (WszArchive *)calloc(1, sizeof(WszArchive));
    if (!arc) {
        sceIoClose(fd);
        return NULL;
    }
    arc->fd      = fd;
    arc->file_sz = file_sz;

    /* 1. Locate End of Central Directory (EOCD) in the last 65KB */
    tail_sz = (file_sz > 65557) ? 65557u : (uint32_t)file_sz;
    tail_buf = (unsigned char *)malloc(tail_sz);
    if (tail_buf) {
        sceIoLseek(fd, file_sz - (SceOff)tail_sz, PSP_SEEK_SET);
        if (sceIoRead(fd, tail_buf, (SceSize)tail_sz) == (int)tail_sz) {
            for (i = (int32_t)tail_sz - 22; i >= 0; i--) {
                if (rd_u32(tail_buf + i) == 0x06054B50u) {
                    eocd_pos = i;
                    break;
                }
            }
        }
    }

    if (eocd_pos >= 0 && tail_buf) {
        uint16_t cd_entries = rd_u16(tail_buf + eocd_pos + 10);
        uint32_t cd_size    = rd_u32(tail_buf + eocd_pos + 12);
        uint32_t cd_offset  = rd_u32(tail_buf + eocd_pos + 16);
        free(tail_buf);
        tail_buf = NULL;

        if (cd_offset < (uint32_t)file_sz && cd_size > 0 &&
            cd_size <= 512 * 1024 &&
            (uint64_t)cd_offset + (uint64_t)cd_size <= (uint64_t)file_sz) {
            unsigned char *cd_buf = (unsigned char *)malloc(cd_size);
            if (cd_buf) {
                sceIoLseek(fd, (SceOff)cd_offset, PSP_SEEK_SET);
                if (sceIoRead(fd, cd_buf, (SceSize)cd_size) == (int)cd_size) {
                    uint32_t pos = 0;
                    uint16_t idx;
                    for (idx = 0; idx < cd_entries && pos + 46 <= cd_size; idx++) {
                        uint16_t method, fn_len, ex_len, cm_len;
                        uint32_t comp_sz, uncomp_sz, lh_off;
                        char name_buf[256];
                        uint16_t copy_len;

                        if (rd_u32(cd_buf + pos) != 0x02014B50u)
                            break;

                        method    = rd_u16(cd_buf + pos + 10);
                        comp_sz   = rd_u32(cd_buf + pos + 20);
                        uncomp_sz = rd_u32(cd_buf + pos + 24);
                        fn_len    = rd_u16(cd_buf + pos + 28);
                        ex_len    = rd_u16(cd_buf + pos + 30);
                        cm_len    = rd_u16(cd_buf + pos + 32);
                        lh_off    = rd_u32(cd_buf + pos + 42);

                        if (pos + 46u + (uint32_t)fn_len > cd_size)
                            break;

                        copy_len = (fn_len < sizeof(name_buf) - 1)
                                   ? fn_len : (uint16_t)(sizeof(name_buf) - 1);
                        memcpy(name_buf, cd_buf + pos + 46, copy_len);
                        name_buf[copy_len] = '\0';

                        wsz_arc_push(arc, name_buf, lh_off, method, comp_sz, uncomp_sz);
                        pos += 46u + (uint32_t)fn_len + (uint32_t)ex_len + (uint32_t)cm_len;
                    }
                    parsed_cd = (arc->count > 0);
                }
                free(cd_buf);
            }
        }
    } else {
        free(tail_buf);
        tail_buf = NULL;
    }

    /* 2. Fallback: Single sequential Local File Header scan if Central Dir was non-standard */
    if (!parsed_cd) {
        uint32_t pos = 0;
        while ((SceOff)(pos + 30) < file_sz) {
            unsigned char lhdr[30];
            uint16_t flags, method, fn_len, ex_len;
            uint32_t comp_sz, uncomp_sz;
            char name_buf[256];
            uint16_t copy_len;

            if (sceIoLseek(fd, (SceOff)pos, PSP_SEEK_SET) < 0) break;
            if (sceIoRead(fd, lhdr, 30) != 30) break;
            if (rd_u32(lhdr) != 0x04034B50u) break;

            flags     = rd_u16(lhdr + 6);
            method    = rd_u16(lhdr + 8);
            comp_sz   = rd_u32(lhdr + 18);
            uncomp_sz = rd_u32(lhdr + 22);
            fn_len    = rd_u16(lhdr + 26);
            ex_len    = rd_u16(lhdr + 28);

            if (fn_len == 0 || (flags & 0x08)) break;

            copy_len = (fn_len < sizeof(name_buf) - 1)
                       ? fn_len : (uint16_t)(sizeof(name_buf) - 1);
            if (sceIoRead(fd, name_buf, copy_len) != (int)copy_len) break;
            name_buf[copy_len] = '\0';

            wsz_arc_push(arc, name_buf, pos, method, comp_sz, uncomp_sz);
            pos += 30u + (uint32_t)fn_len + (uint32_t)ex_len + comp_sz;
        }
    }

    return arc;
}

void wsz_archive_close(WszArchive *arc)
{
    if (!arc) return;
    if (arc->fd >= 0) sceIoClose(arc->fd);
    free(arc->entries);
    free(arc);
}

static unsigned char *wsz_arc_extract_exact(WszArchive *arc,
                                            const char *basename_target,
                                            size_t *out_len)
{
    int i;
    if (out_len) *out_len = 0;
    if (!arc || !basename_target || !basename_target[0]) return NULL;
    for (i = 0; i < arc->count; i++) {
        if (strcasecmp(arc->entries[i].base, basename_target) == 0) {
            return extract_at_local_header(arc->fd,
                                           arc->entries[i].lh_off,
                                           arc->entries[i].method,
                                           arc->entries[i].comp_sz,
                                           arc->entries[i].uncomp_sz,
                                           out_len);
        }
    }
    return NULL;
}

/* Match entry filename by stem (ignoring extension) with priority:
 *   1 = .bmp, 2 = .png, 3 = .jpg, 4 = .jpeg, 0 = no match */
static int wsz_image_ext_priority(const char *filename, const char *stem, size_t stem_len)
{
    const char *dot;
    size_t flen;
    if (!filename || !stem || stem_len == 0) return 0;
    dot = strrchr(filename, '.');
    if (!dot) return 0;
    flen = (size_t)(dot - filename);
    if (flen != stem_len) return 0;
    if (strncasecmp(filename, stem, stem_len) != 0) return 0;

    if (strcasecmp(dot, ".bmp")  == 0) return 1;
    if (strcasecmp(dot, ".png")  == 0) return 2;
    if (strcasecmp(dot, ".jpg")  == 0) return 3;
    if (strcasecmp(dot, ".jpeg") == 0) return 4;
    return 0;
}

static unsigned char *wsz_arc_extract_image_stem(WszArchive *arc,
                                                 const char *stem_or_name,
                                                 size_t *out_len)
{
    const char *dot;
    size_t stem_len;
    int best_idx = -1;
    int best_prio = 99;
    int i;

    if (out_len) *out_len = 0;
    if (!arc || !stem_or_name || !stem_or_name[0]) return NULL;

    dot = strrchr(stem_or_name, '.');
    stem_len = dot ? (size_t)(dot - stem_or_name) : strlen(stem_or_name);
    if (stem_len == 0) return NULL;

    for (i = 0; i < arc->count; i++) {
        int prio = wsz_image_ext_priority(arc->entries[i].base, stem_or_name, stem_len);
        if (prio > 0 && prio < best_prio) {
            best_prio = prio;
            best_idx  = i;
            if (best_prio == 1) break; /* .bmp is top priority */
        }
    }

    if (best_idx < 0) return NULL;
    return extract_at_local_header(arc->fd,
                                   arc->entries[best_idx].lh_off,
                                   arc->entries[best_idx].method,
                                   arc->entries[best_idx].comp_sz,
                                   arc->entries[best_idx].uncomp_sz,
                                   out_len);
}

/* -------------------------------------------------------------------------
 * Disguised PNG & JPEG In-Memory Decoders
 * ------------------------------------------------------------------------- */

static uint32_t *decode_png_mem_rgba(const unsigned char *data, size_t len,
                                     int *out_w, int *out_h)
{
    png_image img;
    uint32_t *rgba;

    memset(&img, 0, sizeof(img));
    img.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&img, data, len))
        return NULL;

    if (img.width == 0 || img.height == 0 ||
        img.width > WSZ_MAX_IMG_DIM || img.height > WSZ_MAX_IMG_DIM) {
        png_image_free(&img);
        return NULL;
    }

    img.format = PNG_FORMAT_RGBA;
    rgba = (uint32_t *)malloc((size_t)img.width * img.height * 4);
    if (!rgba) {
        png_image_free(&img);
        return NULL;
    }

    if (!png_image_finish_read(&img, NULL, rgba, 0, NULL)) {
        free(rgba);
        png_image_free(&img);
        return NULL;
    }

    *out_w = (int)img.width;
    *out_h = (int)img.height;
    png_image_free(&img);
    return rgba;
}

struct wsz_jerr {
    struct jpeg_error_mgr pub;
    jmp_buf jb;
};

static void wsz_jerr_exit(j_common_ptr cinfo)
{
    struct wsz_jerr *e = (struct wsz_jerr *)cinfo->err;
    longjmp(e->jb, 1);
}

static uint32_t *decode_jpeg_mem_rgba(const unsigned char *data, size_t len,
                                      int *out_w, int *out_h)
{
    struct jpeg_decompress_struct cinfo;
    struct wsz_jerr jerr;
    unsigned char *row_buf = NULL;
    uint32_t *rgba = NULL;
    int w, h, x, y;
    JSAMPROW rowptr[1];

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = wsz_jerr_exit;
    if (setjmp(jerr.jb)) {
        free(row_buf);
        free(rgba);
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (unsigned char *)data, (unsigned long)len);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);

    w = (int)cinfo.output_width;
    h = (int)cinfo.output_height;
    if (cinfo.output_components != 3 || w <= 0 || h <= 0 ||
        w > WSZ_MAX_IMG_DIM || h > WSZ_MAX_IMG_DIM) {
        jpeg_abort_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    row_buf = (unsigned char *)malloc((size_t)w * 3);
    rgba    = (uint32_t *)malloc((size_t)w * h * 4);
    if (!row_buf || !rgba) {
        free(row_buf);
        free(rgba);
        jpeg_abort_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    rowptr[0] = row_buf;
    for (y = 0; y < h; y++) {
        uint32_t *dst_row = rgba + (size_t)y * w;
        jpeg_read_scanlines(&cinfo, rowptr, 1);
        for (x = 0; x < w; x++) {
            dst_row[x] = RGBA(row_buf[x * 3 + 0],
                              row_buf[x * 3 + 1],
                              row_buf[x * 3 + 2], 255);
        }
    }

    free(row_buf);
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    *out_w = w;
    *out_h = h;
    return rgba;
}

/* -------------------------------------------------------------------------
 * Bitfield Channel Extractor for 16-bit / 32-bit BI_BITFIELDS BMPs
 * ------------------------------------------------------------------------- */

static uint8_t extract_masked_chan(uint32_t val, uint32_t mask)
{
    uint32_t v;
    int shift = 0, bits = 0;
    if (mask == 0) return 0;
    while (((mask >> shift) & 1u) == 0 && shift < 32)
        shift++;
    v = (val & mask) >> shift;
    while (((mask >> (shift + bits)) & 1u) != 0 && (shift + bits) < 32)
        bits++;
    if (bits <= 0) return 0;
    if (bits >= 8) return (uint8_t)(v >> (bits - 8));
    return (uint8_t)((v * 255u + ((1u << bits) - 1u) / 2u) / ((1u << bits) - 1u));
}

/* -------------------------------------------------------------------------
 * Comprehensive Vintage BMP Decoder (1998-2005 Winamp Skins)
 * Supports:
 *   - BITMAPCOREHEADER (12B) & BITMAPINFOHEADER/V4/V5 (40B+)
 *   - Bottom-Up (h > 0) & Top-Down (h < 0)
 *   - 1-bit, 4-bit, 8-bit Indexed with Palette
 *   - RLE8 (biCompression == 1) & RLE4 (biCompression == 2)
 *   - 16-bit (555 / 565 / BI_BITFIELDS)
 *   - 24-bit BGR
 *   - 32-bit BGRA / BGRX
 * ------------------------------------------------------------------------- */

static uint32_t *decode_bmp_mem_rgba(const unsigned char *data, size_t len,
                                     int *out_w, int *out_h)
{
    uint32_t bf_off_bits, dib_size, compression = 0, clr_used = 0;
    int32_t  w = 0, h_raw = 0, h = 0;
    uint16_t bpp = 0;
    int      top_down = 0;
    uint32_t pal[256];
    size_t   pal_off, pal_entries = 0, i;
    uint32_t r_mask = 0, g_mask = 0, b_mask = 0, a_mask = 0;
    uint32_t *rgba = NULL;
    int      x, y;

    if (!data || len < 26 || data[0] != 'B' || data[1] != 'M')
        return NULL;

    bf_off_bits = rd_u32(data + 10);
    dib_size    = rd_u32(data + 14);

    if (dib_size == 12) {
        /* OS/2 BITMAPCOREHEADER (12 bytes) */
        w     = (int32_t)rd_u16(data + 18);
        h_raw = (int32_t)rd_u16(data + 20);
        bpp   = rd_u16(data + 24);
        compression = 0;
    } else if (dib_size >= 40 && 14 + dib_size <= len) {
        /* Windows BITMAPINFOHEADER (40) / V4 (108) / V5 (124) */
        w           = rd_s32(data + 18);
        h_raw       = rd_s32(data + 22);
        bpp         = rd_u16(data + 28);
        compression = rd_u32(data + 30);
        if (dib_size >= 36)
            clr_used = rd_u32(data + 46);
    } else {
        return NULL;
    }

    if (h_raw < 0) {
        top_down = 1;
        h = -h_raw;
    } else {
        top_down = 0;
        h = h_raw;
    }

    if (w <= 0 || h <= 0 || w > WSZ_MAX_IMG_DIM || h > WSZ_MAX_IMG_DIM)
        return NULL;

    /* Initialize palette for 1/4/8-bit indexed modes */
    memset(pal, 0, sizeof(pal));
    pal_off = 14 + (size_t)dib_size;

    if (bpp <= 8) {
        size_t entry_sz = (dib_size == 12) ? 3 : 4;
        size_t max_cols = 1u << bpp;
        pal_entries = (clr_used > 0 && clr_used <= max_cols) ? clr_used : max_cols;

        /* Some vintage BMP tools set bfOffBits right after a truncated palette */
        if (bf_off_bits > pal_off &&
            (bf_off_bits - pal_off) / entry_sz < pal_entries) {
            pal_entries = (bf_off_bits - pal_off) / entry_sz;
        }

        for (i = 0; i < pal_entries && pal_off + (i + 1) * entry_sz <= len; i++) {
            const unsigned char *pe = data + pal_off + i * entry_sz;
            pal[i] = RGBA(pe[2], pe[1], pe[0], 255);
        }
        /* Fill any remaining entries with a grayscale ramp fallback */
        for (; i < max_cols; i++) {
            uint8_t v = (uint8_t)((i * 255) / (max_cols > 1 ? max_cols - 1 : 1));
            pal[i] = RGBA(v, v, v, 255);
        }
    } else if (compression == 3 /* BI_BITFIELDS */) {
        size_t mask_off = (dib_size >= 52) ? (14 + 40) : pal_off;
        if (mask_off + 12 <= len) {
            r_mask = rd_u32(data + mask_off + 0);
            g_mask = rd_u32(data + mask_off + 4);
            b_mask = rd_u32(data + mask_off + 8);
            if (dib_size >= 56 && mask_off + 16 <= len)
                a_mask = rd_u32(data + mask_off + 12);
        }
    }

    if (bf_off_bits == 0 || bf_off_bits >= len) {
        size_t entry_sz = (dib_size == 12) ? 3 : 4;
        bf_off_bits = (uint32_t)(pal_off + pal_entries * entry_sz);
        if (compression == 3 && dib_size == 40)
            bf_off_bits += 12;
        if (bf_off_bits >= len)
            return NULL;
    }

    rgba = (uint32_t *)malloc((size_t)w * h * 4);
    if (!rgba) return NULL;

    /* Default fill to opaque black in case RLE stream ends early */
    for (i = 0; i < (size_t)w * h; i++)
        rgba[i] = RGBA(0, 0, 0, 255);

    if (compression == 1 /* BI_RLE8 */ && bpp == 8) {
        const unsigned char *p = data + bf_off_bits;
        const unsigned char *end = data + len;
        int cx = 0, cy = 0;

        while (p + 2 <= end && cy < h) {
            uint8_t cnt = p[0];
            uint8_t val = p[1];
            p += 2;

            if (cnt > 0) {
                /* Encoded run of cnt pixels with color index val */
                int dst_y = top_down ? cy : (h - 1 - cy);
                uint32_t col = pal[val];
                int k;
                for (k = 0; k < (int)cnt; k++) {
                    if (cx < w && dst_y >= 0 && dst_y < h)
                        rgba[(size_t)dst_y * w + cx] = col;
                    cx++;
                }
            } else {
                if (val == 0) {
                    /* End of line */
                    cx = 0;
                    cy++;
                } else if (val == 1) {
                    /* End of bitmap */
                    break;
                } else if (val == 2) {
                    /* Delta: dx, dy */
                    if (p + 2 > end) break;
                    cx += p[0];
                    cy += p[1];
                    p += 2;
                } else {
                    /* Absolute mode: val literal pixels, padded to 16-bit word */
                    int n = (int)val;
                    int dst_y = top_down ? cy : (h - 1 - cy);
                    int k;
                    for (k = 0; k < n && p < end; k++) {
                        if (cx < w && dst_y >= 0 && dst_y < h)
                            rgba[(size_t)dst_y * w + cx] = pal[*p];
                        p++;
                        cx++;
                    }
                    if ((n & 1) && p < end)
                        p++;
                }
            }
        }
    } else if (compression == 2 /* BI_RLE4 */ && bpp == 4) {
        const unsigned char *p = data + bf_off_bits;
        const unsigned char *end = data + len;
        int cx = 0, cy = 0;

        while (p + 2 <= end && cy < h) {
            uint8_t cnt = p[0];
            uint8_t val = p[1];
            p += 2;

            if (cnt > 0) {
                /* Encoded run of cnt pixels alternating high/low nibble of val */
                int dst_y = top_down ? cy : (h - 1 - cy);
                uint32_t c0 = pal[(val >> 4) & 0x0F];
                uint32_t c1 = pal[val & 0x0F];
                int k;
                for (k = 0; k < (int)cnt; k++) {
                    if (cx < w && dst_y >= 0 && dst_y < h)
                        rgba[(size_t)dst_y * w + cx] = (k & 1) ? c1 : c0;
                    cx++;
                }
            } else {
                if (val == 0) {
                    cx = 0;
                    cy++;
                } else if (val == 1) {
                    break;
                } else if (val == 2) {
                    if (p + 2 > end) break;
                    cx += p[0];
                    cy += p[1];
                    p += 2;
                } else {
                    /* Absolute mode: val 4-bit pixels, padded to 16-bit word */
                    int n = (int)val;
                    int bytes = (n + 1) / 2;
                    int dst_y = top_down ? cy : (h - 1 - cy);
                    int k;
                    for (k = 0; k < n; k++) {
                        uint8_t b;
                        uint8_t idx;
                        if (p + (k / 2) >= end) break;
                        b = p[k / 2];
                        idx = (k & 1) ? (b & 0x0F) : ((b >> 4) & 0x0F);
                        if (cx < w && dst_y >= 0 && dst_y < h)
                            rgba[(size_t)dst_y * w + cx] = pal[idx];
                        cx++;
                    }
                    p += bytes;
                    if ((bytes & 1) && p < end)
                        p++;
                }
            }
        }
    } else if (compression == 0 || compression == 3) {
        /* Uncompressed scanlines padded to 4-byte boundaries */
        size_t row_bits  = (size_t)w * bpp;
        size_t row_bytes = ((row_bits + 31) / 32) * 4;
        int has_any_alpha32 = 0;

        if (bpp == 16 && compression == 0) {
            r_mask = 0x7C00u;
            g_mask = 0x03E0u;
            b_mask = 0x001Fu;
        } else if (bpp == 32 && compression == 0) {
            r_mask = 0x00FF0000u;
            g_mask = 0x0000FF00u;
            b_mask = 0x000000FFu;
            a_mask = 0xFF000000u;
        }

        for (y = 0; y < h; y++) {
            int src_y = top_down ? y : (h - 1 - y);
            size_t row_off = (size_t)bf_off_bits + (size_t)src_y * row_bytes;
            const unsigned char *srow;
            uint32_t *drow = rgba + (size_t)y * w;

            if (row_off >= len) continue;
            srow = data + row_off;

            if (bpp == 1) {
                for (x = 0; x < w; x++) {
                    size_t bi = (size_t)x >> 3;
                    if (row_off + bi >= len) break;
                    drow[x] = pal[(srow[bi] >> (7 - (x & 7))) & 1];
                }
            } else if (bpp == 4) {
                for (x = 0; x < w; x++) {
                    size_t bi = (size_t)x >> 1;
                    uint8_t idx;
                    if (row_off + bi >= len) break;
                    idx = (x & 1) ? (srow[bi] & 0x0F) : ((srow[bi] >> 4) & 0x0F);
                    drow[x] = pal[idx];
                }
            } else if (bpp == 8) {
                for (x = 0; x < w; x++) {
                    if (row_off + (size_t)x >= len) break;
                    drow[x] = pal[srow[x]];
                }
            } else if (bpp == 16) {
                for (x = 0; x < w; x++) {
                    uint16_t px;
                    uint8_t r, g, b;
                    if (row_off + (size_t)x * 2 + 2 > len) break;
                    px = rd_u16(srow + x * 2);
                    r  = extract_masked_chan(px, r_mask);
                    g  = extract_masked_chan(px, g_mask);
                    b  = extract_masked_chan(px, b_mask);
                    drow[x] = RGBA(r, g, b, 255);
                }
            } else if (bpp == 24) {
                for (x = 0; x < w; x++) {
                    const unsigned char *p = srow + x * 3;
                    if (row_off + (size_t)x * 3 + 3 > len) break;
                    drow[x] = RGBA(p[2], p[1], p[0], 255);
                }
            } else if (bpp == 32) {
                for (x = 0; x < w; x++) {
                    uint32_t px;
                    uint8_t r, g, b, a;
                    if (row_off + (size_t)x * 4 + 4 > len) break;
                    px = rd_u32(srow + x * 4);
                    r  = extract_masked_chan(px, r_mask);
                    g  = extract_masked_chan(px, g_mask);
                    b  = extract_masked_chan(px, b_mask);
                    a  = a_mask ? extract_masked_chan(px, a_mask) : 255;
                    if (a != 0) has_any_alpha32 = 1;
                    drow[x] = RGBA(r, g, b, a);
                }
            } else {
                free(rgba);
                return NULL;
            }
        }

        /* Many 32-bit BGRX BMPs store 0 in the X byte for every pixel */
        if (bpp == 32 && !has_any_alpha32) {
            for (i = 0; i < (size_t)w * h; i++)
                rgba[i] |= 0xFF000000u;
        }
    } else {
        free(rgba);
        return NULL;
    }

    *out_w = (int)w;
    *out_h = (int)h;
    return rgba;
}

uint32_t *wsz_decode_image(const unsigned char *data, size_t len,
                           int *out_w, int *out_h)
{
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!data || len < 4 || !out_w || !out_h)
        return NULL;

    /* 1. Check PNG magic: 89 50 4E 47 */
    if (data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47)
        return decode_png_mem_rgba(data, len, out_w, out_h);

    /* 2. Check JPEG magic: FF D8 FF */
    if (data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF)
        return decode_jpeg_mem_rgba(data, len, out_w, out_h);

    /* 3. Check Windows/OS2 BMP magic: "BM" */
    if (data[0] == 'B' && data[1] == 'M')
        return decode_bmp_mem_rgba(data, len, out_w, out_h);

    return NULL;
}

/* -------------------------------------------------------------------------
 * Load Decoded Surface by Basename (and free raw buffer immediately)
 * ------------------------------------------------------------------------- */

int wsz_archive_load_image(WszArchive *arc, const char *stem,
                           WszSurface *out_surf)
{
    size_t raw_len = 0;
    unsigned char *raw;
    int w = 0, h = 0;
    uint32_t *px;

    if (!out_surf) return 0;
    out_surf->w  = 0;
    out_surf->h  = 0;
    out_surf->px = NULL;

    raw = wsz_arc_extract_image_stem(arc, stem, &raw_len);
    if (!raw) return 0;

    px = wsz_decode_image(raw, raw_len, &w, &h);
    /* Immediately release raw entry buffer to keep PSP-1000 RAM footprint tiny */
    free(raw);

    if (!px || w <= 0 || h <= 0) {
        free(px);
        return 0;
    }

    out_surf->w  = w;
    out_surf->h  = h;
    out_surf->px = px;
    return 1;
}

int wsz_load_surface_from_zip(const char *wsz_path, const char *basename_target,
                              WszSurface *out_surf)
{
    WszArchive *arc;
    int ok;
    if (!out_surf) return 0;
    out_surf->w  = 0;
    out_surf->h  = 0;
    out_surf->px = NULL;

    arc = wsz_archive_open(wsz_path);
    if (!arc) return 0;
    ok = wsz_archive_load_image(arc, basename_target, out_surf);
    wsz_archive_close(arc);
    return ok;
}

void wsz_free_surface(WszSurface *s)
{
    if (!s) return;
    free(s->px);
    s->px = NULL;
    s->w  = 0;
    s->h  = 0;
}

/* -------------------------------------------------------------------------
 * Winamp viscolor.txt & pledit.txt Parsers with Classic Fallbacks
 * ------------------------------------------------------------------------- */

static const uint8_t k_default_viscolor[24][3] = {
    {   0,   0,   0 }, /* 0: black background */
    {  24,  33,  41 }, /* 1: grid dots */
    { 239,  49,  16 }, /* 2: top of spec (red-orange) */
    { 206,  41,  16 }, /* 3 */
    { 214,  90,   0 }, /* 4 */
    { 214, 102,   0 }, /* 5 */
    { 214, 115,   0 }, /* 6 */
    { 198, 123,   8 }, /* 7 */
    { 222, 165,  24 }, /* 8 */
    { 214, 181,  33 }, /* 9 */
    { 189, 222,  41 }, /* 10 */
    { 148, 222,  33 }, /* 11 */
    {  41, 206,  16 }, /* 12 */
    {  50, 190,  16 }, /* 13 */
    {  57, 181,  16 }, /* 14 */
    {  49, 156,   8 }, /* 15 */
    {  41, 148,   0 }, /* 16 */
    {  24, 132,   8 }, /* 17: bottom of spec (deep green) */
    { 255, 255, 255 }, /* 18: osc 1 */
    { 214, 214, 222 }, /* 19: osc 2 */
    { 181, 189, 189 }, /* 20: osc 3 */
    { 160, 170, 175 }, /* 21: osc 4 */
    { 148, 156, 165 }, /* 22: osc 5 */
    { 150, 150, 150 }  /* 23: analyzer peak dots */
};

static void parse_viscolor_txt(const char *txt, WszPalette *pal)
{
    const char *p = txt;
    int idx = 0;

    while (p && *p && idx < 24) {
        const char *eol = strpbrk(p, "\r\n");
        size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
        char line[128];
        int nums[3] = { -1, -1, -1 };
        int ncnt = 0;
        const char *s;

        if (line_len >= sizeof(line)) line_len = sizeof(line) - 1;
        memcpy(line, p, line_len);
        line[line_len] = '\0';

        /* Strip comments starting with '//' or ';' or '#' */
        {
            char *c1 = strstr(line, "//");
            char *c2 = strchr(line, ';');
            if (c1) *c1 = '\0';
            if (c2) *c2 = '\0';
        }

        s = line;
        while (*s && ncnt < 3) {
            while (*s && !isdigit((unsigned char)*s)) s++;
            if (!*s) break;
            nums[ncnt] = atoi(s);
            if (nums[ncnt] < 0)   nums[ncnt] = 0;
            if (nums[ncnt] > 255) nums[ncnt] = 255;
            ncnt++;
            while (*s && isdigit((unsigned char)*s)) s++;
        }

        if (ncnt == 3) {
            pal->viscolor[idx] = RGBA(nums[0], nums[1], nums[2], 255);
            idx++;
        }

        if (!eol) break;
        p = eol + 1;
        if (*eol == '\r' && *p == '\n') p++;
    }
}

static int parse_pledit_hex(const char *val, uint32_t *out_col)
{
    unsigned int v = 0;
    int digits = 0;

    if (!val || !out_col) return 0;
    while (*val == ' ' || *val == '\t' || *val == '"' || *val == '\'')
        val++;
    if (*val == '#') val++;
    else if (val[0] == '0' && (val[1] == 'x' || val[1] == 'X')) val += 2;

    while (*val && digits < 6) {
        char c = *val;
        int nib;
        if (c >= '0' && c <= '9')      nib = c - '0';
        else if (c >= 'a' && c <= 'f') nib = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') nib = 10 + (c - 'A');
        else break;
        v = (v << 4) | (unsigned int)nib;
        digits++;
        val++;
    }

    if (digits == 6) {
        *out_col = RGBA((v >> 16) & 0xFFu, (v >> 8) & 0xFFu, v & 0xFFu, 255);
        return 1;
    }
    if (digits == 3) {
        *out_col = RGBA(((v >> 8) & 0xFu) * 17u,
                        ((v >> 4) & 0xFu) * 17u,
                        (v & 0xFu) * 17u, 255);
        return 1;
    }
    return 0;
}

static void parse_pledit_txt(const char *txt, WszPalette *pal)
{
    const char *p = txt;

    while (p && *p) {
        const char *eol = strpbrk(p, "\r\n");
        size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
        char line[128];
        char *eq;

        if (line_len >= sizeof(line)) line_len = sizeof(line) - 1;
        memcpy(line, p, line_len);
        line[line_len] = '\0';

        eq = strchr(line, '=');
        if (eq) {
            char *key = line;
            char *val = eq + 1;
            char *kend;
            uint32_t col;

            *eq = '\0';
            while (*key == ' ' || *key == '\t') key++;
            kend = key + strlen(key);
            while (kend > key && (kend[-1] == ' ' || kend[-1] == '\t'))
                *--kend = '\0';

            if (parse_pledit_hex(val, &col)) {
                if (strcasecmp(key, "Normal") == 0)
                    pal->pl_normal = col;
                else if (strcasecmp(key, "Current") == 0)
                    pal->pl_current = col;
                else if (strcasecmp(key, "NormalBG") == 0)
                    pal->pl_normal_bg = col;
                else if (strcasecmp(key, "SelectedBG") == 0)
                    pal->pl_selected_bg = col;
            }
        }

        if (!eol) break;
        p = eol + 1;
        if (*eol == '\r' && *p == '\n') p++;
    }
}

static uint32_t compute_surface_avg_color(const WszSurface *s)
{
    uint64_t sr = 0, sg = 0, sb = 0, cnt = 0;
    int x, y;
    if (!s || !s->px || s->w <= 0 || s->h <= 0)
        return RGBA(28, 32, 48, 255);

    for (y = 0; y < s->h; y += 2) {
        for (x = 0; x < s->w; x += 2) {
            uint32_t px = s->px[y * s->w + x];
            sr += px & 0xFFu;
            sg += (px >> 8) & 0xFFu;
            sb += (px >> 16) & 0xFFu;
            cnt++;
        }
    }
    if (cnt == 0) return RGBA(28, 32, 48, 255);
    return RGBA((uint32_t)(sr / cnt),
                (uint32_t)(sg / cnt),
                (uint32_t)(sb / cnt), 255);
}

static int px_luma_u32(uint32_t col)
{
    int r = (int)(col & 0xFFu);
    int g = (int)((col >> 8) & 0xFFu);
    int b = (int)((col >> 16) & 0xFFu);
    return (r * 77 + g * 150 + b * 29) >> 8;
}

static int px_rgb_dist(uint32_t a, uint32_t b)
{
    int dr = abs((int)(a & 0xFFu) - (int)(b & 0xFFu));
    int dg = abs((int)((a >> 8) & 0xFFu) - (int)((b >> 8) & 0xFFu));
    int db = abs((int)((a >> 16) & 0xFFu) - (int)((b >> 16) & 0xFFu));
    int m = dr;
    if (dg > m) m = dg;
    if (db > m) m = db;
    return m;
}

static int compute_rect_avg_luma(const WszSurface *s, int rx, int ry, int rw, int rh,
                                 int def_luma)
{
    uint64_t sum = 0, cnt = 0;
    int x, y, x1, y1;
    if (!s || !s->px || s->w <= 0 || s->h <= 0)
        return def_luma;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    x1 = (rx + rw > s->w) ? s->w : (rx + rw);
    y1 = (ry + rh > s->h) ? s->h : (ry + rh);
    for (y = ry; y < y1; y++) {
        for (x = rx; x < x1; x++) {
            sum += (uint64_t)px_luma_u32(s->px[y * s->w + x]);
            cnt++;
        }
    }
    return (cnt > 0) ? (int)(sum / cnt) : def_luma;
}

void wsz_archive_load_palette(WszArchive *arc, const WszSurface *main_bmp,
                              WszPalette *out_pal)
{
    int i, marquee_bg_luma;
    size_t len = 0;
    unsigned char *txt;

    if (!out_pal) return;

    /* 1. Initialize authentic Winamp 2.x default 24-color viscolor table */
    for (i = 0; i < 24; i++) {
        out_pal->viscolor[i] = RGBA(k_default_viscolor[i][0],
                                    k_default_viscolor[i][1],
                                    k_default_viscolor[i][2], 255);
    }

    out_pal->mb_avg_color = compute_surface_avg_color(main_bmp);

    /* 2. Default Winamp 2.x pledit.txt colors */
    out_pal->pl_normal      = RGBA(0x00, 0xFF, 0x00, 255); /* #00FF00 */
    out_pal->pl_current     = RGBA(0xFF, 0xFF, 0xFF, 255); /* #FFFFFF */
    out_pal->pl_normal_bg   = RGBA(0x00, 0x00, 0x00, 255); /* #000000 */
    out_pal->pl_selected_bg = RGBA(0x00, 0x00, 0xC6, 255); /* #0000C6 */

    /* 3. Load viscolor.txt if present */
    txt = wsz_arc_extract_exact(arc, "viscolor.txt", &len);
    if (txt) {
        parse_viscolor_txt((const char *)txt, out_pal);
        free(txt);
    }

    /* 4. Load pledit.txt if present */
    txt = wsz_arc_extract_exact(arc, "pledit.txt", &len);
    if (txt) {
        parse_pledit_txt((const char *)txt, out_pal);
        free(txt);
    }

    /* 5. Measure actual Marquee background luminance at (111, 24, 152x13) on main.bmp */
    marquee_bg_luma = compute_rect_avg_luma(main_bmp, 111, 24, 152, 13, 0);
    out_pal->text_color = out_pal->pl_normal;

    /* 6. Extract high-contrast glyph stroke color from text.(bmp/png/jpg) */
    {
        WszSurface text_bmp = {0};
        if (wsz_archive_load_image(arc, "text", &text_bmp) &&
            text_bmp.px && text_bmp.w > 0 && text_bmp.h > 0) {
            uint32_t text_bg = text_bmp.px[0];
            int best_votes = -1;
            int best_contrast = -1;
            uint32_t best_col = out_pal->text_color;
            int x, n = text_bmp.w * text_bmp.h;

            /* Find dominant background color along top border row y = 0 */
            for (x = 0; x < text_bmp.w; x++) {
                uint32_t cand = text_bmp.px[x];
                int votes = 0, k;
                for (k = 0; k < text_bmp.w; k++) {
                    if (px_rgb_dist(cand, text_bmp.px[k]) < 12)
                        votes++;
                }
                if (votes > best_votes) {
                    best_votes = votes;
                    text_bg    = cand;
                }
            }

            /* Pick glyph pixel with highest luminance contrast against marquee_bg_luma */
            for (i = 0; i < n; i++) {
                uint32_t px = text_bmp.px[i];
                int luma, contrast;
                if (px_rgb_dist(px, text_bg) < 24)
                    continue;
                luma     = px_luma_u32(px);
                contrast = abs(luma - marquee_bg_luma);
                if (contrast > best_contrast) {
                    best_contrast = contrast;
                    best_col      = px | 0xFF000000u;
                }
            }
            if (best_contrast >= 40)
                out_pal->text_color = best_col;
            wsz_free_surface(&text_bmp);
        }
    }

    /* 7. Final contrast safety guarantee for both light skins (Rei Ayanami) and dark skins */
    if (abs(px_luma_u32(out_pal->text_color) - marquee_bg_luma) < 75) {
        int c_curr = abs(px_luma_u32(out_pal->pl_current) - marquee_bg_luma);
        int c_norm = abs(px_luma_u32(out_pal->pl_normal)  - marquee_bg_luma);
        uint32_t alt = (c_curr >= c_norm) ? out_pal->pl_current : out_pal->pl_normal;
        if (abs(px_luma_u32(alt) - marquee_bg_luma) >= 75) {
            out_pal->text_color = alt;
        } else {
            out_pal->text_color = (marquee_bg_luma > 140)
                                  ? RGBA(24, 20, 48, 255)
                                  : RGBA(255, 255, 255, 255);
        }
    }
}

void wsz_load_palette_from_zip(const char *wsz_path, const WszSurface *main_bmp,
                               WszPalette *out_pal)
{
    WszArchive *arc = wsz_archive_open(wsz_path);
    wsz_archive_load_palette(arc, main_bmp, out_pal);
    wsz_archive_close(arc);
}

/* -------------------------------------------------------------------------
 * Nearest-Neighbor Pixel-Perfect Composition Primitives
 * ------------------------------------------------------------------------- */

int wsz_surface_create(WszSurface *s, int w, int h, uint32_t fill_color)
{
    int i, n;
    if (!s || w <= 0 || h <= 0) return 0;
    s->w  = w;
    s->h  = h;
    s->px = (uint32_t *)malloc((size_t)w * h * 4);
    if (!s->px) {
        s->w = s->h = 0;
        return 0;
    }
    n = w * h;
    for (i = 0; i < n; i++)
        s->px[i] = fill_color;
    return 1;
}

void wsz_fill_rect(WszSurface *dst, int dx, int dy, int dw, int dh,
                   uint32_t color)
{
    int x0, y0, x1, y1, x, y;
    unsigned int sa;

    if (!dst || !dst->px || dw <= 0 || dh <= 0) return;
    x0 = (dx < 0) ? 0 : dx;
    y0 = (dy < 0) ? 0 : dy;
    x1 = (dx + dw > dst->w) ? dst->w : (dx + dw);
    y1 = (dy + dh > dst->h) ? dst->h : (dy + dh);
    if (x1 <= x0 || y1 <= y0) return;

    sa = (color >> 24) & 0xFFu;
    if (sa == 0) return;

    if (sa == 255) {
        for (y = y0; y < y1; y++) {
            uint32_t *row = dst->px + (size_t)y * dst->w;
            for (x = x0; x < x1; x++)
                row[x] = color;
        }
    } else {
        unsigned int sr = color & 0xFFu;
        unsigned int sg = (color >> 8) & 0xFFu;
        unsigned int sb = (color >> 16) & 0xFFu;
        unsigned int inv = 255u - sa;
        for (y = y0; y < y1; y++) {
            uint32_t *row = dst->px + (size_t)y * dst->w;
            for (x = x0; x < x1; x++) {
                uint32_t d = row[x];
                unsigned int dr = (sr * sa + (d & 0xFFu) * inv) / 255u;
                unsigned int dg = (sg * sa + ((d >> 8) & 0xFFu) * inv) / 255u;
                unsigned int db = (sb * sa + ((d >> 16) & 0xFFu) * inv) / 255u;
                row[x] = RGBA(dr, dg, db, 255);
            }
        }
    }
}

void wsz_bevel_rect(WszSurface *dst, int dx, int dy, int dw, int dh,
                    uint32_t hi, uint32_t lo)
{
    if (dw <= 1 || dh <= 1) return;
    wsz_fill_rect(dst, dx,          dy,          dw, 1,  hi);
    wsz_fill_rect(dst, dx,          dy,          1,  dh, hi);
    wsz_fill_rect(dst, dx,          dy + dh - 1, dw, 1,  lo);
    wsz_fill_rect(dst, dx + dw - 1, dy,          1,  dh, lo);
}

void wsz_blit_nn(WszSurface *dst, int dx, int dy, int dw, int dh,
                 const WszSurface *src, int sx, int sy, int sw, int sh)
{
    int x, y;
    if (!dst || !dst->px || !src || !src->px) return;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;

    for (y = 0; y < dh; y++) {
        int py = dy + y;
        int src_y;
        const uint32_t *srow;
        uint32_t *drow;

        if (py < 0 || py >= dst->h) continue;
        src_y = sy + (y * sh) / dh;
        if (src_y < 0 || src_y >= src->h) continue;

        srow = src->px + (size_t)src_y * src->w;
        drow = dst->px + (size_t)py * dst->w;

        for (x = 0; x < dw; x++) {
            int px = dx + x;
            int src_x;
            uint32_t col;
            unsigned int a;

            if (px < 0 || px >= dst->w) continue;
            src_x = sx + (x * sw) / dw;
            if (src_x < 0 || src_x >= src->w) continue;

            col = srow[src_x];
            a = (col >> 24) & 0xFFu;
            if (a == 255) {
                drow[px] = col;
            } else if (a > 0) {
                uint32_t d = drow[px];
                unsigned int inv = 255u - a;
                unsigned int r = ((col & 0xFFu) * a + (d & 0xFFu) * inv) / 255u;
                unsigned int g = (((col >> 8) & 0xFFu) * a + ((d >> 8) & 0xFFu) * inv) / 255u;
                unsigned int b = (((col >> 16) & 0xFFu) * a + ((d >> 16) & 0xFFu) * inv) / 255u;
                drow[px] = RGBA(r, g, b, 255);
            }
        }
    }
}

void wsz_tile_nn(WszSurface *dst, int dx, int dy, int dw, int dh,
                 const WszSurface *src, int sx, int sy, int sw, int sh)
{
    int x, y;
    if (!dst || !dst->px || !src || !src->px) return;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;

    for (y = 0; y < dh; y++) {
        int py = dy + y;
        int src_y = sy + (y % sh);
        const uint32_t *srow;
        uint32_t *drow;

        if (py < 0 || py >= dst->h) continue;
        if (src_y < 0 || src_y >= src->h) continue;
        srow = src->px + (size_t)src_y * src->w;
        drow = dst->px + (size_t)py * dst->w;

        for (x = 0; x < dw; x++) {
            int px = dx + x;
            int src_x = sx + (x % sw);
            if (px < 0 || px >= dst->w) continue;
            if (src_x < 0 || src_x >= src->w) continue;
            drow[px] = srow[src_x];
        }
    }
}

Texture *wsz_surface_to_texture(const WszSurface *s)
{
    Texture *t;
    int x, y;
    int dw, dh;

    if (!s || !s->px || s->w <= 0 || s->h <= 0)
        return NULL;

    dw = s->w;
    dh = s->h;
    if (dw > 512 || dh > 512) {
        if (dw >= dh) {
            dh = (dh * 512 + dw / 2) / dw;
            dw = 512;
        } else {
            dw = (dw * 512 + dh / 2) / dh;
            dh = 512;
        }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
    }

    t = tex_create(dw, dh);
    if (!t) return NULL;

    if (dw == s->w && dh == s->h) {
        for (y = 0; y < dh; y++) {
            memcpy(t->data + (size_t)y * t->tw,
                   s->px + (size_t)y * s->w,
                   (size_t)dw * 4);
            if (t->w < t->tw)
                t->data[y * t->tw + t->w] = t->data[y * t->tw + (t->w - 1)];
        }
    } else {
        for (y = 0; y < dh; y++) {
            int sy = (y * s->h) / dh;
            const uint32_t *srow = s->px + (size_t)sy * s->w;
            uint32_t *drow = t->data + (size_t)y * t->tw;
            for (x = 0; x < dw; x++) {
                int sx = (x * s->w) / dw;
                drow[x] = srow[sx];
            }
            if (t->w < t->tw)
                drow[t->w] = drow[t->w - 1];
        }
    }
    if (t->h < t->th) {
        for (x = 0; x < t->w; x++)
            t->data[t->h * t->tw + x] = t->data[(t->h - 1) * t->tw + x];
        if (t->w < t->tw)
            t->data[t->h * t->tw + t->w] = t->data[(t->h - 1) * t->tw + (t->w - 1)];
    }

    tex_upload(t);
    return t;
}
