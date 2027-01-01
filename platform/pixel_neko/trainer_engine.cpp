/*
 * Pixel Neko OS Native Built-in PvZ Trainer Engine & SHM IPC Server
 *
 * Implements all V3.1 + V0.7B GOTY trainer features directly against PvZ-Portable
 * 64-bit C++ game state (Board, Plant, Zombie, Coin, GridItem, PlayerInfo, SeedBank),
 * with Ctrl+F1..F12 / Ctrl+NUM0..9 hotkeys, translucent HUD toast overlay,
 * and shared-memory IPC (key 0x50565A31) for the standalone pvz_trainer.pxe GUI.
 */

#include "trainer_engine.h"
#include "pak_locator.h"
#include "../../trainer/trainer_ipc.h"

#include "LawnApp.h"
#include "Lawn/Board.h"
#include "Lawn/Plant.h"
#include "Lawn/Zombie.h"
#include "Lawn/Coin.h"
#include "Lawn/GridItem.h"
#include "Lawn/SeedPacket.h"
#include "Lawn/System/PlayerInfo.h"
#include "Lawn/System/Music.h"
#include "PvzpLib/PvzpFoley.h"
#include "Resources.h"

extern "C" {
#include <pxe/sys.h>
}

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace PvzNeko {

TrainerState g_trainer;

namespace {

static pvz_trainer_shm_t* g_shm = nullptr;
static char     g_toast_text[128] = {0};
static uint64_t g_toast_expire_ms = 0;

/* Compact 5x7 ASCII bitmap font for HUD toast */
static const uint8_t kFont5x7[96][5] = {
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00}, {0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62}, {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00}, {0x00,0x41,0x22,0x1C,0x00}, {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00}, {0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00}, {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00}, {0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14}, {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E}, {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01}, {0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00}, {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40}, {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46}, {0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F}, {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63}, {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04}, {0x40,0x40,0x40,0x40,0x40},
    {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78}, {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20},
    {0x38,0x44,0x44,0x48,0x7F}, {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00}, {0x7F,0x10,0x28,0x44,0x00},
    {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78}, {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,0x08}, {0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C}, {0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C}, {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00},
    {0x00,0x00,0x7F,0x00,0x00}, {0x00,0x41,0x36,0x08,0x00}, {0x10,0x08,0x08,0x10,0x08}, {0x78,0x46,0x41,0x46,0x78}
};

static uint32_t PackFlags() {
    uint32_t f = 0;
    if (g_trainer.lock_sun)        f |= PVZ_TF_LOCK_SUN;
    if (g_trainer.lock_coins)      f |= PVZ_TF_LOCK_COINS;
    if (g_trainer.no_cooldown)     f |= PVZ_TF_NO_COOLDOWN;
    if (g_trainer.triple_wallnut)  f |= PVZ_TF_TRIPLE_WALLNUT;
    if (g_trainer.triple_pumpkin)  f |= PVZ_TF_TRIPLE_PUMPKIN;
    if (g_trainer.fast_cob)        f |= PVZ_TF_FAST_COB;
    if (g_trainer.fast_chomper)    f |= PVZ_TF_FAST_CHOMPER;
    if (g_trainer.auto_collect)    f |= PVZ_TF_AUTO_COLLECT;
    if (g_trainer.boost_resources) f |= PVZ_TF_BOOST_RESOURCES;
    if (g_trainer.overlap_plant)   f |= PVZ_TF_OVERLAP_PLANT;
    if (g_pvz_cfg.run_in_background) f |= PVZ_TF_RUN_IN_BG;
    if (g_trainer.vase_xray)       f |= PVZ_TF_VASE_XRAY;
    if (g_trainer.ize_shovel)      f |= PVZ_TF_IZE_SHOVEL;
    if (g_pvz_cfg.unlock_hidden_levels) f |= PVZ_TF_UNLOCK_HIDDEN;
    if (g_pvz_cfg.unlock_all_modes)     f |= PVZ_TF_UNLOCK_ALL_MODES;
    return f;
}

static void UnpackFlags(uint32_t f) {
    g_trainer.lock_sun        = (f & PVZ_TF_LOCK_SUN) != 0;
    g_trainer.lock_coins      = (f & PVZ_TF_LOCK_COINS) != 0;
    g_trainer.no_cooldown     = (f & PVZ_TF_NO_COOLDOWN) != 0;
    g_trainer.triple_wallnut  = (f & PVZ_TF_TRIPLE_WALLNUT) != 0;
    g_trainer.triple_pumpkin  = (f & PVZ_TF_TRIPLE_PUMPKIN) != 0;
    g_trainer.fast_cob        = (f & PVZ_TF_FAST_COB) != 0;
    g_trainer.fast_chomper    = (f & PVZ_TF_FAST_CHOMPER) != 0;
    g_trainer.auto_collect    = (f & PVZ_TF_AUTO_COLLECT) != 0;
    g_trainer.boost_resources = (f & PVZ_TF_BOOST_RESOURCES) != 0;
    g_trainer.overlap_plant   = (f & PVZ_TF_OVERLAP_PLANT) != 0;
    g_trainer.vase_xray       = (f & PVZ_TF_VASE_XRAY) != 0;
    g_trainer.ize_shovel      = (f & PVZ_TF_IZE_SHOVEL) != 0;

    int new_bg  = (f & PVZ_TF_RUN_IN_BG) ? 1 : 0;
    int new_hid = (f & PVZ_TF_UNLOCK_HIDDEN) ? 1 : 0;
    int new_all = (f & PVZ_TF_UNLOCK_ALL_MODES) ? 1 : 0;
    if (new_bg != g_pvz_cfg.run_in_background ||
        new_hid != g_pvz_cfg.unlock_hidden_levels ||
        new_all != g_pvz_cfg.unlock_all_modes) {
        g_pvz_cfg.run_in_background = new_bg;
        g_pvz_cfg.unlock_hidden_levels = new_hid;
        g_pvz_cfg.unlock_all_modes = new_all;
        pvz_config_save();
    }
}

static void DoZombieAction(LawnApp* app, int action) {
    if (!app || !app->mBoard) return;
    Board* b = app->mBoard;
    switch (action) {
    case 0: /* Ultimate Nuke */
        app->AddPvzpParticle(400.0f, 300.0f, 400000, ParticleEffect::PARTICLE_DOOM);
        app->PlaySample(Sexy::SOUND_DOOMSHROOM);
        b->ShakeBoard(12, -12);
        for (Zombie* z : b->mZombies) {
            if (!z->mDead) z->ApplyBurn();
        }
        TrainerShowToast("[Trainer] Ultimate Nuke!");
        break;
    case 1: /* Kill All */
        for (Zombie* z : b->mZombies) {
            if (!z->mDead) z->DieWithLoot();
        }
        TrainerShowToast("[Trainer] Killed All Zombies");
        break;
    case 2: /* Reveal Invisible */
        for (Zombie* z : b->mZombies) {
            if (!z->mDead) z->mZombieFade = 0;
        }
        TrainerShowToast("[Trainer] Revealed Invisible Zombies");
        break;
    case 3: /* Butter All */
        for (Zombie* z : b->mZombies) {
            if (!z->mDead) z->ApplyButter();
        }
        TrainerShowToast("[Trainer] Buttered All Zombies");
        break;
    case 4: /* Hypnotize All */
        for (Zombie* z : b->mZombies) {
            if (!z->mDead && !z->mMindControlled) z->StartMindControlled();
        }
        TrainerShowToast("[Trainer] Hypnotized All Zombies");
        break;
    case 5: /* Chill / Freeze All */
        for (Zombie* z : b->mZombies) {
            if (!z->mDead) z->ApplyChill(true);
        }
        TrainerShowToast("[Trainer] Froze All Zombies");
        break;
    default:
        break;
    }
}

static void ProcessIPCCommands(LawnApp* app) {
    if (!g_shm || g_shm->magic != PVZ_TRAINER_SHM_MAGIC) return;

    while (g_shm->cmd_read_seq != g_shm->cmd_write_seq) {
        uint32_t seq = g_shm->cmd_read_seq;
        const pvz_trainer_cmd_t cmd = g_shm->cmds[seq % PVZ_TRAINER_CMD_CAP];
        g_shm->cmd_read_seq = seq + 1;

        switch (cmd.cmd) {
        case PVZ_CMD_SET_SUN:
            if (app->mBoard) {
                app->mBoard->mSunMoney = std::clamp(cmd.arg0, 0, 99990);
                g_trainer.lock_sun_val = app->mBoard->mSunMoney;
                char buf[64]; std::snprintf(buf, sizeof(buf), "[Trainer] Sun = %d", app->mBoard->mSunMoney);
                TrainerShowToast(buf);
            }
            break;
        case PVZ_CMD_ADD_SUN:
            if (app->mBoard) {
                app->mBoard->AddSunMoney(cmd.arg0);
                char buf[64]; std::snprintf(buf, sizeof(buf), "[Trainer] Sun +%d", cmd.arg0);
                TrainerShowToast(buf);
            }
            break;
        case PVZ_CMD_SET_COINS:
            if (app->mPlayerInfo) {
                app->mPlayerInfo->mCoins = std::clamp(cmd.arg0, 0, 99999);
                g_trainer.lock_coins_val = app->mPlayerInfo->mCoins;
                app->mPlayerInfo->SaveDetails();
                char buf[64]; std::snprintf(buf, sizeof(buf), "[Trainer] Coins = $%d", app->mPlayerInfo->mCoins * 10);
                TrainerShowToast(buf);
            }
            break;
        case PVZ_CMD_ADD_COINS:
            if (app->mPlayerInfo) {
                app->mPlayerInfo->AddCoins(cmd.arg0);
                app->mPlayerInfo->SaveDetails();
                char buf[64]; std::snprintf(buf, sizeof(buf), "[Trainer] Coins +$%d", cmd.arg0 * 10);
                TrainerShowToast(buf);
            }
            break;
        case PVZ_CMD_CLEAR_COINS:
            if (app->mPlayerInfo) {
                app->mPlayerInfo->mCoins = 0;
                g_trainer.lock_coins = false;
                app->mPlayerInfo->SaveDetails();
                TrainerShowToast("[Trainer] Coins Cleared");
            }
            break;
        case PVZ_CMD_SET_TOGGLES:
            UnpackFlags(g_shm->desired_flags);
            if (g_shm->desired_lock_sun >= 0) g_trainer.lock_sun_val = g_shm->desired_lock_sun;
            if (g_shm->desired_lock_coins >= 0) g_trainer.lock_coins_val = g_shm->desired_lock_coins;
            if (g_shm->desired_zombie_scale_pct >= 50 && g_shm->desired_zombie_scale_pct <= 200) {
                g_trainer.zombie_scale_pct = g_shm->desired_zombie_scale_pct;
            }
            TrainerShowToast("[Trainer] Options Updated");
            break;
        case PVZ_CMD_SET_SLOT:
            if (app->mBoard && app->mBoard->mSeedBank &&
                cmd.arg0 >= 0 && cmd.arg0 < SEEDBANK_MAX &&
                cmd.arg1 >= 0 && cmd.arg1 < SeedType::NUM_SEED_TYPES) {
                app->mBoard->mSeedBank->mSeedPackets[cmd.arg0].SetPacketType(static_cast<SeedType>(cmd.arg1));
                char buf[64]; std::snprintf(buf, sizeof(buf), "[Trainer] Slot %d -> Seed %d", cmd.arg0 + 1, cmd.arg1);
                TrainerShowToast(buf);
            }
            break;
        case PVZ_CMD_JUMP_LEVEL:
            TrainerJumpToMode(app, cmd.arg0, cmd.arg1);
            break;
        case PVZ_CMD_SET_GARDEN_ITEM:
            if (app->mPlayerInfo) {
                auto& p = app->mPlayerInfo->mPurchases;
                switch (cmd.arg0) {
                case 0: p[StoreItem::STORE_ITEM_TREE_OF_WISDOM] = static_cast<uint32_t>(std::max(1, cmd.arg1)); break;
                case 1: p[StoreItem::STORE_ITEM_TREE_FOOD] = PURCHASE_COUNT_OFFSET + static_cast<uint32_t>(std::clamp(cmd.arg1, 0, 999)); break;
                case 2: p[StoreItem::STORE_ITEM_FERTILIZER] = PURCHASE_COUNT_OFFSET + static_cast<uint32_t>(std::clamp(cmd.arg1, 0, 999)); break;
                case 3: p[StoreItem::STORE_ITEM_CHOCOLATE] = PURCHASE_COUNT_OFFSET + static_cast<uint32_t>(std::clamp(cmd.arg1, 0, 999)); break;
                case 4: p[StoreItem::STORE_ITEM_BUG_SPRAY] = PURCHASE_COUNT_OFFSET + static_cast<uint32_t>(std::clamp(cmd.arg1, 0, 999)); break;
                case 5: p[StoreItem::STORE_ITEM_TREE_OF_WISDOM] = std::max<uint32_t>(1, p[StoreItem::STORE_ITEM_TREE_OF_WISDOM]) + 100; break;
                default: break;
                }
                app->mPlayerInfo->SaveDetails();
                TrainerShowToast("[Trainer] Zen Garden Updated");
            }
            break;
        case PVZ_CMD_SET_POTTED:
            if (app->mPlayerInfo && cmd.arg0 >= 0 && cmd.arg0 < MAX_POTTED_PLANTS) {
                if (cmd.arg0 >= app->mPlayerInfo->mNumPottedPlants && cmd.arg0 < PVZ_TRAINER_MAX_POTS) {
                    app->mPlayerInfo->mPottedPlant[cmd.arg0].InitializePottedPlant(static_cast<SeedType>(std::clamp(cmd.arg1, 0, 47)));
                    app->mPlayerInfo->mNumPottedPlants = cmd.arg0 + 1;
                }
                PottedPlant& pot = app->mPlayerInfo->mPottedPlant[cmd.arg0];
                if (cmd.arg1 >= 0 && cmd.arg1 < SeedType::NUM_SEED_TYPES)
                    pot.mSeedType = static_cast<SeedType>(cmd.arg1);
                if (cmd.arg2 >= 0 && cmd.arg2 <= 3)
                    pot.mWhichZenGarden = static_cast<GardenType>(cmd.arg2);
                pot.mFacing = (cmd.arg3 & 0xFF) ? PottedPlant::FACING_LEFT : PottedPlant::FACING_RIGHT;
                int color = (cmd.arg3 >> 8) & 0xFF;
                int age   = (cmd.arg3 >> 16) & 0xFF;
                if (color >= 0 && color <= 12) pot.mDrawVariation = static_cast<DrawVariation>(color);
                if (age >= 0 && age <= 3) pot.mPlantAge = static_cast<PottedPlantAge>(age);
                app->mPlayerInfo->SaveDetails();
                TrainerShowToast("[Trainer] Potted Plant Updated");
            }
            break;
        case PVZ_CMD_ZOMBIE_ACTION:
            DoZombieAction(app, cmd.arg0);
            break;
        default:
            break;
        }
    }
}

static void PublishTelemetry(LawnApp* app) {
    if (!g_shm) return;
    g_shm->magic = PVZ_TRAINER_SHM_MAGIC;
    g_shm->version = PVZ_TRAINER_SHM_VER;
    g_shm->game_heartbeat_ms = pxe_get_ticks_ms();
    g_shm->game_pid = static_cast<uint32_t>(pxe_getpid());
    g_shm->in_board = (app && app->mBoard) ? 1u : 0u;
    g_shm->game_mode = app ? static_cast<int32_t>(app->mGameMode) : 0;

    if (app && app->mPlayerInfo) {
        PlayerInfo* pi = app->mPlayerInfo;
        g_shm->adventure_level = pi->mLevel;
        g_shm->coins = pi->mCoins;
        g_shm->tree_height = static_cast<int32_t>(pi->mPurchases[StoreItem::STORE_ITEM_TREE_OF_WISDOM]);
        auto norm_cnt = [](uint32_t v) -> int32_t {
            return (v >= PURCHASE_COUNT_OFFSET) ? static_cast<int32_t>(v - PURCHASE_COUNT_OFFSET) : 0;
        };
        g_shm->tree_food  = norm_cnt(pi->mPurchases[StoreItem::STORE_ITEM_TREE_FOOD]);
        g_shm->fertilizer = norm_cnt(pi->mPurchases[StoreItem::STORE_ITEM_FERTILIZER]);
        g_shm->chocolate  = norm_cnt(pi->mPurchases[StoreItem::STORE_ITEM_CHOCOLATE]);
        g_shm->bug_spray  = norm_cnt(pi->mPurchases[StoreItem::STORE_ITEM_BUG_SPRAY]);

        int pc = std::min<int>(pi->mNumPottedPlants, PVZ_TRAINER_MAX_POTS);
        g_shm->potted_count = pc;
        for (int i = 0; i < pc; ++i) {
            const PottedPlant& pot = pi->mPottedPlant[i];
            g_shm->potted[i].seed_type = static_cast<int32_t>(pot.mSeedType);
            g_shm->potted[i].garden    = static_cast<int32_t>(pot.mWhichZenGarden);
            g_shm->potted[i].facing    = static_cast<int32_t>(pot.mFacing);
            g_shm->potted[i].color     = static_cast<int32_t>(pot.mDrawVariation);
            g_shm->potted[i].age       = static_cast<int32_t>(pot.mPlantAge);
        }
    }

    if (app && app->mBoard) {
        Board* b = app->mBoard;
        g_shm->sun = b->mSunMoney;
        int zc = 0;
        for (Zombie* z : b->mZombies) { if (!z->mDead) ++zc; }
        g_shm->zombie_count = zc;
        if (b->mSeedBank) {
            int sc = std::clamp<int>(b->mSeedBank->mNumPackets, 0, 10);
            g_shm->slot_count = sc;
            for (int i = 0; i < 10; ++i) {
                g_shm->slot_seeds[i] = (i < sc) ? static_cast<int32_t>(b->mSeedBank->mSeedPackets[i].mPacketType) : -1;
            }
        }
    }

    g_shm->active_flags = PackFlags();
    g_shm->active_zombie_scale_pct = g_trainer.zombie_scale_pct;
}

} /* namespace */

