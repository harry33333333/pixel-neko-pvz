/*
 * Pixel Neko OS Native 64-Bit Plants vs. Zombies Trainer (pvz_trainer.pxe)
 *
 * 5-Tab Native GUI (Classic Platinum & Neko Crystal theme-aware):
 *   Tab 1: 常用强化 (Sun, Coins, SeedBank 1..10, IZE Shovel, 11 Core Cheats)
 *   Tab 2: 疯狂跳关 (All 7 GOTY Mode Categories + Safe Level Jump)
 *   Tab 3: 休闲花园 (Tree of Wisdom, Garden Items, Potted Plant Editor)
 *   Tab 4: 调教僵尸 (Ultimate Nuke, Kill/Reveal/Butter/Hypno/Freeze, Scale 50..200%)
 *   Tab 5: PAK工具  (Offline PopCap main.pak Unpack / Pack with File Dialog & Progress)
 */

#include <pxe/gui.h>
#include <pxe/gfx.h>
#include <pxe/sys.h>
#include <pxe/fs.h>
#include <pxe/file_dialog.h>

#include "trainer_ipc.h"
#include "trainer_ipc_client.h"
#include "pak_tool.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN_W 680
#define WIN_H 480

static const char* kTabNames[5] = {
    "1.常用强化", "2.疯狂跳关", "3.休闲花园", "4.调教僵尸", "5.PAK工具"
};

static const char* kSeedNames[] = {
    "0:Peashooter", "1:Sunflower", "2:CherryBomb", "3:Wall-nut", "4:PotatoMine",
    "5:SnowPea", "6:Chomper", "7:Repeater", "8:Puff-shroom", "9:Sun-shroom",
    "10:Fume-shroom", "11:GraveBuster", "12:Hypno-shroom", "13:Scaredy", "14:Ice-shroom",
    "15:Doom-shroom", "16:LilyPad", "17:Squash", "18:Threepeater", "19:TangleKelp",
    "20:Jalapeno", "21:Spikeweed", "22:Torchwood", "23:Tall-nut", "24:Sea-shroom",
    "25:Plantern", "26:Cactus", "27:Blover", "28:SplitPea", "29:Starfruit",
    "30:Pumpkin", "31:Magnet", "32:Cabbage", "33:FlowerPot", "34:Kernel-pult",
    "35:CoffeeBean", "36:Garlic", "37:Umbrella", "38:Marigold", "39:Melon-pult",
    "40:GatlingPea", "41:TwinSun", "42:Gloom-shroom", "43:Cattail", "44:WinterMelon",
    "45:GoldMagnet", "46:Spikerock", "47:CobCannon", "48:Imitater", "49:ExplodeNut",
    "50:GiantWallnut", "51:Sprout", "52:LeftRepeater",
    "53:IZ-Normal", "54:IZ-Conehead", "55:IZ-PoleVault", "56:IZ-Buckethead", "57:IZ-Ladder",
    "58:IZ-Digger", "59:IZ-Bungee", "60:IZ-Football", "61:IZ-Balloon", "62:IZ-ScreenDoor",
    "63:IZ-Zomboni", "64:IZ-Pogo", "65:IZ-Dancer", "66:IZ-Gargantuar", "67:IZ-Imp"
};
#define NUM_SEED_CHOICES (int)(sizeof(kSeedNames) / sizeof(kSeedNames[0]))

typedef struct {
    const char* name;
    int         game_mode;
    int         adv_level;
} jump_entry_t;

