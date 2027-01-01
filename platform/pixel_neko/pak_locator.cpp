/*
 * Pixel Neko OS - PvZ main.pak Locator, Validator, File Dialog, pvz.ini,
 * and Live-mode Volatile In-Memory Save Store.
 */

#include "pak_locator.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" {
#include <pxe/abi.h>
#include <pxe/file_dialog.h>
#include <pxe/fs.h>
#include <pxe/gfx.h>
#include <pxe/gui.h>
#include <pxe/sys.h>

int __cxa_thread_atexit(void (*dtor)(void*), void* obj, void* dso) {
    (void)dtor; (void)obj; (void)dso;
    return 0;
}
}

pvz_neko_config_t g_pvz_cfg = {
    "",
    1, /* unlock_hidden_levels */
    1, /* unlock_all_modes */
    0, /* run_in_background */
    1  /* trainer_hotkeys */
};

static char g_appdata_dir[128]  = "/mem/pvz/";
static char g_userdata_dir[128] = "/mem/pvz/userdata/";
static char g_resource_dir[256] = "C:\\GAME\\pvz\\";
static char g_ini_path[128]     = "C:\\GAME\\pvz\\pvz.ini";
static char g_exe_dir[256]      = "";
static int  g_boot_mode_inited  = 0;
static int  g_live_mode         = 1;
static char g_sys_drive         = 'C';

/* Process-local volatile RAM save store (used exclusively in Live mode;
 * automatically freed and reset whenever pvz.pxe exits or restarts). */
static std::mutex g_memsave_mutex;
static std::unordered_map<std::string, std::vector<uint8_t>> g_memsave_files;

static void init_boot_info(void) {
    if (g_boot_mode_inited) return;
    g_boot_mode_inited = 1;
    pxe_basic_sysinfo_t info;
    std::memset(&info, 0, sizeof(info));
    if (pxe_sys_get_basic_info(&info) == 0) {
        if (info.system_drive >= 'C' && info.system_drive <= 'Z') {
            g_sys_drive = info.system_drive;
        }
        /* boot_mode: 0 = Live, 1 = Installer, 2 = Local installed system */
        g_live_mode = (info.boot_mode == 2) ? 0 : 1;
    } else {
        g_live_mode = 1;
    }

    if (g_live_mode) {
        std::snprintf(g_appdata_dir, sizeof(g_appdata_dir), "/mem/pvz/");
        std::snprintf(g_userdata_dir, sizeof(g_userdata_dir), "/mem/pvz/userdata/");
        std::snprintf(g_resource_dir, sizeof(g_resource_dir), "%c:\\GAME\\pvz\\", g_sys_drive);
        std::printf("[PVZ ] Live mode detected: saves & registry live in volatile RAM (reset on restart)\n");
    } else {
        std::snprintf(g_appdata_dir, sizeof(g_appdata_dir), "%c:/GAME/pvz/", g_sys_drive);
        std::snprintf(g_userdata_dir, sizeof(g_userdata_dir), "%c:\\GAME\\pvz\\userdata\\", g_sys_drive);
        std::snprintf(g_ini_path, sizeof(g_ini_path), "%c:\\GAME\\pvz\\pvz.ini", g_sys_drive);
        std::snprintf(g_resource_dir, sizeof(g_resource_dir), "%c:\\GAME\\pvz\\", g_sys_drive);
        std::printf("[PVZ ] Local mode detected: system drive %c:, saves in %s\n", g_sys_drive, g_appdata_dir);
    }
}

void pvz_set_exe_path(const char* argv0) {
    if (!argv0 || !argv0[0]) return;
    std::strncpy(g_exe_dir, argv0, sizeof(g_exe_dir) - 1);
    g_exe_dir[sizeof(g_exe_dir) - 1] = '\0';
    char* slash = std::strrchr(g_exe_dir, '\\');
    char* fslash = std::strrchr(g_exe_dir, '/');
    if (fslash && (!slash || fslash > slash)) slash = fslash;
    if (slash) {
        slash[1] = '\0';
    } else {
        g_exe_dir[0] = '\0';
    }
}

int pvz_is_live_mode(void) {
    init_boot_info();
    return g_live_mode;
}

static char get_sys_drive(void) {
    init_boot_info();
    return g_sys_drive;
}

