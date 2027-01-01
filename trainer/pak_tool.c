/*
 * Standalone Streaming PopCap PAK (XOR 0xF7, magic 0xBAC04AC0, v0) Unpacker & Packer
 * Works both on Pixel Neko OS (libpxec + pxe_fs_listdir/pxe_mkdir) and POSIX hosts.
 */

#include "pak_tool.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __PIXEL_NEKO__
#include <pxe/fs.h>
#define PAK_PATH_SEP '\\'
#else
#include <dirent.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define PAK_PATH_SEP '\\'
#else
#define PAK_PATH_SEP '/'
#endif
#endif

#define PAK_XOR_KEY    0xF7u
#define PAK_MAGIC      0xBAC04AC0u
#define PAK_IO_BUF_SZ  65536u
#define PAK_MAX_FILES  8192

typedef struct {
    char     rel_path[256]; /* backslash-separated relative path inside pak */
    char     full_path[512];
    uint32_t size;
    uint64_t filetime;
} pak_entry_t;

static void xor_buf(uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) p[i] ^= PAK_XOR_KEY;
}

static size_t fread_xor(void* dst, size_t n, FILE* f) {
    size_t got = fread(dst, 1, n, f);
    if (got > 0) xor_buf((uint8_t*)dst, got);
    return got;
}

static int fwrite_xor(const void* src, size_t n, FILE* f, uint8_t* scratch) {
    const uint8_t* p = (const uint8_t*)src;
    while (n > 0) {
        size_t chunk = n > PAK_IO_BUF_SZ ? PAK_IO_BUF_SZ : n;
        memcpy(scratch, p, chunk);
        xor_buf(scratch, chunk);
        if (fwrite(scratch, 1, chunk, f) != chunk) return -1;
        p += chunk;
        n -= chunk;
    }
    return 0;
}

static void mkdir_recursive(const char* path) {
    char tmp[512];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return;
    memcpy(tmp, path, len + 1);
    for (size_t i = 0; i < len; ++i) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            if (i == 0 || (i == 2 && tmp[1] == ':')) continue;
            char saved = tmp[i];
            tmp[i] = '\0';
#ifdef __PIXEL_NEKO__
            pxe_mkdir(tmp);
#elif defined(_WIN32)
            _mkdir(tmp);
#else
            mkdir(tmp, 0755);
#endif
            tmp[i] = saved;
        }
    }
#ifdef __PIXEL_NEKO__
    pxe_mkdir(tmp);
#elif defined(_WIN32)
    _mkdir(tmp);
#else
    mkdir(tmp, 0755);
#endif
}

static void ensure_parent_dir(const char* filepath) {
    char dir[512];
    size_t len = strlen(filepath);
    if (len == 0 || len >= sizeof(dir)) return;
    memcpy(dir, filepath, len + 1);
    for (size_t i = len; i > 0; --i) {
        if (dir[i - 1] == '/' || dir[i - 1] == '\\') {
            dir[i - 1] = '\0';
            mkdir_recursive(dir);
            return;
        }
    }
}

