#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <pspkernel.h>
#include "fatread.h"

#define FAT_MAX_FULL_TABLE_BYTES (4 * 1024 * 1024)
#define FAT_WIN_BYTES            (64 * 1024)
#define FAT_MAX_DIR_CHAIN        4096

static int       fwVersion        = 0;
static int       fat_inited       = 0;
static int       fat_init_tried   = 0;
static int       fatfd            = -1;
static t_fat_dbr dbr;
static t_fat_mbr mbr;
static u32      *fat_table        = NULL;
static u32       fat_entry_count  = 0;
static u8       *fat_win_buf      = NULL;
static u64       fat_win_off      = (u64)-1;
static u32       fat_win_valid    = 0;
static u64       dbr_pos          = 0;
static u64       fat_pos          = 0;
static u32       fat_table_bytes  = 0;
static u64       root_pos         = 0;
static u64       data_pos         = 0;
static u64       bytes_per_clus   = 0;
static u32       loadcount        = 0;
static u32       clus_max         = 0;
static enum {
    fat12,
    fat16,
    fat32
} fat_type = fat16;

static int ci_str_eq(const char *a, const char *b)
{
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d != 0) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int ci_str_neq(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        int d = tolower((unsigned char)a[i]) - tolower((unsigned char)b[i]);
        if (d != 0) return d;
        if (a[i] == '\0') return 0;
    }
    return 0;
}

static int is_valid_dbr(const t_fat_dbr *d)
{
    u32 bps = d->bytes_per_sec;
    u32 spc = d->sec_per_clus;
    if (d->ending_flag != 0xAA55)
        return 0;
    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096)
        return 0;
    if (spc == 0 || (spc & (spc - 1)) != 0)
        return 0;
    if (d->reserved_sec == 0 || d->num_fats == 0)
        return 0;
    if (d->total_sec == 0 && d->big_total_sec == 0)
        return 0;
    if (d->sec_per_fat == 0 && d->ufat.fat32.sec_per_fat == 0)
        return 0;
    return 1;
}

/* Converts UTF-16LE code units directly to standard UTF-8 (BMP + surrogate pairs).
 * Never passes through Shift-JIS/CP932 or GBK codepages. */
