#ifndef _PVZ_TRAINER_IPC_CLIENT_H
#define _PVZ_TRAINER_IPC_CLIENT_H

#include "trainer_ipc.h"
#include <stdbool.h>

pvz_trainer_shm_t* trainer_ipc_connect(void);
bool               trainer_ipc_game_alive(const pvz_trainer_shm_t* shm);
void               trainer_ipc_send_cmd(pvz_trainer_shm_t* shm, uint32_t cmd,
                                        int32_t a0, int32_t a1, int32_t a2, int32_t a3);
void               trainer_ipc_push_toggles(pvz_trainer_shm_t* shm, uint32_t flags,
                                            int32_t lock_sun, int32_t lock_coins,
                                            int32_t zombie_scale_pct);

#endif