int pvz_pak_unpack(const char* pak_path, const char* out_dir,
                   pvz_pak_progress_cb_t cb, void* user) {
    if (!pak_path || !out_dir) return -1;
    FILE* fp = fopen(pak_path, "rb");
    if (!fp) return -2;

    uint32_t hdr[2] = {0, 0};
    if (fread_xor(hdr, 8, fp) != 8 || hdr[0] != PAK_MAGIC || hdr[1] != 0) {
        fclose(fp);
        return -3;
    }

    pak_entry_t* entries = (pak_entry_t*)calloc(PAK_MAX_FILES, sizeof(pak_entry_t));
    uint8_t* io_buf = (uint8_t*)malloc(PAK_IO_BUF_SZ);
    if (!entries || !io_buf) {
        free(entries);
        free(io_buf);
        fclose(fp);
        return -4;
    }

    int count = 0;
    for (;;) {
        uint8_t flags = 0;
        if (fread_xor(&flags, 1, fp) != 1) { count = -5; break; }
        if (flags & 0x80u) break;
        uint8_t nlen = 0;
        if (fread_xor(&nlen, 1, fp) != 1) { count = -5; break; }
        if (count >= PAK_MAX_FILES) { count = -6; break; }
        pak_entry_t* e = &entries[count];
        if (nlen > 0) {
            if (fread_xor(e->rel_path, nlen, fp) != nlen) { count = -5; break; }
        }
        e->rel_path[nlen] = '\0';
        uint8_t meta[12];
        if (fread_xor(meta, 12, fp) != 12) { count = -5; break; }
        memcpy(&e->size, meta, 4);
        memcpy(&e->filetime, meta + 4, 8);
        count++;
    }

    if (count < 0) {
        free(entries);
        free(io_buf);
        fclose(fp);
        return count;
    }

    mkdir_recursive(out_dir);
    for (int i = 0; i < count; ++i) {
        pak_entry_t* e = &entries[i];
        char dst[512];
        size_t dl = strlen(out_dir);
        int has_sep = (dl > 0 && (out_dir[dl - 1] == '/' || out_dir[dl - 1] == '\\'));
        snprintf(dst, sizeof(dst), "%s%s%s", out_dir, has_sep ? "" : "\\", e->rel_path);
        for (char* p = dst; *p; ++p) {
            if (*p == '/' || *p == '\\') *p = PAK_PATH_SEP;
        }
        ensure_parent_dir(dst);

        FILE* out = fopen(dst, "wb");
        if (!out) {
            /* Skip bytes so stream remains aligned */
            uint32_t rem = e->size;
            while (rem > 0) {
                size_t chunk = rem > PAK_IO_BUF_SZ ? PAK_IO_BUF_SZ : rem;
                if (fread(io_buf, 1, chunk, fp) != chunk) break;
                rem -= (uint32_t)chunk;
            }
            continue;
        }

        uint32_t rem = e->size;
        while (rem > 0) {
            size_t chunk = rem > PAK_IO_BUF_SZ ? PAK_IO_BUF_SZ : rem;
            size_t got = fread_xor(io_buf, chunk, fp);
            if (got == 0) break;
            fwrite(io_buf, 1, got, out);
            rem -= (uint32_t)got;
        }
        fclose(out);

        if (cb && ((i & 15) == 0 || i + 1 == count)) {
            cb(i + 1, count, e->rel_path, user);
        }
    }

    free(entries);
    free(io_buf);
    fclose(fp);
    return count;
}

static void collect_dir_recursive(const char* root_dir, const char* rel_prefix,
                                  pak_entry_t* entries, int* count) {
    if (*count >= PAK_MAX_FILES) return;
    char cur_dir[512];
    if (rel_prefix[0]) {
        snprintf(cur_dir, sizeof(cur_dir), "%s%c%s", root_dir, PAK_PATH_SEP, rel_prefix);
    } else {
        snprintf(cur_dir, sizeof(cur_dir), "%s", root_dir);
    }

#ifdef __PIXEL_NEKO__
    pxe_dirent_t* list = (pxe_dirent_t*)malloc(256 * sizeof(pxe_dirent_t));
    if (!list) return;
    int n = pxe_listdir(cur_dir, list, 256);
    for (int i = 0; i < n && *count < PAK_MAX_FILES; ++i) {
        const char* nm = list[i].name;
        if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'))) continue;
        char next_rel[256];
        if (rel_prefix[0]) snprintf(next_rel, sizeof(next_rel), "%s\\%s", rel_prefix, nm);
        else snprintf(next_rel, sizeof(next_rel), "%s", nm);

        if (list[i].is_dir) {
            collect_dir_recursive(root_dir, next_rel, entries, count);
        } else {
            pak_entry_t* e = &entries[*count];
            snprintf(e->rel_path, sizeof(e->rel_path), "%s", next_rel);
            snprintf(e->full_path, sizeof(e->full_path), "%s\\%s", cur_dir, nm);
            e->size = list[i].size;
            e->filetime = 0x01C9C38000000000ULL;
            (*count)++;
        }
    }
    free(list);
#else
    DIR* d = opendir(cur_dir);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && *count < PAK_MAX_FILES) {
        const char* nm = ent->d_name;
        if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'))) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s%c%s", cur_dir, PAK_PATH_SEP, nm);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        char next_rel[256];
        if (rel_prefix[0]) snprintf(next_rel, sizeof(next_rel), "%s\\%s", rel_prefix, nm);
        else snprintf(next_rel, sizeof(next_rel), "%s", nm);
        if (S_ISDIR(st.st_mode)) {
            collect_dir_recursive(root_dir, next_rel, entries, count);
        } else if (S_ISREG(st.st_mode)) {
            pak_entry_t* e = &entries[*count];
            snprintf(e->rel_path, sizeof(e->rel_path), "%s", next_rel);
            snprintf(e->full_path, sizeof(e->full_path), "%s", full);
            e->size = (uint32_t)st.st_size;
            e->filetime = 0x01C9C38000000000ULL;
            (*count)++;
        }
    }
    closedir(d);
