#ifndef _PVZ_PAK_TOOL_H
#define _PVZ_PAK_TOOL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*pvz_pak_progress_cb_t)(int done_files, int total_files,
                                      const char* current_name, void* user);

/* Unpacks a PopCap main.pak (XOR 0xF7, magic 0xBAC04AC0, version 0) into out_dir
 * using a 64 KiB streaming buffer (low RAM usage).
 * Returns number of extracted files on success, or < 0 on error. */
int pvz_pak_unpack(const char* pak_path, const char* out_dir,
                   pvz_pak_progress_cb_t cb, void* user);

/* Packs all files recursively under src_dir into a valid PopCap main.pak
 * (XOR 0xF7, magic 0xBAC04AC0, version 0) using a 64 KiB streaming buffer.
 * Returns number of packed files on success, or < 0 on error. */
int pvz_pak_pack(const char* src_dir, const char* pak_path,
                 pvz_pak_progress_cb_t cb, void* user);

#ifdef __cplusplus
}
#endif

#endif /* _PVZ_PAK_TOOL_H */
