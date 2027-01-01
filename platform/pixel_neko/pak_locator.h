#ifndef _PVZ_PIXEL_NEKO_PAK_LOCATOR_H
#define _PVZ_PIXEL_NEKO_PAK_LOCATOR_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char main_pak_path[256];
    int  unlock_hidden_levels;  /* default 1: expose all 13 hidden mini-games & 4 hidden survival endless */
    int  unlock_all_modes;      /* default 1: unlock Mini-Games, Puzzle, Survival on new profiles */
    int  run_in_background;     /* default 0: keep running when window loses focus (linked with Ctrl+F10) */
    int  trainer_hotkeys;       /* default 1: enable Ctrl+F1..F12 & Ctrl+NUM0..9 trainer hotkeys */
} pvz_neko_config_t;

extern pvz_neko_config_t g_pvz_cfg;

/* Pass argv[0] so the locator also checks the executable's own directory. */
void pvz_set_exe_path(const char* argv0);

/* Returns 1 when booted in Live / Installer mode (volatile RAM-only saves),
 * or 0 when booted in Local installed mode (persistent disk saves). */
int  pvz_is_live_mode(void);

void pvz_config_load(void);
void pvz_config_save(void);

/* Returns 1 if path points to a valid PopCap main.pak (XOR 0xF7, magic 0xBAC04AC0, v0). */
int  pvz_verify_main_pak(const char* path);

/* Locates main.pak from default/saved/mounted drives; if absent, opens a bilingual
 * Pixel Neko dialog + pxe_file_dialog_run() so the user can choose main.pak.
 * Returns 1 on success (path stored in g_pvz_cfg.main_pak_path), 0 if user exited. */
int  pvz_locate_or_pick_main_pak(void);

/* Always opens file dialog to select a new main.pak and persists to pvz.ini (Local mode). */
int  pvz_pick_main_pak_interactive(char* out_path, size_t out_cap);

/* Returns AppData folder ("/mem/pvz/" in Live mode, "<sys>:/GAME/pvz/" in Local mode). */
const char* pvz_get_appdata_dir(void);
/* Returns writable userdata directory ("/mem/pvz/userdata/" in Live mode, "<sys>:\\GAME\\pvz\\userdata\\" in Local mode) */
const char* pvz_get_userdata_dir(void);
/* Returns directory containing main.pak (with trailing separator) */
const char* pvz_get_resource_dir(void);

/* Live-mode volatile in-memory save store (lost when pvz.pxe exits/restarts). */
typedef void (*pvz_memsave_read_cb)(const void* data, size_t len, void* ctx);
int  pvz_memsave_is_path(const char* path);
int  pvz_memsave_write(const char* path, const void* data, size_t len);
int  pvz_memsave_read(const char* path, pvz_memsave_read_cb cb, void* ctx);
int  pvz_memsave_exists(const char* path);
int  pvz_memsave_erase(const char* path);

#ifdef __cplusplus
}
#endif

#endif /* _PVZ_PIXEL_NEKO_PAK_LOCATOR_H */