static void ensure_base_dirs(void) {
    init_boot_info();
    if (g_live_mode) return;
    char d = g_sys_drive;
    char dir1[32], dir2[48], dir3[64];
    std::snprintf(dir1, sizeof(dir1), "%c:\\GAME", d);
    std::snprintf(dir2, sizeof(dir2), "%c:\\GAME\\pvz", d);
    std::snprintf(dir3, sizeof(dir3), "%c:\\GAME\\pvz\\userdata", d);
    pxe_mkdir(dir1);
    pxe_mkdir(dir2);
    pxe_mkdir(dir3);
}

static void set_resource_dir_from_pak(const char* pak_path) {
    if (!pak_path || !pak_path[0]) return;
    std::strncpy(g_resource_dir, pak_path, sizeof(g_resource_dir) - 1);
    g_resource_dir[sizeof(g_resource_dir) - 1] = '\0';
    char* slash = std::strrchr(g_resource_dir, '\\');
    char* fslash = std::strrchr(g_resource_dir, '/');
    if (fslash && (!slash || fslash > slash)) slash = fslash;
    if (slash) {
        slash[1] = '\0';
    }
}

static std::string normalize_mem_key(const char* path) {
    std::string out;
    if (!path) return out;
    out.reserve(std::strlen(path));
    bool prev_slash = false;
    for (const char* p = path; *p; ++p) {
        char c = *p;
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c == '/') {
            if (prev_slash) continue;
            prev_slash = true;
        } else {
            prev_slash = false;
        }
        out.push_back(c);
    }
    return out;
}

int pvz_memsave_is_path(const char* path) {
    if (!path || !path[0]) return 0;
    std::string norm = normalize_mem_key(path);
    return (norm.rfind("/mem/", 0) == 0 || norm == "/mem") ? 1 : 0;
}

int pvz_memsave_write(const char* path, const void* data, size_t len) {
    if (!path || !path[0]) return 0;
    std::string key = normalize_mem_key(path);
    std::scoped_lock lk(g_memsave_mutex);
    auto& buf = g_memsave_files[key];
    if (data && len > 0) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        buf.assign(bytes, bytes + len);
    } else {
        buf.clear();
    }
    return 1;
}

int pvz_memsave_read(const char* path, pvz_memsave_read_cb cb, void* ctx) {
    if (!path || !path[0] || !cb) return 0;
    std::string key = normalize_mem_key(path);
    std::scoped_lock lk(g_memsave_mutex);
    auto it = g_memsave_files.find(key);
    if (it == g_memsave_files.end()) return 0;
    cb(it->second.data(), it->second.size(), ctx);
    return 1;
}

int pvz_memsave_exists(const char* path) {
    if (!path || !path[0]) return 0;
    std::string key = normalize_mem_key(path);
    std::scoped_lock lk(g_memsave_mutex);
    return g_memsave_files.find(key) != g_memsave_files.end() ? 1 : 0;
}

int pvz_memsave_erase(const char* path) {
    if (!path || !path[0]) return 0;
    std::string key = normalize_mem_key(path);
    std::scoped_lock lk(g_memsave_mutex);
    return g_memsave_files.erase(key) > 0 ? 1 : 0;
}

void pvz_config_load(void) {
    init_boot_info();
    if (g_live_mode) return;
    ensure_base_dirs();
    FILE* fp = std::fopen(g_ini_path, "r");
    if (!fp) return;
    char line[320];
    while (std::fgets(line, sizeof(line), fp)) {
        size_t len = std::strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' || line[len - 1] == ' ')) {
            line[--len] = '\0';
        }
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';') continue;
        char* eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* key = line;
        const char* val = eq + 1;
        if (std::strcmp(key, "main_pak") == 0) {
            std::strncpy(g_pvz_cfg.main_pak_path, val, sizeof(g_pvz_cfg.main_pak_path) - 1);
        } else if (std::strcmp(key, "unlock_hidden_levels") == 0) {
            g_pvz_cfg.unlock_hidden_levels = std::atoi(val) ? 1 : 0;
        } else if (std::strcmp(key, "unlock_all_modes") == 0) {
            g_pvz_cfg.unlock_all_modes = std::atoi(val) ? 1 : 0;
        } else if (std::strcmp(key, "run_in_background") == 0) {
            g_pvz_cfg.run_in_background = std::atoi(val) ? 1 : 0;
        } else if (std::strcmp(key, "trainer_hotkeys") == 0) {
            g_pvz_cfg.trainer_hotkeys = std::atoi(val) ? 1 : 0;
        }
    }
    std::fclose(fp);
}