void TrainerInit() {
    void* ptr = pxe_shm_attach(PVZ_TRAINER_SHM_KEY);
    if (ptr) {
        g_shm = static_cast<pvz_trainer_shm_t*>(ptr);
        if (g_shm->magic != PVZ_TRAINER_SHM_MAGIC) {
            std::memset(g_shm, 0, sizeof(pvz_trainer_shm_t));
            g_shm->magic = PVZ_TRAINER_SHM_MAGIC;
            g_shm->version = PVZ_TRAINER_SHM_VER;
            g_shm->active_zombie_scale_pct = 100;
            g_shm->desired_zombie_scale_pct = 100;
            g_shm->desired_lock_sun = -1;
            g_shm->desired_lock_coins = -1;
        }
        g_shm->active_flags = PackFlags();
        g_shm->desired_flags = g_shm->active_flags;
    }
}

void TrainerShowToast(const char* text) {
    if (!text) return;
    std::snprintf(g_toast_text, sizeof(g_toast_text), "%s", text);
    g_toast_expire_ms = pxe_get_ticks_ms() + 2600ULL;
}

bool TrainerOverlapPlantEnabled() {
    return g_trainer.overlap_plant;
}

void TrainerJumpToMode(LawnApp* app, int game_mode, int adventure_level) {
    if (!app) return;
    if (game_mode < 0 || game_mode >= GameMode::NUM_GAME_MODES) return;
    if (game_mode == GameMode::GAMEMODE_ADVENTURE && app->mPlayerInfo && adventure_level >= 1 && adventure_level <= 50) {
        app->mPlayerInfo->SetLevel(adventure_level);
        app->mPlayerInfo->SaveDetails();
    }
    while (!app->mDialogMap.empty()) {
        app->KillDialog(app->mDialogMap.begin()->first);
    }
    app->KillGameSelector();
    app->KillChallengeScreen();
    app->KillAwardScreen();
    app->KillCreditScreen();
    if (app->mBoard) {
        app->mBoardResult = BoardResult::BOARDRESULT_CHEAT;
        app->KillBoard();
    }
    app->PreNewGame(static_cast<GameMode>(game_mode), false);
    char buf[64];
    if (game_mode == GameMode::GAMEMODE_ADVENTURE) {
        std::snprintf(buf, sizeof(buf), "[Trainer] Jump Adventure %d-%d",
                      (adventure_level - 1) / 10 + 1, (adventure_level - 1) % 10 + 1);
    } else {
        std::snprintf(buf, sizeof(buf), "[Trainer] Jump Mode #%d", game_mode);
    }
    TrainerShowToast(buf);
}