static const jump_entry_t kJumpModes[] = {
    /* 0: Adventure */
    { "1-1 Day", 0, 1 }, { "1-5 Bowling", 0, 5 }, { "1-10 Day Boss", 0, 10 },
    { "2-1 Night", 0, 11 }, { "2-5 Whack", 0, 15 }, { "3-1 Pool", 0, 21 },
    { "4-1 Fog", 0, 31 }, { "5-1 Roof", 0, 41 }, { "5-10 Zomboss", 0, 50 },
    /* 1: Survival */
    { "Surv Day", 1, 1 }, { "Surv Night", 2, 1 }, { "Surv Pool", 3, 1 },
    { "Surv Fog", 4, 1 }, { "Surv Roof", 5, 1 },
    { "Surv Day Hard", 6, 1 }, { "Surv Pool Hard", 8, 1 },
    { "Pool Endless", 13, 1 }, { "Day Endless", 11, 1 }, { "Night Endless", 12, 1 },
    { "Fog Endless", 14, 1 }, { "Roof Endless", 15, 1 },
    /* 2: Mini-Games */
    { "ZomBotany", 16, 1 }, { "Wallnut Bowl", 17, 1 }, { "Slot Machine", 18, 1 },
    { "Raining Seeds", 19, 1 }, { "Beghouled", 20, 1 }, { "Invisi-ghoul", 21, 1 },
    { "Seeing Stars", 22, 1 }, { "Zombiquarium", 23, 1 }, { "Portal Combat", 26, 1 },
    { "Bobsled", 28, 1 }, { "Last Stand", 31, 1 }, { "Pogo Party", 34, 1 },
    { "Dr. Zomboss", 35, 1 },
    /* 3: Hidden Limbo */
    { "Art Wallnut", 36, 1 }, { "Sunny Day", 37, 1 }, { "Unsodded", 38, 1 },
    { "Big Time", 39, 1 }, { "Art Sunflower", 40, 1 }, { "Air Raid", 41, 1 },
    { "Ice Level", 42, 1 }, { "High Gravity", 44, 1 }, { "Grave Danger", 45, 1 },
    { "Can U Dig It", 46, 1 }, { "Stormy Night", 47, 1 }, { "Bungee Blitz", 48, 1 },
    { "Squirrel", 49, 1 },
    /* 4: Puzzle */
    { "Vasebreaker 1", 51, 1 }, { "Vase Endless", 60, 1 },
    { "I, Zombie 1", 61, 1 }, { "I, Zombie End", 70, 1 },
    /* 5: Garden & Special */
    { "Zen Garden", 43, 1 }, { "Tree of Wisdom", 50, 1 }, { "Intro", 72, 1 }
};
#define NUM_JUMP_MODES (int)(sizeof(kJumpModes) / sizeof(kJumpModes[0]))

static const char* kGardenNames[4] = { "Zen Garden", "Mushroom", "Wheelbarrow", "Aquarium" };
static const char* kAgeNames[4]    = { "Sprout", "Small", "Medium", "Full" };

typedef struct {
    int  wid;
    pxe_win_surface_t surf;
    pvz_trainer_shm_t* shm;

    int  tab;
    int  sel_slot;
    int  sel_seed;
    int  jump_scroll;
    int  sel_pot;
    int  confirm_clear_coins;

    /* PAK tool state */
    char pak_file[256];
    char pak_dir[256];
    char pak_status[160];
    int  pak_done;
    int  pak_total;
} app_t;

static app_t g_app;

static void draw_checkbox(const pxe_win_surface_t* s, int x, int y, int checked, const char* label) {
    pxe_draw_bevel_box(s, x, y, 16, 16, 1, 0x00FFFFFFu);
    if (checked) {
        pxe_fill_rect(s, x + 3, y + 3, 10, 10, 0x002E8B57u);
    }
    pxe_draw_text(s, x + 22, y + 1, label, 0x00181818u);
}

static void toggle_flag(uint32_t bit) {
    if (!g_app.shm) return;
    uint32_t f = g_app.shm->active_flags ^ bit;
    int lock_sun = (bit == PVZ_TF_LOCK_SUN && (f & PVZ_TF_LOCK_SUN)) ? (g_app.shm->sun > 0 ? g_app.shm->sun : 9990) : -1;
    int lock_coins = (bit == PVZ_TF_LOCK_COINS && (f & PVZ_TF_LOCK_COINS)) ? (g_app.shm->coins > 0 ? g_app.shm->coins : 99999) : -1;
    trainer_ipc_push_toggles(g_app.shm, f, lock_sun, lock_coins, g_app.shm->active_zombie_scale_pct);
}

static void pak_progress_cb(int done, int total, const char* name, void* user) {
    (void)user;
    g_app.pak_done = done;
    g_app.pak_total = total;
    snprintf(g_app.pak_status, sizeof(g_app.pak_status), "%d/%d: %s", done, total, name ? name : "");
    /* Redraw progress bar live */
    pxe_win_surface_t* s = &g_app.surf;
    pxe_fill_rect(s, 20, 320, WIN_W - 40, 56, pxe_ui_panel_bg(s));
    pxe_draw_bevel_box(s, 24, 326, WIN_W - 48, 22, 1, 0x00FFFFFFu);
    if (total > 0) {
        int pw = ((WIN_W - 52) * done) / total;
        if (pw > 0) pxe_fill_rect(s, 26, 328, pw, 18, 0x003AA055u);
    }
    pxe_draw_text_small(s, 24, 354, g_app.pak_status, 0x00202020u);
    pxe_win_present(g_app.wid);
}

