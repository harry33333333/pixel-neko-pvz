#include "trainer_ipc_client.h"
#include <pxe/sys.h>
#include <string.h>

pvz_trainer_shm_t* trainer_ipc_connect(void) {
    void* ptr = pxe_shm_attach(PVZ_TRAINER_SHM_KEY);
    return (pvz_trainer_shm_t*)ptr;
}

bool trainer_ipc_game_alive(const pvz_trainer_shm_t* shm) {
    if (!shm || shm->magic != PVZ_TRAINER_SHM_MAGIC) return false;
    uint64_t now = pxe_get_ticks_ms();
    uint64_t hb = shm->game_heartbeat_ms;
    return (hb != 0 && now >= hb && (now - hb) < 2500ULL);
}

void trainer_ipc_send_cmd(pvz_trainer_shm_t* shm, uint32_t cmd,
                          int32_t a0, int32_t a1, int32_t a2, int32_t a3) {
    if (!shm || shm->magic != PVZ_TRAINER_SHM_MAGIC) return;
    uint32_t seq = shm->cmd_write_seq;
    if ((seq - shm->cmd_read_seq) >= PVZ_TRAINER_CMD_CAP) return;
    pvz_trainer_cmd_t* slot = &shm->cmds[seq % PVZ_TRAINER_CMD_CAP];
    slot->seq = seq;
    slot->cmd = cmd;
    slot->arg0 = a0;
    slot->arg1 = a1;
    slot->arg2 = a2;
    slot->arg3 = a3;
    __asm__ volatile("" ::: "memory");
    shm->cmd_write_seq = seq + 1;
}

void trainer_ipc_push_toggles(pvz_trainer_shm_t* shm, uint32_t flags,
                              int32_t lock_sun, int32_t lock_coins,
                              int32_t zombie_scale_pct) {
    if (!shm || shm->magic != PVZ_TRAINER_SHM_MAGIC) return;
    shm->desired_flags = flags;
    shm->desired_lock_sun = lock_sun;
    shm->desired_lock_coins = lock_coins;
    shm->desired_zombie_scale_pct = zombie_scale_pct;
    trainer_ipc_send_cmd(shm, PVZ_CMD_SET_TOGGLES, 0, 0, 0, 0);
}