bool TrainerHandleKeyDown(LawnApp* app, SDL_Keycode key, SDL_Keymod mod) {
    if (!g_pvz_cfg.trainer_hotkeys || !(mod & SDL_KMOD_CTRL) || !app) return false;

    switch (key) {
    case SDLK_F1:
        if (app->mBoard) {
            app->mBoard->AddSunMoney(1000);
            TrainerShowToast("[Trainer] Sun +1000");
        }
        return true;
    case SDLK_F2:
        g_trainer.no_cooldown = !g_trainer.no_cooldown;
        TrainerShowToast(g_trainer.no_cooldown ? "[Trainer] No Cooldown: ON" : "[Trainer] No Cooldown: OFF");
        return true;
    case SDLK_F3:
        g_trainer.triple_wallnut = !g_trainer.triple_wallnut;
        TrainerShowToast(g_trainer.triple_wallnut ? "[Trainer] 3x Wall-nut HP: ON" : "[Trainer] 3x Wall-nut HP: OFF");
        return true;
    case SDLK_F4:
        g_trainer.triple_pumpkin = !g_trainer.triple_pumpkin;
        TrainerShowToast(g_trainer.triple_pumpkin ? "[Trainer] 3x Pumpkin HP: ON" : "[Trainer] 3x Pumpkin HP: OFF");
        return true;
    case SDLK_F5:
        g_trainer.fast_cob = !g_trainer.fast_cob;
        TrainerShowToast(g_trainer.fast_cob ? "[Trainer] Fast Cob Cannon: ON" : "[Trainer] Fast Cob Cannon: OFF");
        return true;
    case SDLK_F6:
        g_trainer.fast_chomper = !g_trainer.fast_chomper;
        TrainerShowToast(g_trainer.fast_chomper ? "[Trainer] Fast Chomper: ON" : "[Trainer] Fast Chomper: OFF");
        return true;
    case SDLK_F7:
        g_trainer.auto_collect = !g_trainer.auto_collect;
        TrainerShowToast(g_trainer.auto_collect ? "[Trainer] Auto-Collect: ON" : "[Trainer] Auto-Collect: OFF");
        return true;
    case SDLK_F8:
        g_trainer.boost_resources = !g_trainer.boost_resources;
        TrainerShowToast(g_trainer.boost_resources ? "[Trainer] Boost Resources: ON" : "[Trainer] Boost Resources: OFF");
        return true;
    case SDLK_F9:
        g_trainer.overlap_plant = !g_trainer.overlap_plant;
        TrainerShowToast(g_trainer.overlap_plant ? "[Trainer] Overlap Planting: ON" : "[Trainer] Overlap Planting: OFF");
        return true;
    case SDLK_F10:
        g_pvz_cfg.run_in_background = !g_pvz_cfg.run_in_background;
        pvz_config_save();
        TrainerShowToast(g_pvz_cfg.run_in_background ? "[Trainer] Run in Background: ON" : "[Trainer] Run in Background: OFF");
        return true;
    case SDLK_F11:
        if (app->mPlayerInfo) {
            app->mPlayerInfo->AddCoins(100); /* +$1000 */
            app->mPlayerInfo->SaveDetails();
            TrainerShowToast("[Trainer] Coins +$1000");
        }
        return true;
    case SDLK_F12:
        if (app->mPlayerInfo) {
            uint32_t& h = app->mPlayerInfo->mPurchases[StoreItem::STORE_ITEM_TREE_OF_WISDOM];
            h = (h < 1 ? 1 : h) + 100;
            app->mPlayerInfo->SaveDetails();
            TrainerShowToast("[Trainer] Tree of Wisdom +100m");
        }
        return true;
    case SDLK_KP_0:
        DoZombieAction(app, 0);
        return true;
    case SDLK_KP_1:
        TrainerJumpToMode(app, GameMode::GAMEMODE_SURVIVAL_ENDLESS_STAGE_3, 1);
        return true;
    case SDLK_KP_2:
        TrainerJumpToMode(app, GameMode::GAMEMODE_PUZZLE_I_ZOMBIE_ENDLESS, 1);
        return true;
    case SDLK_KP_3:
        TrainerJumpToMode(app, GameMode::GAMEMODE_SCARY_POTTER_ENDLESS, 1);
        return true;
    case SDLK_KP_4:
        TrainerJumpToMode(app, GameMode::GAMEMODE_CHALLENGE_ZEN_GARDEN, 1);
        return true;
    case SDLK_KP_9:
        g_trainer.vase_xray = !g_trainer.vase_xray;
        TrainerShowToast(g_trainer.vase_xray ? "[Trainer] Vase X-Ray: ON" : "[Trainer] Vase X-Ray: OFF");
        return true;
    default:
        return false;
    }
}