static void draw_ui(void) {
    pxe_win_surface_t* s = &g_app.surf;
    uint32_t bg = pxe_ui_window_bg(s);
    uint32_t panel = pxe_ui_panel_bg(s);
    bool alive = trainer_ipc_game_alive(g_app.shm);
    uint32_t fl = g_app.shm ? g_app.shm->active_flags : 0;

    pxe_fill_rect(s, 0, 0, WIN_W, WIN_H, bg);

    /* Connection status banner */
    uint32_t st_bg = alive ? 0x00D8F3DCu : 0x00FFE5D9u;
    uint32_t st_fg = alive ? 0x001B4332u : 0x008B2635u;
    pxe_fill_rect(s, 0, 0, WIN_W, 28, st_bg);
    pxe_draw_hline(s, 0, 27, WIN_W, pxe_ui_border_col(s));
    char status[128];
    if (alive) {
        snprintf(status, sizeof(status),
                 "Connected PID=%u | Sun:%d | Coins:$%d | Zombies:%d | Mode:%d",
                 g_app.shm->game_pid, g_app.shm->sun, g_app.shm->coins * 10,
                 g_app.shm->zombie_count, g_app.shm->game_mode);
    } else {
        snprintf(status, sizeof(status),
                 "Waiting for pvz.pxe... (Tab 5 PAK Tool works offline anytime)");
    }
    pxe_draw_text(s, 10, 6, status, st_fg);

    /* 5 Tabs */
    for (int i = 0; i < 5; ++i) {
        pxe_draw_tab(s, 10 + i * 132, 34, 128, 28, kTabNames[i], g_app.tab == i);
    }
    pxe_draw_bevel_box(s, 10, 62, WIN_W - 20, WIN_H - 72, 0, panel);

    if (g_app.tab == 0) {
        /* Tab 1: 常用强化 */
        pxe_draw_text(s, 22, 74, "Resources & Quick Actions:", 0x00181818u);
        pxe_draw_button(s, 22, 98, 92, 28, "Sun +1000", 0, alive);
        pxe_draw_button(s, 120, 98, 92, 28, "Sun 9990", 0, alive);
        pxe_draw_button(s, 218, 98, 100, 28, "Coins +$1000", 0, alive);
        pxe_draw_button(s, 324, 98, 100, 28, "Coins Max", 0, alive);
        pxe_draw_button(s, 430, 98, 110, 28, "Clear Coins!", 0, alive);

        /* Toggles (2 columns) */
        draw_checkbox(s, 24, 142, (fl & PVZ_TF_LOCK_SUN) != 0,        "Lock Sun (锁定阳光)");
        draw_checkbox(s, 24, 168, (fl & PVZ_TF_LOCK_COINS) != 0,      "Lock Coins (锁定金币)");
        draw_checkbox(s, 24, 194, (fl & PVZ_TF_NO_COOLDOWN) != 0,     "No Cooldown (无冷却 Ctrl+F2)");
        draw_checkbox(s, 24, 220, (fl & PVZ_TF_TRIPLE_WALLNUT) != 0,  "3x Wall-nut/Tall-nut (Ctrl+F3)");
        draw_checkbox(s, 24, 246, (fl & PVZ_TF_TRIPLE_PUMPKIN) != 0,  "3x Pumpkin HP (Ctrl+F4)");
        draw_checkbox(s, 24, 272, (fl & PVZ_TF_FAST_COB) != 0,        "Fast Cob Cannon (Ctrl+F5)");
        draw_checkbox(s, 24, 298, (fl & PVZ_TF_FAST_CHOMPER) != 0,    "Fast Chomper (Ctrl+F6)");

        draw_checkbox(s, 348, 142, (fl & PVZ_TF_AUTO_COLLECT) != 0,   "Auto-Collect (自动收集 Ctrl+F7)");
        draw_checkbox(s, 348, 168, (fl & PVZ_TF_BOOST_RESOURCES) != 0,"Boost Sun/Coins (Ctrl+F8)");
        draw_checkbox(s, 348, 194, (fl & PVZ_TF_OVERLAP_PLANT) != 0,  "Overlap Plant (重叠种植 Ctrl+F9)");
        draw_checkbox(s, 348, 220, (fl & PVZ_TF_RUN_IN_BG) != 0,      "Run in Background (Ctrl+F10)");
        draw_checkbox(s, 348, 246, (fl & PVZ_TF_VASE_XRAY) != 0,      "Vase X-Ray (罐子透视 Ctrl+N9)");
        draw_checkbox(s, 348, 272, (fl & PVZ_TF_IZE_SHOVEL) != 0,     "Enable IZE Shovel (强制铲子)");
        draw_checkbox(s, 348, 298, (fl & PVZ_TF_UNLOCK_HIDDEN) != 0,  "Unlock Hidden Levels (隐藏关卡)");

        /* SeedBank Slot Editor */
        pxe_draw_hline(s, 22, 330, WIN_W - 44, pxe_ui_border_col(s));
        pxe_draw_text(s, 22, 340, "SeedBank Slot Replacement (Slots 1-10):", 0x00181818u);
        for (int i = 0; i < 10; ++i) {
            char b[8]; snprintf(b, sizeof(b), "%d", i + 1);
            pxe_draw_choice_btn(s, 22 + i * 36, 364, 32, 26, b, g_app.sel_slot == i, 1);
        }
        pxe_draw_button(s, 22, 400, 44, 28, "<", 0, 1);
        pxe_draw_bevel_box(s, 72, 400, 260, 28, 1, 0x00FFFFFFu);
        pxe_draw_text(s, 80, 406, kSeedNames[g_app.sel_seed], 0x00181818u);
        pxe_draw_button(s, 338, 400, 44, 28, ">", 0, 1);
        pxe_draw_button(s, 392, 400, 130, 28, "Apply to Slot", 0, alive);
    } else if (g_app.tab == 1) {
        /* Tab 2: 疯狂跳关 */
        pxe_draw_text(s, 22, 74, "Safe Level Jump (Kills current board cleanly before jumping):", 0x00181818u);
        int per_page = 24; /* 4 cols x 6 rows */
        for (int i = 0; i < per_page; ++i) {
            int idx = g_app.jump_scroll + i;
            if (idx >= NUM_JUMP_MODES) break;
            int col = i % 4;
            int row = i / 4;
            pxe_draw_button(s, 22 + col * 158, 102 + row * 48, 150, 38, kJumpModes[idx].name, 0, alive);
        }
        pxe_draw_button(s, 22, 410, 110, 28, "< Prev Page", 0, g_app.jump_scroll > 0);
        pxe_draw_button(s, 144, 410, 110, 28, "Next Page >", 0, g_app.jump_scroll + per_page < NUM_JUMP_MODES);
        char pg[48];
        snprintf(pg, sizeof(pg), "Modes %d-%d of %d", g_app.jump_scroll + 1,
                 (g_app.jump_scroll + per_page < NUM_JUMP_MODES) ? (g_app.jump_scroll + per_page) : NUM_JUMP_MODES,
                 NUM_JUMP_MODES);
        pxe_draw_text(s, 272, 416, pg, 0x00303030u);
    } else if (g_app.tab == 2) {
        /* Tab 3: 休闲花园 */
        pxe_draw_text(s, 22, 74, "Zen Garden & Tree of Wisdom:", 0x00181818u);
        char info[128];
        if (g_app.shm && alive) {
            snprintf(info, sizeof(info), "Tree: %dm | Food:%d | Fert:%d | Choc:%d | Spray:%d | Pots:%d",
                     g_app.shm->tree_height, g_app.shm->tree_food, g_app.shm->fertilizer,
                     g_app.shm->chocolate, g_app.shm->bug_spray, g_app.shm->potted_count);
        } else {
            snprintf(info, sizeof(info), "Connect to pvz.pxe to view and edit Zen Garden.");
        }
        pxe_draw_text(s, 22, 98, info, 0x001B4332u);

        pxe_draw_button(s, 22, 126, 120, 30, "Tree +100m", 0, alive);
        pxe_draw_button(s, 150, 126, 120, 30, "Tree 1000m", 0, alive);
        pxe_draw_button(s, 278, 126, 120, 30, "Food = 99", 0, alive);
        pxe_draw_button(s, 406, 126, 120, 30, "Fert = 99", 0, alive);
        pxe_draw_button(s, 534, 126, 120, 30, "Choc/Spray 99", 0, alive);

        pxe_draw_hline(s, 22, 170, WIN_W - 44, pxe_ui_border_col(s));
        pxe_draw_text(s, 22, 180, "Potted Plant Slot Editor:", 0x00181818u);
        pxe_draw_button(s, 22, 206, 56, 28, "Pot -", 0, alive && g_app.sel_pot > 0);
        char pbuf[64];
        int pc = (g_app.shm && alive) ? g_app.shm->potted_count : 0;
        if (g_app.sel_pot >= PVZ_TRAINER_MAX_POTS) g_app.sel_pot = PVZ_TRAINER_MAX_POTS - 1;
        snprintf(pbuf, sizeof(pbuf), "Pot #%d (total %d)", g_app.sel_pot + 1, pc);
        pxe_draw_bevel_box(s, 84, 206, 180, 28, 1, 0x00FFFFFFu);
        pxe_draw_text(s, 92, 212, pbuf, 0x00181818u);
        pxe_draw_button(s, 270, 206, 56, 28, "Pot +", 0, alive && g_app.sel_pot + 1 < PVZ_TRAINER_MAX_POTS);

        if (g_app.shm && alive && g_app.sel_pot < pc) {
            pvz_potted_info_t pi = g_app.shm->potted[g_app.sel_pot];
            snprintf(pbuf, sizeof(pbuf), "Seed:%d | Garden:%s | Facing:%s | Color:%d | Age:%s",
                     pi.seed_type, kGardenNames[pi.garden & 3], pi.facing ? "Left" : "Right",
                     pi.color, kAgeNames[pi.age & 3]);
            pxe_draw_text(s, 22, 248, pbuf, 0x00222222u);
        } else {
            pxe_draw_text(s, 22, 248, "Empty slot (Apply will create a new potted plant here).", 0x00555555u);
        }
        pxe_draw_button(s, 22, 280, 150, 30, "Set Gold Marigold", 0, alive);
        pxe_draw_button(s, 182, 280, 150, 30, "Set Full Grown", 0, alive);
        pxe_draw_button(s, 342, 280, 150, 30, "Flip Facing", 0, alive);
        pxe_draw_button(s, 502, 280, 150, 30, "Next Garden", 0, alive);
    } else if (g_app.tab == 3) {
        /* Tab 4: 调教僵尸 */
        pxe_draw_text(s, 22, 74, "Zombie Battlefield Control:", 0x00181818u);
        pxe_draw_button(s, 22, 106, 195, 42, "ULTIMATE NUKE (Ctrl+N0)", 0, alive);
        pxe_draw_button(s, 232, 106, 195, 42, "Kill All Zombies", 0, alive);
        pxe_draw_button(s, 442, 106, 195, 42, "Reveal Invisible", 0, alive);

        pxe_draw_button(s, 22, 162, 195, 42, "Butter All (黄油定身)", 0, alive);
        pxe_draw_button(s, 232, 162, 195, 42, "Hypnotize All (全员魅惑)", 0, alive);
        pxe_draw_button(s, 442, 162, 195, 42, "Freeze All (寒冰冻结)", 0, alive);

        pxe_draw_hline(s, 22, 224, WIN_W - 44, pxe_ui_border_col(s));
        int sc = (g_app.shm && alive) ? g_app.shm->active_zombie_scale_pct : 100;
        char sbuf[64];
        snprintf(sbuf, sizeof(sbuf), "Zombie Scale Multiplier: %d%% (50%% ~ 200%%)", sc);
        pxe_draw_text(s, 22, 240, sbuf, 0x00181818u);
        pxe_draw_button(s, 22, 272, 110, 32, "50% Mini", 0, alive);
        pxe_draw_button(s, 144, 272, 110, 32, "100% Normal", 0, alive);
        pxe_draw_button(s, 266, 272, 110, 32, "150% Giant", 0, alive);
        pxe_draw_button(s, 388, 272, 110, 32, "200% Titan", 0, alive);
    } else if (g_app.tab == 4) {
        /* Tab 5: PAK工具 (Works offline!) */
        pxe_draw_text(s, 22, 74, "PopCap main.pak Unpacker & Packer (XOR 0xF7, Offline Ready):", 0x00181818u);

        pxe_draw_text(s, 22, 108, "PAK File:", 0x00181818u);
        pxe_draw_bevel_box(s, 104, 102, 430, 28, 1, 0x00FFFFFFu);
        pxe_draw_text_small(s, 112, 112, g_app.pak_file, 0x00181818u);
        pxe_draw_button(s, 544, 102, 110, 28, "Browse...", 0, 1);

        pxe_draw_text(s, 22, 152, "Folder:", 0x00181818u);
        pxe_draw_bevel_box(s, 104, 146, 430, 28, 1, 0x00FFFFFFu);
        pxe_draw_text_small(s, 112, 156, g_app.pak_dir, 0x00181818u);
        pxe_draw_button(s, 544, 146, 110, 28, "Reset Dir", 0, 1);

        pxe_draw_button(s, 22, 200, 200, 38, "Unpack main.pak -> Folder", 0, 1);
        pxe_draw_button(s, 240, 200, 200, 38, "Pack Folder -> main.pak", 0, 1);

        pxe_draw_bevel_box(s, 24, 326, WIN_W - 48, 22, 1, 0x00FFFFFFu);
        if (g_app.pak_total > 0) {
            int pw = ((WIN_W - 52) * g_app.pak_done) / g_app.pak_total;
            if (pw > 0) pxe_fill_rect(s, 26, 328, pw, 18, 0x003AA055u);
        }
        pxe_draw_text_small(s, 24, 354, g_app.pak_status, 0x00202020u);
    }

    /* Confirmation popup for Clear Coins */
    if (g_app.confirm_clear_coins) {
        int bx = 180, by = 160, bw = 320, bh = 130;
        pxe_draw_bevel_box(s, bx, by, bw, bh, 0, 0x00F4F4F4u);
        pxe_fill_rect(s, bx + 2, by + 2, bw - 4, 24, 0x00B02A37u);
        pxe_draw_text(s, bx + 10, by + 6, "Confirm Clear Coins", 0x00FFFFFFu);
        pxe_draw_text(s, bx + 16, by + 44, "Reset all profile coins to $0?", 0x00181818u);
        pxe_draw_button(s, bx + 44, by + 84, 100, 30, "Yes, Clear", 0, 1);
        pxe_draw_button(s, bx + 176, by + 84, 100, 30, "Cancel", 0, 1);
    }

    pxe_win_present(g_app.wid);
}

