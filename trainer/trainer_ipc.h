#ifndef _PVZ_TRAINER_IPC_H
#define _PVZ_TRAINER_IPC_H

#include <stdint.h>

#define PVZ_TRAINER_SHM_KEY    0x50565A31ULL /* 'PVZ1' */
#define PVZ_TRAINER_SHM_MAGIC  0x54524E31U   /* 'TRN1' */
#define PVZ_TRAINER_SHM_VER    1U
#define PVZ_TRAINER_CMD_CAP    16
#define PVZ_TRAINER_MAX_POTS   32

/* Commands from pvz_trainer.pxe -> pvz.pxe */
enum {
    PVZ_CMD_NONE = 0,
    PVZ_CMD_SET_SUN = 1,          /* arg0 = sun */
    PVZ_CMD_ADD_SUN = 2,          /* arg0 = delta */
    PVZ_CMD_SET_COINS = 3,        /* arg0 = coins (1 unit = $10) */
    PVZ_CMD_ADD_COINS = 4,        /* arg0 = delta */
    PVZ_CMD_CLEAR_COINS = 5,
    PVZ_CMD_SET_TOGGLES = 6,      /* reads desired_* fields from shm */
    PVZ_CMD_SET_SLOT = 7,         /* arg0 = slot(0..9), arg1 = seed_type */
    PVZ_CMD_JUMP_LEVEL = 8,       /* arg0 = GameMode enum, arg1 = adventure_level(1..50) */
    PVZ_CMD_SET_GARDEN_ITEM = 9,  /* arg0 = item(0=tree_h,1=tree_food,2=fert,3=choc,4=spray,5=tree+100), arg1 = val */
    PVZ_CMD_SET_POTTED = 10,      /* arg0 = pot_idx, arg1 = seed, arg2 = garden, arg3 = facing|(color<<8)|(age<<16) */
    PVZ_CMD_ZOMBIE_ACTION = 11    /* arg0 = 0:nuke, 1:kill_all, 2:reveal, 3:butter, 4:hypno, 5:chill */
};

typedef struct {
    uint32_t seq;
    uint32_t cmd;
    int32_t  arg0;
    int32_t  arg1;
    int32_t  arg2;
    int32_t  arg3;
} pvz_trainer_cmd_t;

typedef struct {
    int32_t seed_type;
    int32_t garden;   /* 0=Zen, 1=Mushroom, 2=Wheelbarrow, 3=Aquarium */
    int32_t facing;   /* 0=Right, 1=Left */
    int32_t color;    /* 0..9 */
    int32_t age;      /* 0=Sprout, 1=Small, 2=Medium, 3=Full */
} pvz_potted_info_t;

/* Toggle bitmask */
#define PVZ_TF_LOCK_SUN          (1u << 0)
#define PVZ_TF_LOCK_COINS        (1u << 1)
#define PVZ_TF_NO_COOLDOWN       (1u << 2)
#define PVZ_TF_TRIPLE_WALLNUT    (1u << 3)
#define PVZ_TF_TRIPLE_PUMPKIN    (1u << 4)
#define PVZ_TF_FAST_COB          (1u << 5)
#define PVZ_TF_FAST_CHOMPER      (1u << 6)
#define PVZ_TF_AUTO_COLLECT      (1u << 7)
#define PVZ_TF_BOOST_RESOURCES   (1u << 8)
#define PVZ_TF_OVERLAP_PLANT     (1u << 9)
#define PVZ_TF_RUN_IN_BG         (1u << 10)
#define PVZ_TF_VASE_XRAY         (1u << 11)
#define PVZ_TF_IZE_SHOVEL        (1u << 12)
#define PVZ_TF_UNLOCK_HIDDEN     (1u << 13)
#define PVZ_TF_UNLOCK_ALL_MODES  (1u << 14)

typedef struct {
    uint32_t magic;
    uint32_t version;
    volatile uint64_t game_heartbeat_ms;
    volatile uint32_t game_pid;
    volatile uint32_t in_board;
    volatile int32_t  game_mode;
    volatile int32_t  adventure_level;
    volatile int32_t  sun;
    volatile int32_t  coins;          /* 1 unit = $10 */
    volatile int32_t  zombie_count;
    volatile int32_t  tree_height;
    volatile int32_t  tree_food;
    volatile int32_t  fertilizer;
    volatile int32_t  chocolate;
    volatile int32_t  bug_spray;
    volatile int32_t  slot_count;
    volatile int32_t  slot_seeds[10];
    volatile int32_t  potted_count;
    pvz_potted_info_t potted[PVZ_TRAINER_MAX_POTS];

    /* Active toggles & parameters (written by game, requested via desired_*) */
    volatile uint32_t active_flags;
    volatile int32_t  active_zombie_scale_pct; /* 50..200, default 100 */

    volatile uint32_t desired_flags;
    volatile int32_t  desired_lock_sun;
    volatile int32_t  desired_lock_coins;
    volatile int32_t  desired_zombie_scale_pct;

    /* Ring buffer of commands from trainer -> game */
    volatile uint32_t cmd_write_seq;
    volatile uint32_t cmd_read_seq;
    pvz_trainer_cmd_t cmds[PVZ_TRAINER_CMD_CAP];
} pvz_trainer_shm_t;

#endif /* _PVZ_TRAINER_IPC_H */