void TrainerTick(LawnApp* app) {
    if (!app) return;

    ProcessIPCCommands(app);

    if (g_trainer.lock_coins && app->mPlayerInfo) {
        app->mPlayerInfo->mCoins = g_trainer.lock_coins_val;
    }

    Board* b = app->mBoard;
    if (b) {
        if (g_trainer.lock_sun) {
            b->mSunMoney = g_trainer.lock_sun_val;
        }
        if (g_trainer.ize_shovel) {
            b->mShowShovel = true;
        }
        if (g_trainer.no_cooldown && b->mSeedBank) {
            for (int i = 0; i < b->mSeedBank->mNumPackets && i < SEEDBANK_MAX; ++i) {
                SeedPacket& sp = b->mSeedBank->mSeedPackets[i];
                if (sp.mRefreshing) {
                    sp.mRefreshCounter = sp.mRefreshTime;
                    sp.mRefreshing = false;
                    sp.mActive = true;
                }
            }
        }

        /* Plants effects */
        if (g_trainer.triple_wallnut || g_trainer.triple_pumpkin ||
            g_trainer.fast_cob || g_trainer.fast_chomper) {
            for (Plant* p : b->mPlants) {
                if (p->mDead) continue;
                if (g_trainer.triple_wallnut &&
                    (p->mSeedType == SeedType::SEED_WALLNUT || p->mSeedType == SeedType::SEED_TALLNUT)) {
                    int baseMax = (p->mSeedType == SeedType::SEED_TALLNUT) ? 8000 : 4000;
                    int target = baseMax * 3;
                    if (p->mPlantMaxHealth < target) {
                        p->mPlantMaxHealth = target;
                        p->mPlantHealth = target;
                    }
                }
                if (g_trainer.triple_pumpkin && p->mSeedType == SeedType::SEED_PUMPKINSHELL) {
                    int target = 4000 * 3;
                    if (p->mPlantMaxHealth < target) {
                        p->mPlantMaxHealth = target;
                        p->mPlantHealth = target;
                    }
                }
                if (g_trainer.fast_cob && p->mSeedType == SeedType::SEED_COBCANNON) {
                    if (p->mState == PlantState::STATE_COBCANNON_ARMING && p->mStateCountdown > 10) {
                        p->mStateCountdown = 10;
                    }
                }
                if (g_trainer.fast_chomper && p->mSeedType == SeedType::SEED_CHOMPER) {
                    if (p->mState == PlantState::STATE_CHOMPER_DIGESTING && p->mStateCountdown > 10) {
                        p->mStateCountdown = 10;
                    }
                }
            }
        }

        /* Coins & Sun: Auto-collect + Resource Boost */
        if (g_trainer.auto_collect || g_trainer.boost_resources) {
            for (Coin* c : b->mCoins) {
                if (c->mDead || c->mIsBeingCollected) continue;
                if (g_trainer.boost_resources) {
                    if (c->mType == CoinType::COIN_SMALLSUN || c->mType == CoinType::COIN_SUN) {
                        c->mType = CoinType::COIN_LARGESUN;
                    } else if (c->mType == CoinType::COIN_SILVER || c->mType == CoinType::COIN_GOLD) {
                        c->mType = CoinType::COIN_DIAMOND;
                    }
                }
                if (g_trainer.auto_collect && (c->IsSun() || c->IsMoney()) && c->mCoinAge > 12) {
                    c->Collect();
                }
            }
        }

        /* Vase X-Ray */
        if (g_trainer.vase_xray) {
            for (GridItem* gi : b->mGridItems) {
                if (!gi->mDead && gi->mGridItemType == GridItemType::GRIDITEM_SCARY_POT) {
                    gi->mTransparentCounter = 200;
                }
            }
        }

        /* Zombie Scale */
        if (g_trainer.zombie_scale_pct != 100) {
            float targetScale = static_cast<float>(g_trainer.zombie_scale_pct) / 100.0f;
            for (Zombie* z : b->mZombies) {
                if (!z->mDead) z->mScaleZombie = targetScale;
            }
        }
    }

    PublishTelemetry(app);
}