static int utf16le_to_utf8(const u16 *src, int max_units, char *dst, int dst_size)
{
    int i = 0;
    int o = 0;

    if (!dst || dst_size <= 0) return 0;
    dst[0] = '\0';
    if (!src || max_units <= 0) return 0;

    while (i < max_units) {
        u32 cp = src[i++];
        if (cp == 0x0000 || cp == 0xFFFF)
            break;

        /* Handle UTF-16 surrogate pairs (U+10000 .. U+10FFFF) */
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (i < max_units) {
                u32 lo = src[i];
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                    i++;
                } else {
                    cp = 0xFFFDu;
                }
            } else {
                cp = 0xFFFDu;
            }
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            cp = 0xFFFDu;
        }

        if (cp < 0x80u) {
            if (o + 1 >= dst_size) break;
            dst[o++] = (char)cp;
        } else if (cp < 0x800u) {
            if (o + 2 >= dst_size) break;
            dst[o++] = (char)(0xC0u | (cp >> 6));
            dst[o++] = (char)(0x80u | (cp & 0x3Fu));
        } else if (cp < 0x10000u) {
            if (o + 3 >= dst_size) break;
            dst[o++] = (char)(0xE0u | (cp >> 12));
            dst[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[o++] = (char)(0x80u | (cp & 0x3Fu));
        } else {
            if (o + 4 >= dst_size) break;
            dst[o++] = (char)(0xF0u | (cp >> 18));
            dst[o++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            dst[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[o++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }

    dst[o] = '\0';
    return o > 0;
}

int fat_init(int devkitVersion)
{
    int p;
    int found_dbr = 0;

    fwVersion = devkitVersion;
    fat_init_tried = 1;
    fat_inited = 0;

    fatfd = sceIoOpen("msstor:", PSP_O_RDONLY, 0777);
    if (fatfd < 0)
        return 0;

    if (sceIoRead(fatfd, &mbr, sizeof(mbr)) != (int)sizeof(mbr)) {
        sceIoClose(fatfd);
        fatfd = -1;
        return 0;
    }

    for (p = 0; p < 4; p++) {
        if (mbr.dpt[p].start_sec > 0) {
            dbr_pos = (u64)mbr.dpt[p].start_sec * 0x200ULL;
            if (sceIoLseek(fatfd, (SceOff)dbr_pos, PSP_SEEK_SET) == (SceOff)dbr_pos &&
                sceIoRead(fatfd, &dbr, sizeof(dbr)) == (int)sizeof(dbr) &&
                is_valid_dbr(&dbr)) {
                found_dbr = 1;
                break;
            }
        }
    }

    if (!found_dbr) {
        dbr_pos = 0;
        if (sceIoLseek(fatfd, 0, PSP_SEEK_SET) != 0 ||
            sceIoRead(fatfd, &dbr, sizeof(dbr)) != (int)sizeof(dbr) ||
            !is_valid_dbr(&dbr)) {
            sceIoClose(fatfd);
            fatfd = -1;
            return 0;
        }
    }

    {
        u64 total_sec = (dbr.total_sec == 0) ? dbr.big_total_sec : dbr.total_sec;
        u64 fat_sec   = (dbr.sec_per_fat == 0) ? dbr.ufat.fat32.sec_per_fat : dbr.sec_per_fat;
        u64 root_sec  = ((u64)dbr.root_entry * 32 + dbr.bytes_per_sec - 1) / dbr.bytes_per_sec;
        u64 reserved_and_fat = (u64)dbr.reserved_sec + ((u64)dbr.num_fats * fat_sec) + root_sec;
        u64 data_sec, data_clus;

        if (total_sec <= reserved_and_fat || dbr.sec_per_clus == 0) {
            sceIoClose(fatfd);
            fatfd = -1;
            return 0;
        }
        data_sec  = total_sec - reserved_and_fat;
        data_clus = data_sec / dbr.sec_per_clus;

        if (data_clus < 4085) {
            fat_type = fat12;
            clus_max = 0x0FF0;
        } else if (data_clus < 65525) {
            fat_type = fat16;
            clus_max = 0xFFF0;
        } else {
            fat_type = fat32;
            clus_max = 0x0FFFFFF0;
        }

        bytes_per_clus  = (u64)dbr.sec_per_clus * dbr.bytes_per_sec;
        fat_pos         = dbr_pos + (u64)dbr.reserved_sec * dbr.bytes_per_sec;
        fat_table_bytes = (u32)(fat_sec * dbr.bytes_per_sec);

        if (fat_type == fat32) {
            data_pos = dbr_pos + ((u64)dbr.ufat.fat32.sec_per_fat * dbr.num_fats + dbr.reserved_sec) * dbr.bytes_per_sec;
            root_pos = data_pos + bytes_per_clus * dbr.ufat.fat32.root_clus;
            fat_entry_count = fat_table_bytes / 4;
        } else {
            root_pos = dbr_pos + ((u64)dbr.num_fats * dbr.sec_per_fat + dbr.reserved_sec) * dbr.bytes_per_sec;
            data_pos = root_pos + (u64)dbr.root_entry * sizeof(t_fat_entry);
            if (fat_type == fat16)
                fat_entry_count = fat_table_bytes / 2;
            else
                fat_entry_count = (fat_table_bytes / 2) * 4 / 3;
        }
    }

    sceIoClose(fatfd);
    fatfd = -1;
    fat_inited = 1;
    return 1;
}

static int convert_table_fat12(void)
{
    u32 raw_bytes = (u32)dbr.sec_per_fat * dbr.bytes_per_sec;
    u16 *otable = (u16 *)malloc(raw_bytes);
    int i, j, entrycount;

    if (otable == NULL)
        return 0;
    memcpy(otable, fat_table, raw_bytes);
    entrycount = (int)(raw_bytes / sizeof(u16) * 4 / 3);
    free((void *)fat_table);
    fat_table = (u32 *)malloc(sizeof(u32) * (size_t)(entrycount + 4));
    if (fat_table == NULL) {
        free((void *)otable);
        return 0;
    }
    for (i = 0, j = 0; i < entrycount; i += 4, j += 3) {
        fat_table[i]     = otable[j] & 0x0FFF;
        fat_table[i + 1] = ((otable[j] >> 12) & 0x000F) | ((otable[j + 1] & 0x00FF) << 4);
        fat_table[i + 2] = ((otable[j + 1] >> 8) & 0x00FF) | ((otable[j + 2] & 0x000F) << 8);
        fat_table[i + 3] = otable[j + 2] >> 4;
    }
    fat_entry_count = (u32)entrycount;
    free((void *)otable);
    return 1;
}

static int convert_table_fat16(void)
{
    u32 raw_bytes = (u32)dbr.sec_per_fat * dbr.bytes_per_sec;
    u16 *otable = (u16 *)malloc(raw_bytes);
    int i, entrycount;

    if (otable == NULL)
        return 0;
    memcpy(otable, fat_table, raw_bytes);
    entrycount = (int)(raw_bytes / sizeof(u16));
    free((void *)fat_table);
    fat_table = (u32 *)malloc(sizeof(u32) * (size_t)entrycount);
    if (fat_table == NULL) {
        free((void *)otable);
        return 0;
    }
    for (i = 0; i < entrycount; i++)
        fat_table[i] = otable[i];
    fat_entry_count = (u32)entrycount;
    free((void *)otable);
    return 1;
}

static int fat_load_table(void)
{
    if (!fat_inited) {
        if (!fat_init_tried)
            fat_init(sceKernelDevkitVersion());
        if (!fat_inited)
            return 0;
    }
    if (loadcount > 0) {
        loadcount++;
        return 1;
    }

    fatfd = sceIoOpen("msstor:", PSP_O_RDONLY, 0777);
    if (fatfd < 0)
        return 0;

    /* Try loading the full FAT table in RAM when <= 4 MB (always for FAT12/FAT16) */
    if (fat_type != fat32 || fat_table_bytes <= FAT_MAX_FULL_TABLE_BYTES) {
        fat_table = (u32 *)malloc(fat_table_bytes);
        if (fat_table != NULL) {
            if (sceIoLseek(fatfd, (SceOff)fat_pos, PSP_SEEK_SET) == (SceOff)fat_pos &&
                sceIoRead(fatfd, fat_table, fat_table_bytes) == (int)fat_table_bytes) {
                if (fat_type == fat12) {
                    if (!convert_table_fat12()) {
                        free(fat_table);
                        fat_table = NULL;
                    }
                } else if (fat_type == fat16) {
                    if (!convert_table_fat16()) {
                        free(fat_table);
                        fat_table = NULL;
                    }
                } else {
                    u32 i;
                    for (i = 0; i < fat_entry_count; i++)
                        fat_table[i] &= 0x0FFFFFFFu;
                }
            } else {
                free(fat_table);
                fat_table = NULL;
            }
        }
    }

    /* Fallback to a 64 KB paged FAT window for very large FAT32 cards (>32 GB) */
    if (fat_table == NULL) {
        if (fat_type == fat12) {
            sceIoClose(fatfd);
            fatfd = -1;
            return 0;
        }
        fat_win_buf = (u8 *)malloc(FAT_WIN_BYTES);
        if (fat_win_buf == NULL) {
            sceIoClose(fatfd);
            fatfd = -1;
            return 0;
        }
        fat_win_off   = (u64)-1;
        fat_win_valid = 0;
    }

    loadcount = 1;
    return 1;
}

static void fat_free_table(void)
{
    if (loadcount > 0) {
        loadcount--;
        if (loadcount > 0)
            return;
        if (fat_table != NULL) {
            free((void *)fat_table);
            fat_table = NULL;
        }
        if (fat_win_buf != NULL) {
            free((void *)fat_win_buf);
            fat_win_buf = NULL;
            fat_win_off = (u64)-1;
            fat_win_valid = 0;
        }
        if (fatfd >= 0) {
            sceIoClose(fatfd);
            fatfd = -1;
        }
    }
}

void fat_scan_begin(void)
{
    (void)fat_load_table();
}

void fat_scan_end(void)
{
    fat_free_table();
}

static u32 fat_next_clus(u32 clus)
{
    if (clus >= fat_entry_count)
        return 0;
    if (fat_table != NULL)
        return fat_table[clus];

    if (fat_win_buf != NULL && fatfd >= 0) {
        u32 esize = (fat_type == fat32) ? 4u : 2u;
        u64 byte_off = (u64)clus * esize;
        u64 win_base = byte_off & ~((u64)FAT_WIN_BYTES - 1ULL);
        u32 in_win   = (u32)(byte_off - win_base);

        if (win_base != fat_win_off || in_win + esize > fat_win_valid) {
            SceOff disk_pos = (SceOff)(fat_pos + win_base);
            int rd;
            if (sceIoLseek(fatfd, disk_pos, PSP_SEEK_SET) != disk_pos)
                return 0;
            rd = sceIoRead(fatfd, fat_win_buf, FAT_WIN_BYTES);
            if (rd < (int)(in_win + esize))
                return 0;
            fat_win_off   = win_base;
            fat_win_valid = (u32)rd;
        }
        if (fat_type == fat32) {
            u32 v;
            memcpy(&v, fat_win_buf + in_win, 4);
            return v & 0x0FFFFFFFu;
        } else {
            u16 v;
            memcpy(&v, fat_win_buf + in_win, 2);
            return (u32)v;
        }
    }
    return 0;
}

static u8 fat_calc_chksum(p_fat_entry info)
{
    u8 *n = (u8 *)&info->norm.filename[0];
    u8 chksum = 0;
    u32 i;
    for (i = 0; i < 11; i++)
        chksum = ((chksum & 1) ? 0x80 : 0) + (chksum >> 1) + n[i];
    return chksum;
}

static int fat_dir_list(u32 clus, u32 *count, p_fat_entry *entrys)
{
    if (clus == 0)
        return 0;
    if (clus < 2) {
        u32 nbytes;
        if (dbr.root_entry == 0)
            return 0;
        *count = dbr.root_entry;
        nbytes = (*count) * (u32)sizeof(t_fat_entry);
        *entrys = (p_fat_entry)malloc(nbytes);
        if (*entrys == NULL)
            return 0;
        if (sceIoLseek(fatfd, (SceOff)root_pos, PSP_SEEK_SET) != (SceOff)root_pos ||
            sceIoRead(fatfd, *entrys, nbytes) != (int)nbytes) {
            free((void *)*entrys);
            *entrys = NULL;
            return 0;
        }
    } else {
        u32 c2 = clus;
        u32 nclus = 1;
        u32 epc, ep = 0;
        u32 next = fat_next_clus(c2);

        if (next < 2)
            return 0;
        while (next < clus_max && next > 1 && nclus < FAT_MAX_DIR_CHAIN) {
            c2 = next;
            nclus++;
            next = fat_next_clus(c2);
        }

        epc = (u32)(bytes_per_clus / sizeof(t_fat_entry));
        *count = nclus * epc;
        *entrys = (p_fat_entry)malloc((*count) * sizeof(t_fat_entry));
        if (*entrys == NULL)
            return 0;

        c2 = clus;
        nclus = 0;
        do {
            u64 epos = data_pos + (u64)(c2 - 2) * bytes_per_clus;
            if (sceIoLseek(fatfd, (SceOff)epos, PSP_SEEK_SET) != (SceOff)epos ||
                sceIoRead(fatfd, &(*entrys)[ep], (u32)bytes_per_clus) != (int)bytes_per_clus) {
                free((void *)*entrys);
                *entrys = NULL;
                return 0;
            }
            ep += epc;
            nclus++;
            c2 = fat_next_clus(c2);
        } while (c2 < clus_max && c2 > 1 && nclus < FAT_MAX_DIR_CHAIN);
    }
    return 1;
}

static int fat_get_longname(p_fat_entry entrys, u32 cur, char *longnamestr)
{
    u16 chksum = fat_calc_chksum(&entrys[cur]);
    u32 j = cur;
    u16 longname[261];

    memset(longname, 0, sizeof(longname));
    while (j > 0) {
        u32 order, ppos, k;
        j--;
        if (entrys[j].norm.attr != 0x0F ||
            entrys[j].longfile.checksum != chksum ||
            entrys[j].norm.filename[0] == 0 ||
            (u8)entrys[j].norm.filename[0] == 0xE5)
            return 0;
        order = entrys[j].longfile.order & 0x3F;
        if (order == 0 || order > 20)
            return 0;
        ppos = (order - 1) * 13;
        for (k = 0; k < 5; k++)
            longname[ppos++] = entrys[j].longfile.uni_name[k];
        for (k = 0; k < 6; k++)
            longname[ppos++] = entrys[j].longfile.uni_name2[k];
        for (k = 0; k < 2; k++)
            longname[ppos++] = entrys[j].longfile.uni_name3[k];
        if ((entrys[j].longfile.order & 0x40) > 0)
            break;
    }
    if (entrys[j].norm.attr != 0x0F || (entrys[j].longfile.order & 0x40) == 0)
        return 0;

    return utf16le_to_utf8(longname, 260, longnamestr, 256);
}

static void fat_get_shortname(p_fat_entry entry, char *shortnamestr)
{
    static const int chartable[256] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  /* 0x00 */
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  /* 0x10 */
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  /* 0x20 */
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  /* 0x30 */
        0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  /* 0x40 */
        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0,  /* 0x50 */
        0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  /* 0x60 */
        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0,  /* 0x70 */
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    char *dst = shortnamestr;
    u32 i, namelen = 8, extlen = 3;
    u8 abit_name = (entry->norm.flag & 0x08) ? 0x20 : 0;
    u8 abit_ext  = (entry->norm.flag & 0x10) ? 0x20 : 0;

    while (namelen > 0 && entry->norm.filename[namelen - 1] == 0x20)
        namelen--;
    for (i = 0; i < namelen; i++) {
        u8 c = (u8)entry->norm.filename[i];
        if (i == 0 && c == 0x05)
            c = 0xE5;
        *dst++ = (char)(c | (chartable[c] ? abit_name : 0));
    }

    while (extlen > 0 && entry->norm.fileext[extlen - 1] == 0x20)
        extlen--;
    if (extlen > 0) {
        *dst++ = '.';
        for (i = 0; i < extlen; i++) {
            u8 c = (u8)entry->norm.fileext[i];
            *dst++ = (char)(c | (chartable[c] ? abit_ext : 0));
        }
    }
    *dst = '\0';
}

static int is_dot_entry(const p_fat_entry entry)
{
    if (entry->norm.filename[0] != '.')
        return 0;
    if (entry->norm.filename[1] == 0x20)
        return 1;
    if (entry->norm.filename[1] == '.' && entry->norm.filename[2] == 0x20)
        return 1;
    return 0;
}

int fat_locate(const char *name, char *sname, u32 clus, p_fat_entry info)
{
    u32 count = 0, i;
    p_fat_entry entrys = NULL;

    if (clus == 0)
        clus = (fat_type == fat32) ? dbr.ufat.fat32.root_clus : 1;

    if (!fat_dir_list(clus, &count, &entrys))
        return 0;

    for (i = 0; i < count; i++) {
        if (entrys[i].norm.filename[0] == 0)
            break;
        if ((u8)entrys[i].norm.filename[0] == 0xE5)
            continue;
        if ((entrys[i].norm.attr & FAT_FILEATTR_VOLUME) != 0)
            continue;
        if (is_dot_entry(&entrys[i]))
            continue;

        {
            char short_name[256];
            char long_name[256];
            int matched = 0;

            fat_get_shortname(&entrys[i], short_name);
            if (ci_str_eq(name, short_name)) {
                matched = 1;
            } else if (fat_get_longname(entrys, i, long_name) &&
                       ci_str_eq(name, long_name)) {
                matched = 1;
            }

            if (matched) {
                memcpy(info, &entrys[i], sizeof(t_fat_entry));
                free((void *)entrys);
                strcat(sname, short_name);
                if ((info->norm.attr & FAT_FILEATTR_DIRECTORY) > 0)
                    strcat(sname, "/");
                return 1;
            }
        }
    }

    free((void *)entrys);
    return 0;
}

static u32 fat_dir_clus(const char *dir, char *shortdir)
{
    char rdir[512];
    char *saveptr = NULL;
    char *partname;
    u32 clus;
    t_fat_entry entry;

    if (!fat_load_table() || fatfd < 0)
        return 0;

    strncpy(rdir, dir, sizeof(rdir) - 1);
    rdir[sizeof(rdir) - 1] = '\0';

    partname = strtok_r(rdir, "/\\", &saveptr);
    if (partname == NULL) {
        fat_free_table();
        return 0;
    }
    if (!ci_str_eq(partname, "ms0:") &&
        !ci_str_eq(partname, "fatms:") &&
        !ci_str_eq(partname, "fatms0:")) {
        fat_free_table();
        return 0;
    }

    strcpy(shortdir, partname);
    strcat(shortdir, "/");

    clus = (fat_type == fat32) ? dbr.ufat.fat32.root_clus : 1;
    partname = strtok_r(NULL, "/\\", &saveptr);
    while (partname != NULL) {
        if (partname[0] != '\0') {
            if (fat_locate(partname, shortdir, clus, &entry)) {
                if ((entry.norm.attr & FAT_FILEATTR_DIRECTORY) == 0) {
                    fat_free_table();
                    return 0;
                }
                clus = entry.norm.clus_high;
                clus = ((fat_type == fat32) ? (clus << 16) : 0) + entry.norm.clus;
            } else {
                fat_free_table();
                return 0;
            }
        }
        partname = strtok_r(NULL, "/\\", &saveptr);
    }

    fat_free_table();
    return clus;
}

u32 fat_readdir(const char *dir, char *sdir, p_fat_info *info)
{
    u32 clus, ecount = 0, count = 0, cur = 0, i;
    p_fat_entry entrys = NULL;

    *info = NULL;
    if (!fat_load_table() || fatfd < 0)
        return INVALID;

    clus = fat_dir_clus(dir, sdir);
    if (clus == 0) {
        fat_free_table();
        return INVALID;
    }

    if (!fat_dir_list(clus, &ecount, &entrys)) {
        fat_free_table();
        return INVALID;
    }

    for (i = 0; i < ecount; i++) {
        if (entrys[i].norm.filename[0] == 0)
            break;
        if ((entrys[i].norm.attr & FAT_FILEATTR_VOLUME) != 0 ||
            (u8)entrys[i].norm.filename[0] == 0xE5 ||
            is_dot_entry(&entrys[i]))
            continue;
        count++;
    }

    if (count == 0) {
        free(entrys);
        fat_free_table();
        return 0;
    }

    *info = (p_fat_info)malloc(count * sizeof(t_fat_info));
    if (*info == NULL) {
        free(entrys);
        fat_free_table();
        return INVALID;
    }

    for (i = 0; i < ecount && cur < count; i++) {
        p_fat_info inf;
        if (entrys[i].norm.filename[0] == 0)
            break;
        if ((entrys[i].norm.attr & FAT_FILEATTR_VOLUME) != 0 ||
            (u8)entrys[i].norm.filename[0] == 0xE5 ||
            is_dot_entry(&entrys[i]))
            continue;

        inf = &((*info)[cur]);
        memset(inf, 0, sizeof(*inf));
        fat_get_shortname(&entrys[i], inf->filename);
        if (!fat_get_longname(entrys, i, inf->longname) || inf->longname[0] == '\0')
            strcpy(inf->longname, inf->filename);

        inf->filesize = entrys[i].norm.filesize;
        inf->cdate    = entrys[i].norm.cr_date;
        inf->ctime    = entrys[i].norm.cr_time;
        inf->mdate    = entrys[i].norm.last_mod_date;
        inf->mtime    = entrys[i].norm.last_mod_time;
        inf->clus     = ((fat_type == fat32) ? (((u32)entrys[i].norm.clus_high) << 16) : 0) + entrys[i].norm.clus;
        inf->attr     = entrys[i].norm.attr;
        cur++;
    }

    free(entrys);
    fat_free_table();
    return cur;
}

void fat_free(void)
{
    if (fat_table != NULL) {
        free((void *)fat_table);
        fat_table = NULL;
    }
    if (fat_win_buf != NULL) {
        free((void *)fat_win_buf);
        fat_win_buf = NULL;
        fat_win_off = (u64)-1;
        fat_win_valid = 0;
    }
    if (fatfd >= 0) {
        sceIoClose(fatfd);
        fatfd = -1;
    }
    memset(&dbr, 0, sizeof(dbr));
    memset(&mbr, 0, sizeof(mbr));
    root_pos = 0;
    data_pos = 0;
    fat_pos = 0;
    fat_table_bytes = 0;
    fat_entry_count = 0;
    bytes_per_clus = 0;
    loadcount = 0;
    clus_max = 0;
    fat_type = fat16;
    fat_inited = 0;
    fat_init_tried = 0;
}

static int is_ms0_path(const char *path)
{
    if (!path) return 0;
    if (ci_str_neq(path, "ms0:", 4) == 0)    return 1;
    if (ci_str_neq(path, "fatms:", 6) == 0)  return 1;
    if (ci_str_neq(path, "fatms0:", 7) == 0) return 1;
    return 0;
}

static void join_short_path(char *out, int outsz, const char *dir, const char *name)
{
    int n = (int)strlen(dir);
    if (n > 0 && dir[n - 1] == '/')
        snprintf(out, (size_t)outsz, "%s%s", dir, name);
    else
        snprintf(out, (size_t)outsz, "%s/%s", dir, name);
}

int fatdir_open(FatDir *d, const char *dir)
{
    if (!d || !dir || !dir[0]) return -1;
    memset(d, 0, sizeof(*d));
    d->dfd = -1;

    if (is_ms0_path(dir)) {
        if (!fat_init_tried)
            fat_init(sceKernelDevkitVersion());
        if (fat_inited) {
            u32 cnt = fat_readdir(dir, d->base_short_dir, &d->fat_list);
            if (cnt != INVALID) {
                int slen = (int)strlen(d->base_short_dir);
                while (slen > 0 && d->base_short_dir[slen - 1] == '/' &&
                       !(slen == 5 && d->base_short_dir[3] == ':')) {
                    d->base_short_dir[--slen] = '\0';
                }
                d->use_raw_fat = 1;
                d->fat_count   = cnt;
                d->fat_index   = 0;
                return 0;
            }
            /* Directory does not exist on ms0: */
            return -1;
        }
    }

    /* Fallback for ef0: or PPSSPP emulator without msstor: block device */
    d->dfd = sceIoDopen(dir);
    if (d->dfd < 0)
        return -1;
    strncpy(d->base_short_dir, dir, sizeof(d->base_short_dir) - 1);
    d->base_short_dir[sizeof(d->base_short_dir) - 1] = '\0';
    d->use_raw_fat = 0;
    return 0;
}

static u32 fnv_bytes_u32(const void *p, int n)
{
    const u8 *b = (const u8 *)p;
    u32 h = 2166136261u;
    int i;
    for (i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

int fatdir_read(FatDir *d, FatDirEntry *out)
{
    if (!d || !out) return 0;

    if (d->use_raw_fat) {
        p_fat_info inf;
        if (d->fat_index >= d->fat_count || !d->fat_list)
            return 0;
        inf = &d->fat_list[d->fat_index++];

        strncpy(out->short_name, inf->filename, sizeof(out->short_name) - 1);
        out->short_name[sizeof(out->short_name) - 1] = '\0';

        strncpy(out->long_name, inf->longname, sizeof(out->long_name) - 1);
        out->long_name[sizeof(out->long_name) - 1] = '\0';

        join_short_path(out->short_path, (int)sizeof(out->short_path),
                        d->base_short_dir, out->short_name);
        out->filesize  = inf->filesize;
        out->mtime_sig = ((u32)inf->mdate << 16) | (u32)inf->mtime;
        out->is_dir    = (inf->attr & FAT_FILEATTR_DIRECTORY) ? 1 : 0;
        return 1;
    }

    if (d->dfd >= 0) {
        SceIoDirent de;
        for (;;) {
            memset(&de, 0, sizeof(de));
            if (sceIoDread(d->dfd, &de) <= 0)
                return 0;
            if (strcmp(de.d_name, ".") == 0 || strcmp(de.d_name, "..") == 0)
                continue;

            strncpy(out->short_name, de.d_name, sizeof(out->short_name) - 1);
            out->short_name[sizeof(out->short_name) - 1] = '\0';

            strncpy(out->long_name, de.d_name, sizeof(out->long_name) - 1);
            out->long_name[sizeof(out->long_name) - 1] = '\0';

            join_short_path(out->short_path, (int)sizeof(out->short_path),
                            d->base_short_dir, de.d_name);
            out->filesize  = (u32)de.d_stat.st_size;
            out->mtime_sig = fnv_bytes_u32(&de.d_stat.sce_st_mtime,
                                           (int)sizeof(de.d_stat.sce_st_mtime));
            out->is_dir    = FIO_S_ISDIR(de.d_stat.st_mode) ||
                             FIO_SO_ISDIR(de.d_stat.st_attr) ||
                             ((de.d_stat.st_attr & 0x10) != 0);
            return 1;
        }
    }

    return 0;
}

void fatdir_close(FatDir *d)
{
    if (!d) return;
    if (d->fat_list) {
        free(d->fat_list);
        d->fat_list = NULL;
    }
    if (d->dfd >= 0) {
        sceIoDclose(d->dfd);
        d->dfd = -1;
    }
    d->fat_count   = 0;
    d->fat_index   = 0;
    d->use_raw_fat = 0;
}