void pvz_config_save(void) {
    init_boot_info();
    if (g_live_mode) return;
    ensure_base_dirs();
    FILE* fp = std::fopen(g_ini_path, "w");
    if (!fp) return;
    std::fprintf(fp, "# Pixel Neko OS Plants vs. Zombies Configuration\n");
    std::fprintf(fp, "main_pak=%s\n", g_pvz_cfg.main_pak_path);
    std::fprintf(fp, "unlock_hidden_levels=%d\n", g_pvz_cfg.unlock_hidden_levels ? 1 : 0);
    std::fprintf(fp, "unlock_all_modes=%d\n", g_pvz_cfg.unlock_all_modes ? 1 : 0);
    std::fprintf(fp, "run_in_background=%d\n", g_pvz_cfg.run_in_background ? 1 : 0);
    std::fprintf(fp, "trainer_hotkeys=%d\n", g_pvz_cfg.trainer_hotkeys ? 1 : 0);
    std::fclose(fp);
}

int pvz_verify_main_pak(const char* path) {
    if (!path || !path[0]) return 0;
    pxe_dirent_t st;
    if (pxe_stat(path, &st) != 0 || st.is_dir || st.size < 1048576ULL) {
        return 0;
    }
    FILE* fp = std::fopen(path, "rb");
    if (!fp) return 0;
    uint8_t hdr[8];
    size_t n = std::fread(hdr, 1, 8, fp);
    std::fclose(fp);
    if (n != 8) return 0;
    for (int i = 0; i < 8; i++) hdr[i] ^= 0xF7u;
    uint32_t magic = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) |
                     ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
    uint32_t ver   = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) |
                     ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
    return (magic == 0xBAC04AC0u && ver == 0u) ? 1 : 0;
}

int pvz_pick_main_pak_interactive(char* out_path, size_t out_cap) {
    pxe_file_dialog_opts_t opts;
    std::memset(&opts, 0, sizeof(opts));
    int zh = pxe_is_zh();
    opts.mode = PXE_FDLG_OPEN;
    opts.title = zh ? "选择植物大战僵尸 main.pak 资源包" : "Select Plants vs. Zombies main.pak";
    opts.initial_path = g_exe_dir[0] ? g_exe_dir : g_resource_dir;
    opts.filter_label = "PopCap PAK (*.pak)";
    opts.filter_exts = "pak";
    opts.zh = zh;

    char chosen[256];
    std::memset(chosen, 0, sizeof(chosen));
    int rc = pxe_file_dialog_run(&opts, chosen, sizeof(chosen));
    if (rc == 1 && chosen[0]) {
        if (pvz_verify_main_pak(chosen)) {
            if (out_path && out_cap > 0) {
                std::strncpy(out_path, chosen, out_cap - 1);
                out_path[out_cap - 1] = '\0';
            }
            std::strncpy(g_pvz_cfg.main_pak_path, chosen, sizeof(g_pvz_cfg.main_pak_path) - 1);
            set_resource_dir_from_pak(chosen);
            pvz_config_save();
            return 1;
        }
        return -1; /* Invalid PAK */
    }
    return 0; /* Cancelled */
}

static int try_auto_discover_pak(void) {
    char cand[256];
    char sys = get_sys_drive();

    /* 0. Same directory as pvz.pxe (e.g. D:\GAME\main.pak or C:\PVZ\main.pak) */
    if (g_exe_dir[0]) {
        std::snprintf(cand, sizeof(cand), "%smain.pak", g_exe_dir);
        if (pvz_verify_main_pak(cand)) {
            std::strncpy(g_pvz_cfg.main_pak_path, cand, sizeof(g_pvz_cfg.main_pak_path) - 1);
            set_resource_dir_from_pak(cand);
            return 1;
        }
    }

    /* 1. Default system path <sys>:\GAME\pvz\main.pak */
    std::snprintf(cand, sizeof(cand), "%c:\\GAME\\pvz\\main.pak", sys);
    if (pvz_verify_main_pak(cand)) {
        std::strncpy(g_pvz_cfg.main_pak_path, cand, sizeof(g_pvz_cfg.main_pak_path) - 1);
        set_resource_dir_from_pak(cand);
        return 1;
    }

    /* 2. Saved path in pvz.ini (Local mode) */
    if (g_pvz_cfg.main_pak_path[0] && pvz_verify_main_pak(g_pvz_cfg.main_pak_path)) {
        set_resource_dir_from_pak(g_pvz_cfg.main_pak_path);
        return 1;
    }

    /* 3. Scan all mounted drives (HDD / USB / CD-ROM) */
    pxe_drive_info_t drives[26];
    int dcnt = pxe_get_drives(drives, 26);
    static const char* const kSubPaths[] = {
        "\\GAME\\pvz\\main.pak",
        "\\GAME\\main.pak",
        "\\pvz\\main.pak",
        "\\main.pak"
    };
    for (int i = 0; i < dcnt; i++) {
        if (!drives[i].present || !drives[i].mounted) continue;
        for (int s = 0; s < 4; s++) {
            std::snprintf(cand, sizeof(cand), "%c:%s", drives[i].letter, kSubPaths[s]);
            if (pvz_verify_main_pak(cand)) {
                std::strncpy(g_pvz_cfg.main_pak_path, cand, sizeof(g_pvz_cfg.main_pak_path) - 1);
                set_resource_dir_from_pak(cand);
                pvz_config_save();
                return 1;
            }
        }
    }
    return 0;
}