void TrainerDrawToastARGB32(uint32_t* fb, int w, int h) {
    if (!fb || g_toast_text[0] == '\0') return;
    uint64_t now = pxe_get_ticks_ms();
    if (now >= g_toast_expire_ms) {
        g_toast_text[0] = '\0';
        return;
    }

    int len = static_cast<int>(std::strlen(g_toast_text));
    int scale = 2;
    int box_w = std::min(w - 20, len * 6 * scale + 16);
    int box_h = 7 * scale + 12;
    int bx = 10, by = 10;

    for (int y = by; y < by + box_h && y < h; ++y) {
        uint32_t* row = fb + y * w;
        for (int x = bx; x < bx + box_w && x < w; ++x) {
            bool border = (y == by || y == by + box_h - 1 || x == bx || x == bx + box_w - 1);
            if (border) {
                row[x] = 0xFF6CE26CU;
            } else {
                uint32_t dst = row[x];
                uint32_t r = ((dst >> 16) & 0xFFu) >> 2;
                uint32_t g = ((dst >> 8) & 0xFFu) >> 2;
                uint32_t b = (dst & 0xFFu) >> 2;
                row[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
    }

    int tx = bx + 8;
    int ty = by + 6;
    for (int i = 0; i < len && tx + 6 * scale < bx + box_w; ++i) {
        unsigned char ch = static_cast<unsigned char>(g_toast_text[i]);
        if (ch < 32 || ch > 127) ch = '?';
        const uint8_t* glyph = kFont5x7[ch - 32];
        for (int col = 0; col < 5; ++col) {
            uint8_t bits = glyph[col];
            for (int row_i = 0; row_i < 7; ++row_i) {
                if (!(bits & (1u << row_i))) continue;
                for (int sy = 0; sy < scale; ++sy) {
                    int py = ty + row_i * scale + sy;
                    if (py < 0 || py >= h) continue;
                    for (int sx = 0; sx < scale; ++sx) {
                        int px = tx + col * scale + sx;
                        if (px >= 0 && px < w) fb[py * w + px] = 0xFFE8FFE8u;
                    }
                }
            }
        }
        tx += 6 * scale;
    }
}

} /* namespace PvzNeko */

extern "C" void pvz_trainer_draw_toast(uint32_t* fb, int w, int h) {
    PvzNeko::TrainerDrawToastARGB32(fb, w, h);
}