static void handle_click(int mx, int my) {
    bool alive = trainer_ipc_game_alive(g_app.shm);

    /* Confirm Clear Coins modal */
    if (g_app.confirm_clear_coins) {
        int bx = 180, by = 160;
        if (pxe_point_in_rect(mx, my, bx + 44, by + 84, 100, 30)) {
            trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_CLEAR_COINS, 0, 0, 0, 0);
            g_app.confirm_clear_coins = 0;
        } else if (pxe_point_in_rect(mx, my, bx + 176, by + 84, 100, 30)) {
            g_app.confirm_clear_coins = 0;
        }
        return;
    }

    /* Tabs */
    for (int i = 0; i < 5; ++i) {
        if (pxe_point_in_rect(mx, my, 10 + i * 132, 34, 128, 28)) {
            g_app.tab = i;
            return;
        }
    }

    if (g_app.tab == 0) {
        if (alive) {
            if (pxe_point_in_rect(mx, my, 22, 98, 92, 28))   trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_ADD_SUN, 1000, 0, 0, 0);
            if (pxe_point_in_rect(mx, my, 120, 98, 92, 28))  trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_SUN, 9990, 0, 0, 0);
            if (pxe_point_in_rect(mx, my, 218, 98, 100, 28)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_ADD_COINS, 100, 0, 0, 0);
            if (pxe_point_in_rect(mx, my, 324, 98, 100, 28)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_COINS, 99999, 0, 0, 0);
            if (pxe_point_in_rect(mx, my, 430, 98, 110, 28)) { g_app.confirm_clear_coins = 1; return; }

            static const uint32_t kLeftBits[7] = {
                PVZ_TF_LOCK_SUN, PVZ_TF_LOCK_COINS, PVZ_TF_NO_COOLDOWN,
                PVZ_TF_TRIPLE_WALLNUT, PVZ_TF_TRIPLE_PUMPKIN, PVZ_TF_FAST_COB, PVZ_TF_FAST_CHOMPER
            };
            static const uint32_t kRightBits[7] = {
                PVZ_TF_AUTO_COLLECT, PVZ_TF_BOOST_RESOURCES, PVZ_TF_OVERLAP_PLANT,
                PVZ_TF_RUN_IN_BG, PVZ_TF_VASE_XRAY, PVZ_TF_IZE_SHOVEL, PVZ_TF_UNLOCK_HIDDEN
            };
            for (int r = 0; r < 7; ++r) {
                if (pxe_point_in_rect(mx, my, 24, 140 + r * 26, 300, 22)) toggle_flag(kLeftBits[r]);
                if (pxe_point_in_rect(mx, my, 348, 140 + r * 26, 310, 22)) toggle_flag(kRightBits[r]);
            }
            if (pxe_point_in_rect(mx, my, 392, 400, 130, 28)) {
                trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_SLOT, g_app.sel_slot, g_app.sel_seed, 0, 0);
            }
        }
        for (int i = 0; i < 10; ++i) {
            if (pxe_point_in_rect(mx, my, 22 + i * 36, 364, 32, 26)) g_app.sel_slot = i;
        }
        if (pxe_point_in_rect(mx, my, 22, 400, 44, 28)) {
            g_app.sel_seed = (g_app.sel_seed + NUM_SEED_CHOICES - 1) % NUM_SEED_CHOICES;
        }
        if (pxe_point_in_rect(mx, my, 338, 400, 44, 28)) {
            g_app.sel_seed = (g_app.sel_seed + 1) % NUM_SEED_CHOICES;
        }
    } else if (g_app.tab == 1) {
        int per_page = 24;
        if (alive) {
            for (int i = 0; i < per_page; ++i) {
                int idx = g_app.jump_scroll + i;
                if (idx >= NUM_JUMP_MODES) break;
                int col = i % 4, row = i / 4;
                if (pxe_point_in_rect(mx, my, 22 + col * 158, 102 + row * 48, 150, 38)) {
                    trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_JUMP_LEVEL,
                                         kJumpModes[idx].game_mode, kJumpModes[idx].adv_level, 0, 0);
                    return;
                }
            }
        }
        if (pxe_point_in_rect(mx, my, 22, 410, 110, 28) && g_app.jump_scroll > 0) {
            g_app.jump_scroll -= per_page;
            if (g_app.jump_scroll < 0) g_app.jump_scroll = 0;
        }
        if (pxe_point_in_rect(mx, my, 144, 410, 110, 28) && g_app.jump_scroll + per_page < NUM_JUMP_MODES) {
            g_app.jump_scroll += per_page;
        }
    } else if (g_app.tab == 2 && alive) {
        if (pxe_point_in_rect(mx, my, 22, 126, 120, 30))  trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_GARDEN_ITEM, 5, 100, 0, 0);
        if (pxe_point_in_rect(mx, my, 150, 126, 120, 30)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_GARDEN_ITEM, 0, 1000, 0, 0);
        if (pxe_point_in_rect(mx, my, 278, 126, 120, 30)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_GARDEN_ITEM, 1, 99, 0, 0);
        if (pxe_point_in_rect(mx, my, 406, 126, 120, 30)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_GARDEN_ITEM, 2, 99, 0, 0);
        if (pxe_point_in_rect(mx, my, 534, 126, 120, 30)) {
            trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_GARDEN_ITEM, 3, 99, 0, 0);
            trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_GARDEN_ITEM, 4, 99, 0, 0);
        }
        if (pxe_point_in_rect(mx, my, 22, 206, 56, 28) && g_app.sel_pot > 0) g_app.sel_pot--;
        if (pxe_point_in_rect(mx, my, 270, 206, 56, 28) && g_app.sel_pot + 1 < PVZ_TRAINER_MAX_POTS) g_app.sel_pot++;

        pvz_potted_info_t cur = g_app.shm->potted[g_app.sel_pot];
        if (g_app.sel_pot >= g_app.shm->potted_count) {
            cur.seed_type = 38; cur.garden = 0; cur.facing = 0; cur.color = 2; cur.age = 3;
        }
        if (pxe_point_in_rect(mx, my, 22, 280, 150, 30)) {
            trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_POTTED, g_app.sel_pot, 38, cur.garden, (cur.facing) | (2 << 8) | (3 << 16));
        }
        if (pxe_point_in_rect(mx, my, 182, 280, 150, 30)) {
            trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_POTTED, g_app.sel_pot, cur.seed_type, cur.garden, (cur.facing) | (cur.color << 8) | (3 << 16));
        }
        if (pxe_point_in_rect(mx, my, 342, 280, 150, 30)) {
            trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_POTTED, g_app.sel_pot, cur.seed_type, cur.garden, ((cur.facing ^ 1) & 1) | (cur.color << 8) | (cur.age << 16));
        }
        if (pxe_point_in_rect(mx, my, 502, 280, 150, 30)) {
            trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_SET_POTTED, g_app.sel_pot, cur.seed_type, (cur.garden + 1) & 3, (cur.facing) | (cur.color << 8) | (cur.age << 16));
        }
    } else if (g_app.tab == 3 && alive) {
        if (pxe_point_in_rect(mx, my, 22, 106, 195, 42))  trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_ZOMBIE_ACTION, 0, 0, 0, 0);
        if (pxe_point_in_rect(mx, my, 232, 106, 195, 42)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_ZOMBIE_ACTION, 1, 0, 0, 0);
        if (pxe_point_in_rect(mx, my, 442, 106, 195, 42)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_ZOMBIE_ACTION, 2, 0, 0, 0);
        if (pxe_point_in_rect(mx, my, 22, 162, 195, 42))  trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_ZOMBIE_ACTION, 3, 0, 0, 0);
        if (pxe_point_in_rect(mx, my, 232, 162, 195, 42)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_ZOMBIE_ACTION, 4, 0, 0, 0);
        if (pxe_point_in_rect(mx, my, 442, 162, 195, 42)) trainer_ipc_send_cmd(g_app.shm, PVZ_CMD_ZOMBIE_ACTION, 5, 0, 0, 0);

        if (pxe_point_in_rect(mx, my, 22, 272, 110, 32))  trainer_ipc_push_toggles(g_app.shm, g_app.shm->active_flags, -1, -1, 50);
        if (pxe_point_in_rect(mx, my, 144, 272, 110, 32)) trainer_ipc_push_toggles(g_app.shm, g_app.shm->active_flags, -1, -1, 100);
        if (pxe_point_in_rect(mx, my, 266, 272, 110, 32)) trainer_ipc_push_toggles(g_app.shm, g_app.shm->active_flags, -1, -1, 150);
        if (pxe_point_in_rect(mx, my, 388, 272, 110, 32)) trainer_ipc_push_toggles(g_app.shm, g_app.shm->active_flags, -1, -1, 200);
    } else if (g_app.tab == 4) {
        if (pxe_point_in_rect(mx, my, 544, 102, 110, 28)) {
            pxe_file_dialog_opts_t opts;
            memset(&opts, 0, sizeof(opts));
            opts.mode = PXE_FDLG_OPEN;
            opts.title = "Select main.pak";
            opts.initial_path = "C:\\GAME\\pvz";
            opts.filter_label = "PopCap PAK (*.pak)";
            opts.filter_exts = "pak";
            opts.zh = 1;
            char chosen[256] = {0};
            if (pxe_file_dialog_run(&opts, chosen, sizeof(chosen)) == 1) {
                snprintf(g_app.pak_file, sizeof(g_app.pak_file), "%s", chosen);
            }
        }
        if (pxe_point_in_rect(mx, my, 544, 146, 110, 28)) {
            snprintf(g_app.pak_dir, sizeof(g_app.pak_dir), "C:\\GAME\\pvz\\unpacked");
        }
        if (pxe_point_in_rect(mx, my, 22, 200, 200, 38)) {
            snprintf(g_app.pak_status, sizeof(g_app.pak_status), "Unpacking...");
            draw_ui();
            int n = pvz_pak_unpack(g_app.pak_file, g_app.pak_dir, pak_progress_cb, NULL);
            if (n >= 0) snprintf(g_app.pak_status, sizeof(g_app.pak_status), "Unpacked %d files successfully!", n);
            else        snprintf(g_app.pak_status, sizeof(g_app.pak_status), "Unpack failed (code %d)", n);
        }
        if (pxe_point_in_rect(mx, my, 240, 200, 200, 38)) {
            snprintf(g_app.pak_status, sizeof(g_app.pak_status), "Packing...");
            draw_ui();
            int n = pvz_pak_pack(g_app.pak_dir, g_app.pak_file, pak_progress_cb, NULL);
            if (n >= 0) snprintf(g_app.pak_status, sizeof(g_app.pak_status), "Packed %d files into main.pak!", n);
            else        snprintf(g_app.pak_status, sizeof(g_app.pak_status), "Pack failed (code %d)", n);
        }
    }
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    memset(&g_app, 0, sizeof(g_app));
    snprintf(g_app.pak_file, sizeof(g_app.pak_file), "C:\\GAME\\pvz\\main.pak");
    snprintf(g_app.pak_dir, sizeof(g_app.pak_dir), "C:\\GAME\\pvz\\unpacked");
    snprintf(g_app.pak_status, sizeof(g_app.pak_status), "Ready. Select a PAK file to unpack or pack.");

    g_app.shm = trainer_ipc_connect();

    pxe_win_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    snprintf(desc.title, sizeof(desc.title), "PvZ GOTY Trainer - Pixel Neko OS");
    desc.x = 60;
    desc.y = 40;
    desc.w = WIN_W;
    desc.h = WIN_H;
    desc.flags = PXE_WIN_CENTERED | PXE_WIN_NO_MAXIMIZE;

    g_app.wid = pxe_win_create(&desc, &g_app.surf);
    if (g_app.wid < 0) return 1;

    uint64_t last_redraw = 0;
    draw_ui();
    for (;;) {
        pxe_event_t ev;
        while (pxe_win_poll_event(g_app.wid, &ev) > 0) {
            if (ev.type == PXE_EV_CLOSE) {
                pxe_win_destroy(g_app.wid);
                return 0;
            }
            if (ev.type == PXE_EV_MOUSE_DOWN && (ev.buttons & 1)) {
                handle_click(ev.x, ev.y);
                draw_ui();
            }
            if (ev.type == PXE_EV_REDRAW) {
                draw_ui();
            }
        }
        uint64_t now = pxe_get_ticks_ms();
        if (now - last_redraw >= 250ULL) {
            last_redraw = now;
            draw_ui();
        }
        pxe_sleep_ms(16);
    }
}
