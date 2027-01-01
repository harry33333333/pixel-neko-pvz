#ifndef _PVZ_PIXEL_NEKO_MO3_UNPACK_H
#define _PVZ_PIXEL_NEKO_MO3_UNPACK_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace PvzNeko {

/* Unpacks a Un4seen MO3 (v0..v5) module (including Ogg Vorbis / shared-header Ogg,
 * MP3, delta PCM, delta-prediction PCM, and raw PCM samples) into a standard
 * Impulse Tracker (.it, 2.14) memory image suitable for libxmp. */
bool UnpackMO3ToIT(const uint8_t* data, size_t size, std::vector<uint8_t>& out_it);

} /* namespace PvzNeko */

#endif /* _PVZ_PIXEL_NEKO_MO3_UNPACK_H */
