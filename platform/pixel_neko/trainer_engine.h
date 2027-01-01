#ifndef _PVZ_PIXEL_NEKO_TRAINER_ENGINE_H
#define _PVZ_PIXEL_NEKO_TRAINER_ENGINE_H

#include <SDL3/SDL.h>
#include <cstdint>

class LawnApp;

namespace PvzNeko {

struct TrainerState {
    bool lock_sun = false;
    int  lock_sun_val = 9990;
    bool lock_coins = false;
    int  lock_coins_val = 99999; /* 1 unit = $10 -> $999,990 */
    bool no_cooldown = false;
    bool triple_wallnut = false;
    bool triple_pumpkin = false;
    bool fast_cob = false;
    bool fast_chomper = false;
    bool auto_collect = false;
    bool boost_resources = false;
    bool overlap_plant = false;
    bool vase_xray = false;
    bool ize_shovel = false;
    int  zombie_scale_pct = 100; /* 50..200 */
};

extern TrainerState g_trainer;

/* Initialize SHM IPC server (key 0x50565A31) and sync config flags */
void TrainerInit();

/* Handle Ctrl+F1..F12 & Ctrl+NUM0..9 hotkeys; returns true if consumed */
bool TrainerHandleKeyDown(LawnApp* app, SDL_Keycode key, SDL_Keymod mod);

/* Called once per game tick from LawnApp::UpdateFrames() */
void TrainerTick(LawnApp* app);

/* Show translucent HUD toast at top-left for ~2.5s */
void TrainerShowToast(const char* text);

/* Render HUD toast directly onto ARGB32 frame buffer (called before present) */
void TrainerDrawToastARGB32(uint32_t* fb, int w, int h);

/* Safe level jump (kills board & dialogs before starting target mode) */
void TrainerJumpToMode(LawnApp* app, int game_mode, int adventure_level);

/* Check if overlap planting cheat is active (hooked into Board::CanPlantAt) */
bool TrainerOverlapPlantEnabled();

} /* namespace PvzNeko */

#endif /* _PVZ_PIXEL_NEKO_TRAINER_ENGINE_H */