int pvz_locate_or_pick_main_pak(void) {
    pvz_config_load();
    if (try_auto_discover_pak()) {
        return 1;
    }

    /* Friendly Pixel Neko prompt window asking the user to select main.pak */
    int zh = pxe_is_zh();
    char sys = get_sys_drive();
    pxe_win_desc_t desc;
    std::memset(&desc, 0, sizeof(desc));
    desc.x = -1; desc.y = -1;
    desc.w = 500; desc.h = 240;
    desc.min_w = 500; desc.min_h = 240;
    desc.format = PXE_CANVAS_RGB32;
    desc.flags = PXE_WIN_CENTERED | PXE_WIN_NO_MAXIMIZE;
    std::strncpy(desc.title,
                 zh ? "植物大战僵尸 - 请选择 main.pak" : "Plants vs. Zombies - Locate main.pak",
                 sizeof(desc.title) - 1);

    pxe_win_surface_t surf;
    int wid = pxe_win_create(&desc, &surf);
    if (wid < 0) {
        char chosen[256];
        return pvz_pick_main_pak_interactive(chosen, sizeof(chosen)) == 1 ? 1 : 0;
    }

    char err_msg[128] = "";
    char line1[160];
    int btn_pick_x = 90,  btn_pick_y = 180, btn_pick_w = 175, btn_pick_h = 34;
    int btn_exit_x = 290, btn_exit_y = 180, btn_exit_w = 120, btn_exit_h = 34;
    int hover_pick = 0, hover_exit = 0;
    int need_redraw = 1;

    for (;;) {
        if (need_redraw) {
            pxe_win_get_surface(wid, &surf);
            uint32_t bg = pxe_ui_window_bg(&surf);
            uint32_t panel = pxe_ui_panel_bg(&surf);
            pxe_fill_rect(&surf, 0, 0, surf.width, surf.height, bg);

            /* Green header banner */
            pxe_fill_rect(&surf, 0, 0, surf.width, 44, 0xFF2D6A34u);
            pxe_draw_text_ttf(&surf, 18, 12,
                              zh ? "未找到游戏资源包 main.pak" : "Game Data File (main.pak) Not Found",
                              0xFFFFFFFFu, 17, PXE_FONT_FLAG_BOLD);

            /* Description box */
            pxe_fill_rect(&surf, 16, 56, surf.width - 32, 108, panel);
            pxe_draw_rect(&surf, 16, 56, surf.width - 32, 108, pxe_ui_border_col(&surf));

            if (zh) {
                std::snprintf(line1, sizeof(line1), "未在默认路径 %c:\\GAME\\pvz\\main.pak 找到正版资源文件。", sys);
                pxe_draw_text_ttf(&surf, 28, 68, line1, 0xFF1F242Cu, 13, 0);
                pxe_draw_text_ttf(&surf, 28, 92,
                                  "请点击下方按钮，从硬盘、U 盘或光盘中手动选择英文年度版 main.pak。",
                                  0xFF333B46u, 13, 0);
                pxe_draw_text_ttf(&surf, 28, 116,
                                  g_live_mode
                                      ? "当前为 Live 模式：游戏存档仅动态保存在内存中，重启游戏即重置。"
                                      : "选择并通过校验后将自动记住路径，下次启动直接进入游戏。",
                                  0xFF55606Eu, 12, 0);
            } else {
                std::snprintf(line1, sizeof(line1), "Could not find main.pak at %c:\\GAME\\pvz\\main.pak.", sys);
                pxe_draw_text_ttf(&surf, 28, 68, line1, 0xFF1F242Cu, 13, 0);
                pxe_draw_text_ttf(&surf, 28, 92,
                                  "Click below to browse your HDD, USB drive, or CD-ROM for main.pak.",
                                  0xFF333B46u, 13, 0);
                pxe_draw_text_ttf(&surf, 28, 116,
                                  g_live_mode
                                      ? "Live mode: saves are stored dynamically in RAM and reset on restart."
                                      : "Your selection will be saved automatically in pvz.ini.",
                                  0xFF55606Eu, 12, 0);
            }

            if (err_msg[0]) {
                pxe_draw_text_ttf(&surf, 28, 140, err_msg, 0xFFC02020u, 12, PXE_FONT_FLAG_BOLD);
            }

            pxe_draw_button_ex(&surf, btn_pick_x, btn_pick_y, btn_pick_w, btn_pick_h,
                               zh ? "选择 main.pak..." : "Select main.pak...",
                               hover_pick ? PXE_BTN_STATE_HOVER : PXE_BTN_STATE_NORMAL, 1);
            pxe_draw_button_ex(&surf, btn_exit_x, btn_exit_y, btn_exit_w, btn_exit_h,
                               zh ? "退出" : "Exit",
                               hover_exit ? PXE_BTN_STATE_HOVER : PXE_BTN_STATE_NORMAL, 1);

            pxe_win_present(wid);
            need_redraw = 0;
        }

        pxe_event_t ev;
        if (pxe_win_wait_event(wid, &ev) <= 0) {
            pxe_sleep_ms(10);
            continue;
        }
        if (ev.type == PXE_EV_CLOSE || (ev.type == PXE_EV_KEY_DOWN && ev.key == PXE_KEY_ESC)) {
            pxe_win_destroy(wid);
            return 0;
        }
        if (ev.type == PXE_EV_REDRAW) {
            need_redraw = 1;
        } else if (ev.type == PXE_EV_MOUSE_MOVE) {
            int hp = pxe_point_in_rect(ev.x, ev.y, btn_pick_x, btn_pick_y, btn_pick_w, btn_pick_h);
            int he = pxe_point_in_rect(ev.x, ev.y, btn_exit_x, btn_exit_y, btn_exit_w, btn_exit_h);
            if (hp != hover_pick || he != hover_exit) {
                hover_pick = hp; hover_exit = he; need_redraw = 1;
            }
        } else if (ev.type == PXE_EV_MOUSE_DOWN && (ev.buttons & PXE_BTN_LEFT)) {
            if (pxe_point_in_rect(ev.x, ev.y, btn_exit_x, btn_exit_y, btn_exit_w, btn_exit_h)) {
                pxe_win_destroy(wid);
                return 0;
            }
            if (pxe_point_in_rect(ev.x, ev.y, btn_pick_x, btn_pick_y, btn_pick_w, btn_pick_h)) {
                char chosen[256];
                int rc = pvz_pick_main_pak_interactive(chosen, sizeof(chosen));
                if (rc == 1) {
                    pxe_win_destroy(wid);
                    return 1;
                } else if (rc < 0) {
                    std::snprintf(err_msg, sizeof(err_msg), "%s",
                                  zh ? "校验失败：所选文件不是有效的 PopCap main.pak！"
                                     : "Invalid file: not a valid PopCap main.pak (XOR 0xF7)!");
                }
                need_redraw = 1;
            }
        } else if (ev.type == PXE_EV_KEY_DOWN && ev.key == PXE_KEY_ENTER) {
            char chosen[256];
            int rc = pvz_pick_main_pak_interactive(chosen, sizeof(chosen));
            if (rc == 1) {
                pxe_win_destroy(wid);
                return 1;
            } else if (rc < 0) {
                std::snprintf(err_msg, sizeof(err_msg), "%s",
                              zh ? "校验失败：所选文件不是有效的 PopCap main.pak！"
                                 : "Invalid file: not a valid PopCap main.pak (XOR 0xF7)!");
            }
            need_redraw = 1;
        }
    }
}

const char* pvz_get_appdata_dir(void) {
    ensure_base_dirs();
    return g_appdata_dir;
}

const char* pvz_get_userdata_dir(void) {
    ensure_base_dirs();
    return g_userdata_dir;
}

const char* pvz_get_resource_dir(void) {
    return g_resource_dir;
}
