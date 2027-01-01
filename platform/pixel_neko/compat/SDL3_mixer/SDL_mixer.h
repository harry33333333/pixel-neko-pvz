#ifndef _PVZ_PXE_COMPAT_SDL3_MIXER_H
#define _PVZ_PXE_COMPAT_SDL3_MIXER_H

#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MIX_Mixer MIX_Mixer;
typedef struct MIX_Audio MIX_Audio;
typedef struct MIX_Track MIX_Track;

#define MIX_PROP_MIXER_DEVICE_NUMBER "MIX.mixer.device"

void MIX_DestroyAudio(MIX_Audio* audio);
void MIX_DestroyTrack(MIX_Track* track);
static inline SDL_PropertiesID MIX_GetMixerProperties(MIX_Mixer* mixer) {
    (void)mixer;
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* _PVZ_PXE_COMPAT_SDL3_MIXER_H */