#endif
}

int pvz_pak_pack(const char* src_dir, const char* pak_path,
                 pvz_pak_progress_cb_t cb, void* user) {
    if (!src_dir || !pak_path) return -1;
    pak_entry_t* entries = (pak_entry_t*)calloc(PAK_MAX_FILES, sizeof(pak_entry_t));
    uint8_t* io_buf = (uint8_t*)malloc(PAK_IO_BUF_SZ);
    uint8_t* xor_scratch = (uint8_t*)malloc(PAK_IO_BUF_SZ);
    if (!entries || !io_buf || !xor_scratch) {
        free(entries); free(io_buf); free(xor_scratch);
        return -2;
    }

    int count = 0;
    collect_dir_recursive(src_dir, "", entries, &count);
    if (count <= 0) {
        free(entries); free(io_buf); free(xor_scratch);
        return -3;
    }

    ensure_parent_dir(pak_path);
    FILE* out = fopen(pak_path, "wb");
    if (!out) {
        free(entries); free(io_buf); free(xor_scratch);
        return -4;
    }

    uint32_t hdr[2] = { PAK_MAGIC, 0 };
    if (fwrite_xor(hdr, 8, out, xor_scratch) != 0) {
        fclose(out); free(entries); free(io_buf); free(xor_scratch);
        return -5;
    }

    for (int i = 0; i < count; ++i) {
        pak_entry_t* e = &entries[i];
        uint8_t flags = 0;
        uint8_t nlen = (uint8_t)strlen(e->rel_path);
        uint8_t meta[12];
        memcpy(meta, &e->size, 4);
        memcpy(meta + 4, &e->filetime, 8);
        fwrite_xor(&flags, 1, out, xor_scratch);
        fwrite_xor(&nlen, 1, out, xor_scratch);
        fwrite_xor(e->rel_path, nlen, out, xor_scratch);
        fwrite_xor(meta, 12, out, xor_scratch);
    }
    uint8_t end_flag = 0x80u;
    fwrite_xor(&end_flag, 1, out, xor_scratch);

    for (int i = 0; i < count; ++i) {
        pak_entry_t* e = &entries[i];
        FILE* in = fopen(e->full_path, "rb");
        uint32_t rem = e->size;
        if (in) {
            while (rem > 0) {
                size_t chunk = rem > PAK_IO_BUF_SZ ? PAK_IO_BUF_SZ : rem;
                size_t got = fread(io_buf, 1, chunk, in);
                if (got == 0) break;
                fwrite_xor(io_buf, got, out, xor_scratch);
                rem -= (uint32_t)got;
            }
            fclose(in);
        }
        while (rem > 0) {
            size_t chunk = rem > PAK_IO_BUF_SZ ? PAK_IO_BUF_SZ : rem;
            memset(io_buf, 0, chunk);
            fwrite_xor(io_buf, chunk, out, xor_scratch);
            rem -= (uint32_t)chunk;
        }
        if (cb && ((i & 15) == 0 || i + 1 == count)) {
            cb(i + 1, count, e->rel_path, user);
        }
    }

    fclose(out);
    free(entries);
    free(io_buf);
    free(xor_scratch);
    return count;
}
