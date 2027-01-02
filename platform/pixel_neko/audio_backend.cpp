/*
 * Pixel Neko OS Native Audio Backend for PvZ-Portable
 *
 * Replaces SDLSoundManager.cpp, SDLSoundInstance.cpp, SDLMusicInterface.cpp,
 * and OpenMptMusic.cpp with zero external SDL3_mixer/libopenmpt dependencies:
 *   - .mo3 dynamic BGM -> PvzNeko::UnpackMO3ToIT() -> libxmp (IT/XM/S3M/MOD)
 *   - .ogg SFX & Credits BGM -> stb_vorbis
 *   - .au  SFX -> native Sun .au (u-law / A-law / 8-bit / 16-bit BE PCM)
 *   - .wav SFX -> native RIFF/WAVE PCM
 *   - .mp3 SFX & BGM -> minimp3
 *   - 32-voice user-space SFX mixer -> SDL_AudioStream -> kernel multi-channel mixer
 */

#include "sound/SDLSoundManager.h"
#include "sound/SDLSoundInstance.h"
#include "sound/SDLMusicInterface.h"
#include "sound/OpenMptMusic.h"
#include "paklib/PakInterface.h"
#include "misc/Log.h"
#include "mo3_unpack.h"

#include <xmp.h>

#define STB_VORBIS_HEADER_ONLY
#include "../../third_party/stb_vorbis/stb_vorbis.c"

#ifndef MINIMP3_NO_SIMD
#define MINIMP3_NO_SIMD
#endif
#define MINIMP3_IMPLEMENTATION
#include "../../../../drivers/audio/minimp3.h"
#undef memcpy
#undef memset
#undef memmove

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

static constexpr int PVZ_AUDIO_RATE = 44100;
#ifdef PVZP_LOW_MEMORY
static constexpr size_t PVZ_AUDIO_CACHE_BUDGET = 12 * 1024 * 1024;
#endif

/* =========================================================================
 * Internal Decoded PCM Buffer (44100 Hz, 16-bit signed stereo interleaved)
 * ========================================================================= */
struct MIX_Audio {
    std::vector<int16_t> pcm; /* interleaved L, R at 44100 Hz */
    int duration_ms = 0;
};

struct MIX_Track {
    MIX_Audio* audio = nullptr;
    double     pos_frame = 0.0;
    double     step = 1.0;       /* pitch ratio */
    float      gain_l = 1.0f;
    float      gain_r = 1.0f;
    bool       playing = false;
    bool       paused = false;
    bool       looping = false;
};

struct MIX_Mixer {
    std::mutex        mix_mutex;
    SDL_AudioDeviceID dev_id = 0;
    SDL_AudioStream*  sfx_stream = nullptr;
    std::vector<MIX_Track*> sfx_tracks;
    std::vector<MIX_Track*> music_tracks;
    SDL_AudioStream*  music_pcm_stream = nullptr;
    float             master_sfx_gain = 1.0f;
    float             master_music_gain = 1.0f;
    std::vector<int16_t> mix_buf;
};

extern "C" {
void MIX_DestroyAudio(MIX_Audio* audio) { delete audio; }
void MIX_DestroyTrack(MIX_Track* track) { delete track; }
}

namespace {

static uint16_t ReadBE16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}
static uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
static uint16_t ReadLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}
static uint32_t ReadLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

static int16_t MuLawDecode(uint8_t u) {
    u = static_cast<uint8_t>(~u);
    int sign = u & 0x80;
    int exponent = (u >> 4) & 0x07;
    int mantissa = u & 0x0F;
    int sample = ((mantissa << 3) + 0x84) << exponent;
    sample -= 0x84;
    return static_cast<int16_t>(sign ? -sample : sample);
}

static int16_t ALawDecode(uint8_t a) {
    a ^= 0x55;
    int sign = a & 0x80;
    int exponent = (a >> 4) & 0x07;
    int mantissa = a & 0x0F;
    int sample = (exponent == 0) ? ((mantissa << 4) + 8) : (((mantissa << 4) + 0x108) << (exponent - 1));
    return static_cast<int16_t>(sign ? sample : -sample);
}

static void ResampleToStereo44100(const int16_t* src, size_t src_frames, int src_ch, int src_rate,
                                  std::vector<int16_t>& dst) {
    if (!src || src_frames == 0 || src_ch <= 0 || src_rate <= 0) {
        dst.clear();
        return;
    }
    if (src_rate == PVZ_AUDIO_RATE && src_ch == 2) {
        dst.assign(src, src + src_frames * 2);
        return;
    }
    size_t dst_frames = static_cast<size_t>((static_cast<uint64_t>(src_frames) * PVZ_AUDIO_RATE) / static_cast<uint64_t>(src_rate));
    if (dst_frames == 0) dst_frames = 1;
    dst.resize(dst_frames * 2);
    double step = static_cast<double>(src_rate) / static_cast<double>(PVZ_AUDIO_RATE);
    for (size_t i = 0; i < dst_frames; ++i) {
        double pos = i * step;
        size_t idx = static_cast<size_t>(pos);
        if (idx >= src_frames) idx = src_frames - 1;
        size_t idx1 = (idx + 1 < src_frames) ? (idx + 1) : idx;
        double frac = pos - static_cast<double>(idx);
        int16_t l0 = src[idx * static_cast<size_t>(src_ch)];
        int16_t l1 = src[idx1 * static_cast<size_t>(src_ch)];
        int16_t r0 = (src_ch >= 2) ? src[idx * static_cast<size_t>(src_ch) + 1] : l0;
        int16_t r1 = (src_ch >= 2) ? src[idx1 * static_cast<size_t>(src_ch) + 1] : l1;
        dst[i * 2 + 0] = static_cast<int16_t>(l0 + (l1 - l0) * frac);
        dst[i * 2 + 1] = static_cast<int16_t>(r0 + (r1 - r0) * frac);
    }
}

static bool DecodeWav(const uint8_t* data, size_t size, std::vector<int16_t>& out_pcm) {
    if (size < 44 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
        return false;
    uint16_t fmt = 0, ch = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t* pcm_ptr = nullptr;
    uint32_t pcm_size = 0;

    size_t pos = 12;
    while (pos + 8 <= size) {
        uint32_t csize = ReadLE32(data + pos + 4);
        const uint8_t* body = data + pos + 8;
        if (pos + 8 + csize > size) csize = static_cast<uint32_t>(size - (pos + 8));
        if (std::memcmp(data + pos, "fmt ", 4) == 0 && csize >= 16) {
            fmt = ReadLE16(body + 0);
            ch = ReadLE16(body + 2);
            rate = ReadLE32(body + 4);
            bits = ReadLE16(body + 14);
        } else if (std::memcmp(data + pos, "data", 4) == 0) {
            pcm_ptr = body;
            pcm_size = csize;
        }
        pos += 8 + csize + (csize & 1u);
    }
    if (!pcm_ptr || pcm_size == 0 || fmt != 1 || ch == 0 || ch > 2 || rate == 0)
        return false;

    std::vector<int16_t> tmp;
    if (bits == 16) {
        size_t samples = pcm_size / 2;
        tmp.resize(samples);
        for (size_t i = 0; i < samples; ++i) tmp[i] = static_cast<int16_t>(ReadLE16(pcm_ptr + i * 2));
    } else if (bits == 8) {
        tmp.resize(pcm_size);
        for (size_t i = 0; i < pcm_size; ++i) tmp[i] = static_cast<int16_t>((static_cast<int>(pcm_ptr[i]) - 128) << 8);
    } else {
        return false;
    }
    ResampleToStereo44100(tmp.data(), tmp.size() / ch, ch, static_cast<int>(rate), out_pcm);
    return !out_pcm.empty();
}

static bool DecodeAu(const uint8_t* data, size_t size, std::vector<int16_t>& out_pcm) {
    if (size < 24 || ReadBE32(data) != 0x2E736E64u) /* ".snd" */
        return false;
    uint32_t data_off = ReadBE32(data + 4);
    uint32_t data_sz  = ReadBE32(data + 8);
    uint32_t encoding = ReadBE32(data + 12);
    uint32_t rate     = ReadBE32(data + 16);
    uint32_t ch       = ReadBE32(data + 20);
    if (data_off >= size || ch == 0 || ch > 2 || rate == 0) return false;
    size_t avail = size - data_off;
    if (data_sz != 0xFFFFFFFFu && data_sz < avail) avail = data_sz;
    const uint8_t* ptr = data + data_off;

    std::vector<int16_t> tmp;
    if (encoding == 1) { /* 8-bit u-law */
        tmp.resize(avail);
        for (size_t i = 0; i < avail; ++i) tmp[i] = MuLawDecode(ptr[i]);
    } else if (encoding == 2) { /* 8-bit signed linear */
        tmp.resize(avail);
        for (size_t i = 0; i < avail; ++i) tmp[i] = static_cast<int16_t>(static_cast<int8_t>(ptr[i]) << 8);
    } else if (encoding == 3) { /* 16-bit BE signed linear */
        size_t n = avail / 2;
        tmp.resize(n);
        for (size_t i = 0; i < n; ++i) tmp[i] = static_cast<int16_t>(ReadBE16(ptr + i * 2));
    } else if (encoding == 27) { /* 8-bit A-law */
        tmp.resize(avail);
        for (size_t i = 0; i < avail; ++i) tmp[i] = ALawDecode(ptr[i]);
    } else {
        return false;
    }
    ResampleToStereo44100(tmp.data(), tmp.size() / ch, static_cast<int>(ch), static_cast<int>(rate), out_pcm);
    return !out_pcm.empty();
}

static bool DecodeOgg(const uint8_t* data, size_t size, std::vector<int16_t>& out_pcm) {
    int ch = 0, rate = 0;
    short* decoded = nullptr;
    int frames = stb_vorbis_decode_memory(data, static_cast<int>(size), &ch, &rate, &decoded);
    if (frames <= 0 || !decoded) return false;
    ResampleToStereo44100(decoded, static_cast<size_t>(frames), ch, rate, out_pcm);
    std::free(decoded);
    return !out_pcm.empty();
}

static bool DecodeMp3(const uint8_t* data, size_t size, std::vector<int16_t>& out_pcm) {
    mp3dec_t dec;
    mp3dec_init(&dec);
    mp3dec_frame_info_t info{};
    int16_t frame_buf[MINIMP3_MAX_SAMPLES_PER_FRAME];
    std::vector<int16_t> raw;
    int ch = 1, rate = PVZ_AUDIO_RATE;
    const uint8_t* ptr = data;
    int left = static_cast<int>(size);
    while (left > 0) {
        int samples = mp3dec_decode_frame(&dec, ptr, left, frame_buf, &info);
        if (info.frame_bytes <= 0) break;
        ptr += info.frame_bytes;
        left -= info.frame_bytes;
        if (samples > 0) {
            ch = info.channels > 0 ? info.channels : 1;
            rate = info.hz > 0 ? info.hz : PVZ_AUDIO_RATE;
            raw.insert(raw.end(), frame_buf, frame_buf + static_cast<size_t>(samples) * static_cast<size_t>(ch));
        }
    }
    if (raw.empty()) return false;
    ResampleToStereo44100(raw.data(), raw.size() / static_cast<size_t>(ch), ch, rate, out_pcm);
    return !out_pcm.empty();
}

static MIX_Audio* DecodeAnyAudio(const uint8_t* data, size_t size) {
    if (!data || size < 4) return nullptr;
    std::vector<int16_t> pcm;
    bool ok = false;
    if (size >= 4 && std::memcmp(data, "OggS", 4) == 0) ok = DecodeOgg(data, size, pcm);
    else if (size >= 4 && std::memcmp(data, "RIFF", 4) == 0) ok = DecodeWav(data, size, pcm);
    else if (size >= 4 && std::memcmp(data, ".snd", 4) == 0) ok = DecodeAu(data, size, pcm);
    else ok = DecodeMp3(data, size, pcm);

    if (!ok) {
        if (!ok) ok = DecodeOgg(data, size, pcm);
        if (!ok) ok = DecodeWav(data, size, pcm);
        if (!ok) ok = DecodeAu(data, size, pcm);
        if (!ok) ok = DecodeMp3(data, size, pcm);
    }
    if (!ok || pcm.empty()) return nullptr;
    auto* a = new MIX_Audio();
    a->duration_ms = static_cast<int>((static_cast<uint64_t>(pcm.size() / 2) * 1000ULL) / PVZ_AUDIO_RATE);
    a->pcm = std::move(pcm);
    return a;
}

static void MixTracksIntoBuffer(const std::vector<MIX_Track*>& tracks, float master_gain,
                                int16_t* dst, int frames) {
    std::vector<int32_t> acc(static_cast<size_t>(frames) * 2, 0);
    for (MIX_Track* tr : tracks) {
        if (!tr || !tr->playing || tr->paused || !tr->audio || tr->audio->pcm.empty())
            continue;
        const auto& pcm = tr->audio->pcm;
        const size_t total_frames = pcm.size() / 2;
        if (total_frames == 0) continue;
        float gl = tr->gain_l * master_gain;
        float gr = tr->gain_r * master_gain;
        double pos = tr->pos_frame;
        double step = tr->step;
        if (step <= 0.05) step = 0.05;
        if (step > 4.0) step = 4.0;

        for (int i = 0; i < frames; ++i) {
            if (pos >= static_cast<double>(total_frames)) {
                if (tr->looping) {
                    pos = std::fmod(pos, static_cast<double>(total_frames));
                } else {
                    tr->playing = false;
                    break;
                }
            }
            size_t idx = static_cast<size_t>(pos);
            if (idx >= total_frames) idx = total_frames - 1;
            int32_t sl = pcm[idx * 2 + 0];
            int32_t sr = pcm[idx * 2 + 1];
            acc[static_cast<size_t>(i) * 2 + 0] += static_cast<int32_t>(sl * gl);
            acc[static_cast<size_t>(i) * 2 + 1] += static_cast<int32_t>(sr * gr);
            pos += step;
        }
        tr->pos_frame = pos;
    }
    for (size_t i = 0; i < static_cast<size_t>(frames) * 2; ++i) {
        int32_t v = acc[i];
        if (v > 32767) v = 32767;
        else if (v < -32768) v = -32768;
        dst[i] = static_cast<int16_t>(v);
    }
}

static void SDLCALL SfxMixCallback(void* userdata, SDL_AudioStream* stream, int additional, int) {
    auto* m = static_cast<MIX_Mixer*>(userdata);
    if (!m || additional <= 0) return;
    int frames = additional / 4;
    if (frames <= 0) return;
    if (frames > 2048) frames = 2048;
    std::vector<int16_t> local_buf(static_cast<size_t>(frames) * 2);
    {
        std::scoped_lock lk(m->mix_mutex);
        MixTracksIntoBuffer(m->sfx_tracks, m->master_sfx_gain, local_buf.data(), frames);
    }
    SDL_PutAudioStreamData(stream, local_buf.data(), frames * 4);
}

static void SDLCALL MusicPcmCallback(void* userdata, SDL_AudioStream* stream, int additional, int) {
    auto* m = static_cast<MIX_Mixer*>(userdata);
    if (!m || additional <= 0) return;
    int frames = additional / 4;
    if (frames <= 0) return;
    if (frames > 2048) frames = 2048;
    std::vector<int16_t> buf(static_cast<size_t>(frames) * 2);
    {
        std::scoped_lock lk(m->mix_mutex);
        MixTracksIntoBuffer(m->music_tracks, m->master_music_gain, buf.data(), frames);
    }
    SDL_PutAudioStreamData(stream, buf.data(), frames * 4);
}

} /* namespace */

/* =========================================================================
 * OpenMptMusic (implemented via libxmp + MO3->IT unpacker)
 * ========================================================================= */
namespace Sexy {

struct XmpModuleWrapper {
    std::mutex xmp_mutex;
    xmp_context ctx = nullptr;
    bool loaded = false;
    bool playing = false;
    bool looping = true;
    float gain = 1.0f;
    int ch_vol[64];

    XmpModuleWrapper() {
        for (int i = 0; i < 64; ++i) ch_vol[i] = 100;
    }
    ~XmpModuleWrapper() {
        std::scoped_lock lk(xmp_mutex);
        if (ctx) {
            if (playing) xmp_end_player(ctx);
            if (loaded) xmp_release_module(ctx);
            xmp_free_context(ctx);
        }
    }
};

OpenMptMusic::~OpenMptMusic() {
    if (mStream) {
        SDL_DestroyAudioStream(mStream);
        mStream = nullptr;
    }
    delete reinterpret_cast<XmpModuleWrapper*>(mModuleExt);
    mModuleExt = nullptr;
    mModule = nullptr;
}

bool OpenMptMusic::Load(const void* theData, size_t theSize, int theSampleRate) {
    if (!theData || theSize == 0) return false;
    const auto* bytes = static_cast<const uint8_t*>(theData);

    std::vector<uint8_t> unpacked;
    const uint8_t* mod_ptr = bytes;
    size_t mod_size = theSize;
    if (theSize >= 4 && std::memcmp(bytes, "MO3", 3) == 0) {
        if (!PvzNeko::UnpackMO3ToIT(bytes, theSize, unpacked) || unpacked.empty()) {
            LogInfoLn("MO3 unpack failed ({} bytes)", theSize);
            return false;
        }
        mod_ptr = unpacked.data();
        mod_size = unpacked.size();
    }

    auto* wrap = new XmpModuleWrapper();
    wrap->ctx = xmp_create_context();
    if (!wrap->ctx) {
        delete wrap;
        return false;
    }
    if (xmp_load_module_from_memory(wrap->ctx, mod_ptr, static_cast<long>(mod_size)) != 0) {
        delete wrap;
        LogInfoLn("libxmp failed to load unpacked module ({} bytes)", mod_size);
        return false;
    }
    wrap->loaded = true;
    mSampleRate = theSampleRate > 0 ? theSampleRate : PVZ_AUDIO_RATE;
    if (xmp_start_player(wrap->ctx, mSampleRate, 0) != 0) {
        delete wrap;
        return false;
    }
    wrap->playing = true;
    xmp_set_player(wrap->ctx, XMP_PLAYER_INTERP, XMP_INTERP_LINEAR);
    xmp_set_player(wrap->ctx, XMP_PLAYER_VOLUME, 100);
    xmp_set_player(wrap->ctx, XMP_PLAYER_MIX, 70);

    mModuleExt = reinterpret_cast<openmpt_module_ext*>(wrap);
    mModule = reinterpret_cast<openmpt_module*>(wrap);

    SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, mSampleRate };
    mStream = SDL_CreateAudioStream(&spec, &spec);
    if (!mStream) return false;
    return SDL_SetAudioStreamGetCallback(mStream, &OpenMptMusic::RenderCallback, this);
}

void OpenMptMusic::Rewind(int thePackedOrder) {
    auto* wrap = reinterpret_cast<XmpModuleWrapper*>(mModuleExt);
    if (!wrap || !wrap->ctx) return;
    if (mStream) SDL_ClearAudioStream(mStream);
    {
        /* Fully restart libxmp player so no active voices, envelopes, tempo,
         * speed, or panning from the previous song bleed into the new song. */
        std::scoped_lock lk(wrap->xmp_mutex);
        if (wrap->playing) {
            xmp_end_player(wrap->ctx);
            wrap->playing = false;
        }
        if (xmp_start_player(wrap->ctx, mSampleRate > 0 ? mSampleRate : PVZ_AUDIO_RATE, 0) == 0) {
            wrap->playing = true;
            xmp_set_player(wrap->ctx, XMP_PLAYER_INTERP, XMP_INTERP_LINEAR);
            xmp_set_player(wrap->ctx, XMP_PLAYER_VOLUME, 100);
            xmp_set_player(wrap->ctx, XMP_PLAYER_MIX, 70);
            for (int i = 0; i < 64; ++i) xmp_channel_vol(wrap->ctx, i, wrap->ch_vol[i]);
        }
    }
    if (thePackedOrder > 0) JumpToOrder(thePackedOrder);
}

void OpenMptMusic::SetLooping(bool theLooping) {
    auto* wrap = reinterpret_cast<XmpModuleWrapper*>(mModuleExt);
    if (!wrap) return;
    std::scoped_lock lk(wrap->xmp_mutex);
    wrap->looping = theLooping;
}

void OpenMptMusic::JumpToOrder(int thePackedOrder) {
    auto* wrap = reinterpret_cast<XmpModuleWrapper*>(mModuleExt);
    if (!wrap || !wrap->ctx) return;
    std::scoped_lock lk(wrap->xmp_mutex);
    uint32_t v = static_cast<uint32_t>(thePackedOrder);
    int order = static_cast<int>(v & 0xFFFFu);
    int row   = static_cast<int>((v >> 16) & 0xFFFFu);
    xmp_set_position(wrap->ctx, order);
    if (row > 0) xmp_set_row(wrap->ctx, row);
}

int OpenMptMusic::GetOrder() const {
    auto* wrap = reinterpret_cast<XmpModuleWrapper*>(mModuleExt);
    if (!wrap || !wrap->ctx) return 0;
    std::scoped_lock lk(wrap->xmp_mutex);
    struct xmp_frame_info fi{};
    xmp_get_frame_info(wrap->ctx, &fi);
    uint32_t order = static_cast<uint32_t>(fi.pos >= 0 ? fi.pos : 0);
    uint32_t row   = static_cast<uint32_t>(fi.row >= 0 ? fi.row : 0);
    return static_cast<int>((row << 16) | (order & 0xFFFFu));
}

void OpenMptMusic::SetChannelVolume(int theChannel, double theVolume) {
    auto* wrap = reinterpret_cast<XmpModuleWrapper*>(mModuleExt);
    if (!wrap || !wrap->ctx || theChannel < 0 || theChannel >= 64) return;
    std::scoped_lock lk(wrap->xmp_mutex);
    int v = static_cast<int>(std::clamp(theVolume, 0.0, 1.0) * 100.0 + 0.5);
    wrap->ch_vol[theChannel] = v;
    xmp_channel_vol(wrap->ctx, theChannel, v);
}

void OpenMptMusic::RenderCallback(void* theUserData, SDL_AudioStream*, int theAdditionalAmount, int) {
    static_cast<OpenMptMusic*>(theUserData)->Render(theAdditionalAmount);
}

void OpenMptMusic::Render(int theByteCount) {
    auto* wrap = reinterpret_cast<XmpModuleWrapper*>(mModuleExt);
    if (!wrap || !wrap->ctx || !mStream) return;
    int16_t pcm[1024 * 2];
    while (theByteCount > 0) {
        int bytes = std::min(theByteCount, static_cast<int>(sizeof(pcm)));
        bytes &= ~3;
        if (bytes <= 0) break;
        int rc = 0;
        {
            std::scoped_lock lk(wrap->xmp_mutex);
            rc = xmp_play_buffer(wrap->ctx, pcm, bytes, wrap->looping ? 0 : 1);
        }
        if (rc != 0) {
            std::memset(pcm, 0, static_cast<size_t>(bytes));
            SDL_PutAudioStreamData(mStream, pcm, bytes);
            break;
        }
        if (!SDL_PutAudioStreamData(mStream, pcm, bytes)) break;
        theByteCount -= bytes;
    }
}

/* =========================================================================
 * SDLSoundInstance
 * ========================================================================= */
SDLSoundInstance::SDLSoundInstance(SDLSoundManager* theSoundManager, intptr_t theSfxID)
    : mSoundManagerP(theSoundManager),
      mSfxID(theSfxID),
      mTrack(nullptr),
      mDurationMs(0),
      mAutoRelease(false),
      mHasPlayed(false),
      mReleased(false),
      mBasePan(0),
      mBaseVolume(1.0),
      mPan(0),
      mVolume(1.0),
      mPitch(1.0f),
      mDemoEndUpdateCount(0),
      mDemoLooping(false) {
    mTrack = new MIX_Track();
    if (mSoundManagerP && mSoundManagerP->mMixer) {
        mSoundManagerP->AttachAudio(mSfxID, mTrack, mDurationMs);
        std::scoped_lock lk(mSoundManagerP->mMixer->mix_mutex);
        mSoundManagerP->mMixer->sfx_tracks.push_back(mTrack);
    }
    RehupVolume();
}

SDLSoundInstance::~SDLSoundInstance() {
    if (mSoundManagerP && mSoundManagerP->mMixer && mTrack) {
        std::scoped_lock lk(mSoundManagerP->mMixer->mix_mutex);
        auto& v = mSoundManagerP->mMixer->sfx_tracks;
        v.erase(std::remove(v.begin(), v.end(), mTrack), v.end());
    }
    delete mTrack;
    mTrack = nullptr;
}

void SDLSoundInstance::Release() {
    Stop();
    mReleased = true;
}

void SDLSoundInstance::RehupVolume() {
    if (!mTrack) return;
    double vol = std::clamp(mBaseVolume * mVolume, 0.0, 1.0);
    int total_pan = std::clamp(mBasePan + mPan, -100, 100);
    double pan_l = (total_pan > 0) ? (1.0 - total_pan / 100.0) : 1.0;
    double pan_r = (total_pan < 0) ? (1.0 + total_pan / 100.0) : 1.0;
    mTrack->gain_l = static_cast<float>(vol * pan_l);
    mTrack->gain_r = static_cast<float>(vol * pan_r);
}

void SDLSoundInstance::RehupPan() { RehupVolume(); }
void SDLSoundInstance::SetBaseVolume(double v) { mBaseVolume = v; RehupVolume(); }
void SDLSoundInstance::SetBasePan(int p) { mBasePan = p; RehupVolume(); }
void SDLSoundInstance::SetVolume(double v) { mVolume = v; RehupVolume(); }
void SDLSoundInstance::SetPan(int p) { mPan = p; RehupVolume(); }
void SDLSoundInstance::AdjustPitch(double theNumSteps) {
    mPitch = static_cast<float>(std::pow(2.0, theNumSteps / 12.0));
    if (mTrack) mTrack->step = mPitch;
}

bool SDLSoundInstance::Play(bool looping, bool autoRelease) {
    if (mReleased || !mTrack || !mTrack->audio) return false;
    mAutoRelease = autoRelease;
    mHasPlayed = true;
    if (mSoundManagerP && mSoundManagerP->mMixer) {
        std::scoped_lock lk(mSoundManagerP->mMixer->mix_mutex);
        mTrack->pos_frame = 0.0;
        mTrack->step = mPitch;
        mTrack->looping = looping;
        mTrack->paused = false;
        mTrack->playing = true;
    } else {
        mTrack->pos_frame = 0.0;
        mTrack->step = mPitch;
        mTrack->looping = looping;
        mTrack->paused = false;
        mTrack->playing = true;
    }
    RehupVolume();
    return true;
}

void SDLSoundInstance::Stop() {
    if (mTrack) {
        if (mSoundManagerP && mSoundManagerP->mMixer) {
            std::scoped_lock lk(mSoundManagerP->mMixer->mix_mutex);
            mTrack->playing = false;
            mTrack->pos_frame = 0.0;
        } else {
            mTrack->playing = false;
            mTrack->pos_frame = 0.0;
        }
    }
}

bool SDLSoundInstance::IsPlaying() {
    return mTrack && mTrack->playing && !mTrack->paused;
}

bool SDLSoundInstance::IsReleased() {
    if (!mReleased && mAutoRelease && mHasPlayed && !IsPlaying()) {
        mReleased = true;
    }
    return mReleased;
}

double SDLSoundInstance::GetVolume() { return mVolume; }

/* =========================================================================
 * SDLSoundManager
 * ========================================================================= */
SDLSoundManager::SDLSoundManager() {
    mMixer = nullptr;
    mInitializedMixer = false;
    mLastReleaseTick = 0;
    mMasterVolume = 1.0;

    for (int i = 0; i < MAX_SOURCE_SOUNDS; ++i) {
        mSourceSounds[i] = nullptr;
        mSourceDurationMs[i] = 0;
        mBaseVolumes[i] = 1.0;
        mBasePans[i] = 0;
    }

    SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, PVZ_AUDIO_RATE };
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
    if (dev == 0) {
        LogInfoLn("SDL_OpenAudioDevice failed: {}", SDL_GetError());
        return;
    }

    mMixer = new MIX_Mixer();
    mMixer->dev_id = dev;
    mMixer->sfx_stream = SDL_CreateAudioStream(&spec, &spec);
    if (mMixer->sfx_stream) {
        SDL_SetAudioStreamGetCallback(mMixer->sfx_stream, SfxMixCallback, mMixer);
        SDL_BindAudioStream(dev, mMixer->sfx_stream);
    }
    mMixer->music_pcm_stream = SDL_CreateAudioStream(&spec, &spec);
    if (mMixer->music_pcm_stream) {
        SDL_SetAudioStreamGetCallback(mMixer->music_pcm_stream, MusicPcmCallback, mMixer);
        SDL_BindAudioStream(dev, mMixer->music_pcm_stream);
    }
    SDL_ResumeAudioDevice(dev);
    mInitializedMixer = true;
}

SDLSoundManager::~SDLSoundManager() {
    ReleaseChannels();
    ReleaseSounds();
    if (mMixer) {
        if (mMixer->sfx_stream) SDL_DestroyAudioStream(mMixer->sfx_stream);
        if (mMixer->music_pcm_stream) SDL_DestroyAudioStream(mMixer->music_pcm_stream);
        if (mMixer->dev_id) SDL_CloseAudioDevice(mMixer->dev_id);
        delete mMixer;
        mMixer = nullptr;
    }
    mInitializedMixer = false;
}

bool SDLSoundManager::Initialized() { return mMixer != nullptr; }

bool SDLSoundManager::DecodeSound(intptr_t theSfxID, const std::string& theFilename) {
    static constexpr const char* kExts[] = { ".ogg", ".wav", ".au", ".mp3" };
    for (const char* ext : kExts) {
        std::string full = theFilename + ext;
        auto fp = OpenPakFile(full.c_str(), "rb");
        if (!fp) continue;
        p_fseek(fp.get(), 0, SEEK_END);
        size_t sz = static_cast<size_t>(p_ftell(fp.get()));
        p_fseek(fp.get(), 0, SEEK_SET);
        if (sz == 0) continue;
        std::vector<uint8_t> raw(sz);
        if (p_fread(raw.data(), 1, static_cast<int>(sz), fp.get()) != sz) continue;
        MIX_Audio* a = DecodeAnyAudio(raw.data(), raw.size());
        if (!a) continue;
        mSourceSounds[theSfxID] = a;
        mSourceDurationMs[theSfxID] = a->duration_ms;
#ifdef PVZP_LOW_MEMORY
        size_t decoded_bytes = a->pcm.size() * sizeof(int16_t);
        mSourceDecodedBytes[theSfxID] = decoded_bytes;
        mTotalDecodedBytes += decoded_bytes;
        mSourceLastUsed[theSfxID] = ++mAudioUseCounter;
        EvictAudioCache(theSfxID);
#endif
        return true;
    }
    return false;
}

bool SDLSoundManager::AttachAudio(intptr_t theSfxID, MIX_Track* theTrack, int& theDurationMs) {
    if (theSfxID < 0 || theSfxID >= MAX_SOURCE_SOUNDS || !theTrack) return false;
#ifdef PVZP_LOW_MEMORY
    std::scoped_lock lk(mAudioSourceMutex);
    if (mSourceSounds[theSfxID] == nullptr) {
        if (mSourceFileNames[theSfxID].empty() || !DecodeSound(theSfxID, mSourceFileNames[theSfxID]))
            return false;
    }
    mSourceLastUsed[theSfxID] = ++mAudioUseCounter;
#endif
    MIX_Audio* a = mSourceSounds[theSfxID].load();
    if (!a) return false;
    theTrack->audio = a;
    theDurationMs = mSourceDurationMs[theSfxID].load();
    return true;
}

#ifdef PVZP_LOW_MEMORY
void SDLSoundManager::ReleaseDecodedAudio(intptr_t theSfxID) {
    MIX_Audio* old = mSourceSounds[theSfxID].exchange(nullptr);
    if (old && mMixer) {
        std::scoped_lock lk(mMixer->mix_mutex);
        for (MIX_Track* tr : mMixer->sfx_tracks) {
            if (tr && tr->audio == old) { tr->playing = false; tr->audio = nullptr; }
        }
    }
    delete old;
    mTotalDecodedBytes -= mSourceDecodedBytes[theSfxID];
    mSourceDecodedBytes[theSfxID] = 0;
    mSourceLastUsed[theSfxID] = 0;
    mSourceDurationMs[theSfxID] = 0;
}

void SDLSoundManager::EvictAudioCache(intptr_t theKeepSfxID) {
    while (mTotalDecodedBytes > PVZ_AUDIO_CACHE_BUDGET) {
        intptr_t oldest = -1;
        uint64_t oldest_tick = UINT64_MAX;
        for (intptr_t i = 0; i < MAX_SOURCE_SOUNDS; ++i) {
            if (i != theKeepSfxID && mSourceLastUsed[i] > 0 && mSourceLastUsed[i] < oldest_tick) {
                oldest_tick = mSourceLastUsed[i];
                oldest = i;
            }
        }
        if (oldest < 0) break;
        ReleaseDecodedAudio(oldest);
    }
}

bool SDLSoundManager::LoadSoundImpl(intptr_t theSfxID, const std::string& theFilename) {
    ReleaseDecodedAudio(theSfxID);
    mSourceFileNames[theSfxID] = theFilename;
    if (!Initialized()) return true;
    static constexpr const char* kExts[] = { ".ogg", ".wav", ".au", ".mp3" };
    for (const char* ext : kExts) {
        if (auto fp = OpenPakFile((theFilename + ext).c_str(), "rb")) return true;
    }
    mSourceFileNames[theSfxID].clear();
    return false;
}
#endif

bool SDLSoundManager::LoadSound(intptr_t theSfxID, const std::string& theFilename) {
    if (theSfxID < 0 || theSfxID >= MAX_SOURCE_SOUNDS) return false;
#ifdef PVZP_LOW_MEMORY
    std::scoped_lock lk(mAudioSourceMutex);
    return LoadSoundImpl(theSfxID, theFilename);
#else
    ReleaseSound(theSfxID);
    mSourceFileNames[theSfxID] = theFilename;
    if (!Initialized()) return true;
    return DecodeSound(theSfxID, theFilename);
#endif
}

intptr_t SDLSoundManager::LoadSound(const std::string& theFilename) {
    intptr_t id = GetFreeSoundId();
    if (id < 0) return -1;
    return LoadSound(id, theFilename) ? id : -1;
}

void SDLSoundManager::ReleaseSound(intptr_t theSfxID) {
    if (theSfxID < 0 || theSfxID >= MAX_SOURCE_SOUNDS) return;
#ifdef PVZP_LOW_MEMORY
    std::scoped_lock lk(mAudioSourceMutex);
    ReleaseDecodedAudio(theSfxID);
#else
    MIX_Audio* old = mSourceSounds[theSfxID].exchange(nullptr);
    delete old;
    mSourceDurationMs[theSfxID] = 0;
#endif
    mSourceFileNames[theSfxID].clear();
}

void SDLSoundManager::SetVolume(double theVolume) { SetMasterVolume(theVolume); }

bool SDLSoundManager::SetBaseVolume(intptr_t theSfxID, double theBaseVolume) {
    if (theSfxID < 0 || theSfxID >= MAX_SOURCE_SOUNDS) return false;
    mBaseVolumes[theSfxID] = theBaseVolume;
    return true;
}

bool SDLSoundManager::SetBasePan(intptr_t theSfxID, int theBasePan) {
    if (theSfxID < 0 || theSfxID >= MAX_SOURCE_SOUNDS) return false;
    mBasePans[theSfxID] = theBasePan;
    return true;
}

int SDLSoundManager::FindFreeChannel() {
    uint64_t now = SDL_GetTicks();
    if (now - mLastReleaseTick > 1000) {
        ReleaseFreeChannels();
        mLastReleaseTick = now;
    }
    for (int i = 0; i < MAX_CHANNELS; ++i) {
        if (!mPlayingSounds[i] || mPlayingSounds[i]->IsReleased()) {
            mPlayingSounds[i].reset();
            return i;
        }
    }
    return -1;
}

void SDLSoundManager::ReleaseFreeChannels() {
    for (int i = 0; i < MAX_CHANNELS; ++i) {
        if (mPlayingSounds[i] && mPlayingSounds[i]->IsReleased()) {
            mPlayingSounds[i].reset();
        }
    }
}

SoundInstance* SDLSoundManager::GetSoundInstance(intptr_t theSfxID) {
    if (!Initialized() || theSfxID < 0 || theSfxID >= MAX_SOURCE_SOUNDS) return nullptr;
    int ch = FindFreeChannel();
    if (ch < 0) return nullptr;
    auto inst = std::make_unique<SDLSoundInstance>(this, theSfxID);
    inst->SetBaseVolume(mBaseVolumes[theSfxID]);
    inst->SetBasePan(mBasePans[theSfxID]);
    SoundInstance* raw = inst.get();
    mPlayingSounds[ch] = std::move(inst);
    return raw;
}

void SDLSoundManager::ReleaseSounds() {
    for (int i = 0; i < MAX_SOURCE_SOUNDS; ++i) ReleaseSound(i);
}

void SDLSoundManager::ReleaseChannels() {
    for (int i = 0; i < MAX_CHANNELS; ++i) mPlayingSounds[i].reset();
}

double SDLSoundManager::GetMasterVolume() { return mMasterVolume; }

void SDLSoundManager::SetMasterVolume(double theVolume) {
    mMasterVolume = std::clamp(theVolume, 0.0, 1.0);
    if (mMixer) mMixer->master_sfx_gain = static_cast<float>(mMasterVolume);
}

void SDLSoundManager::Flush() { ReleaseFreeChannels(); }

void SDLSoundManager::StopAllSounds() {
    for (int i = 0; i < MAX_CHANNELS; ++i) {
        if (mPlayingSounds[i]) mPlayingSounds[i]->Stop();
    }
}

intptr_t SDLSoundManager::GetFreeSoundId() {
    for (int i = 0; i < MAX_SOURCE_SOUNDS; ++i) {
        if (mSourceFileNames[i].empty() && mSourceSounds[i].load() == nullptr) return i;
    }
    return -1;
}

int SDLSoundManager::GetNumSounds() {
    int count = 0;
    for (int i = 0; i < MAX_SOURCE_SOUNDS; ++i) {
        if (!mSourceFileNames[i].empty() || mSourceSounds[i].load() != nullptr) ++count;
    }
    return count;
}

/* =========================================================================
 * SDLMusicInterface
 * ========================================================================= */
SDLMusicInfo::SDLMusicInfo()
    : mVolume(0.0), mVolumeAdd(0.0), mVolumeCap(1.0), mStopOnFade(false) {}

SDLMusicInterface::SDLMusicInterface(SDLSoundManager* theSoundManager)
    : mMixer(theSoundManager ? theSoundManager->GetMixer() : nullptr),
      mGlobalVolume(1.0f) {}

SDLMusicInterface::~SDLMusicInterface() {
    UnloadAllMusic();
}

bool SDLMusicInterface::LoadMusic(int theSongId, const std::string& theFileName) {
    auto fp = OpenPakFile(theFileName.c_str(), "rb");
    if (!fp) return false;
    p_fseek(fp.get(), 0, SEEK_END);
    size_t sz = static_cast<size_t>(p_ftell(fp.get()));
    p_fseek(fp.get(), 0, SEEK_SET);
    std::vector<uint8_t> buf(sz);
    if (p_fread(buf.data(), 1, static_cast<int>(sz), fp.get()) != sz) return false;
    std::string ext;
    size_t dot = theFileName.rfind('.');
    if (dot != std::string::npos) ext = StringToLower(theFileName.substr(dot + 1));
    return LoadMusicFromMemory(theSongId, buf.data(), buf.size(), ext);
}

bool SDLMusicInterface::LoadMusicFromMemory(int theSongId, const void* theData, size_t theSize, std::string_view theExtension) {
    if (!mMixer || !theData || theSize == 0) return false;
    std::scoped_lock lk(mMusicMapMutex);
    UnloadMusic(theSongId);

    SDLMusicInfo info;
    bool is_mod = (theExtension == "mo3" || theExtension == "it" || theExtension == "xm" ||
                   theExtension == "s3m" || theExtension == "mod" ||
                   (theSize >= 3 && std::memcmp(theData, "MO3", 3) == 0));

    if (is_mod) {
        auto mpt = std::make_unique<OpenMptMusic>();
        if (!mpt->Load(theData, theSize, PVZ_AUDIO_RATE)) return false;
        info.mOpenMpt = std::move(mpt);
    } else {
        MIX_Audio* a = DecodeAnyAudio(static_cast<const uint8_t*>(theData), theSize);
        if (!a) return false;
        info.mAudio.reset(a);
        auto* tr = new MIX_Track();
        tr->audio = a;
        info.mTrack.reset(tr);
        {
            std::scoped_lock mlk(mMixer->mix_mutex);
            mMixer->music_tracks.push_back(tr);
        }
    }
    mMusicMap.emplace(theSongId, std::move(info));
    return true;
}

bool SDLMusicInterface::IsLoaded(int theSongId) {
    std::scoped_lock lk(mMusicMapMutex);
    return mMusicMap.find(theSongId) != mMusicMap.end();
}

bool SDLMusicInterface::StartMusic(SDLMusicInfo& theMusic, int theOffset, bool noLoop) {
    if (!mMixer) return false;
    if (theMusic.mOpenMpt) {
        theMusic.mOpenMpt->SetLooping(!noLoop);
        theMusic.mOpenMpt->Rewind(theOffset > 0 ? theOffset : 0);
        if (theMusic.mOpenMpt->GetStream()) {
            SDL_SetAudioStreamGain(theMusic.mOpenMpt->GetStream(),
                                   static_cast<float>(theMusic.mVolume * mGlobalVolume));
            SDL_BindAudioStream(mMixer->dev_id, theMusic.mOpenMpt->GetStream());
        }
        return true;
    }
    if (theMusic.mTrack) {
        theMusic.mTrack->pos_frame = 0.0;
        theMusic.mTrack->looping = !noLoop;
        theMusic.mTrack->paused = false;
        theMusic.mTrack->playing = true;
        float g = static_cast<float>(theMusic.mVolume);
        theMusic.mTrack->gain_l = g;
        theMusic.mTrack->gain_r = g;
        return true;
    }
    return false;
}

void SDLMusicInterface::PlayMusic(int theSongId, int theOffset, bool noLoop) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return;
    it->second.mVolume = it->second.mVolumeCap;
    it->second.mVolumeAdd = 0.0;
    it->second.mStopOnFade = false;
    StartMusic(it->second, theOffset, noLoop);
}

void SDLMusicInterface::StopMusic(int theSongId) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return;
    if (it->second.mOpenMpt && it->second.mOpenMpt->GetStream()) {
        SDL_UnbindAudioStream(it->second.mOpenMpt->GetStream());
        SDL_ClearAudioStream(it->second.mOpenMpt->GetStream());
    }
    if (it->second.mTrack) {
        it->second.mTrack->playing = false;
        it->second.mTrack->pos_frame = 0.0;
    }
}

void SDLMusicInterface::PauseMusic(int theSongId) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return;
    if (it->second.mOpenMpt && it->second.mOpenMpt->GetStream()) {
        SDL_UnbindAudioStream(it->second.mOpenMpt->GetStream());
    }
    if (it->second.mTrack) it->second.mTrack->paused = true;
}

void SDLMusicInterface::ResumeMusic(int theSongId) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end() || !mMixer) return;
    if (it->second.mOpenMpt && it->second.mOpenMpt->GetStream()) {
        SDL_BindAudioStream(mMixer->dev_id, it->second.mOpenMpt->GetStream());
    }
    if (it->second.mTrack) it->second.mTrack->paused = false;
}

void SDLMusicInterface::StopAllMusic() {
    std::scoped_lock lk(mMusicMapMutex);
    for (auto& kv : mMusicMap) StopMusic(kv.first);
}

void SDLMusicInterface::UnloadMusic(int theSongId) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return;
    StopMusic(theSongId);
    if (mMixer && it->second.mTrack) {
        std::scoped_lock mlk(mMixer->mix_mutex);
        auto& v = mMixer->music_tracks;
        v.erase(std::remove(v.begin(), v.end(), it->second.mTrack.get()), v.end());
    }
    mMusicMap.erase(it);
}

void SDLMusicInterface::UnloadAllMusic() {
    std::scoped_lock lk(mMusicMapMutex);
    while (!mMusicMap.empty()) UnloadMusic(mMusicMap.begin()->first);
}

void SDLMusicInterface::PauseAllMusic() {
    std::scoped_lock lk(mMusicMapMutex);
    for (auto& kv : mMusicMap) PauseMusic(kv.first);
}

void SDLMusicInterface::ResumeAllMusic() {
    std::scoped_lock lk(mMusicMapMutex);
    for (auto& kv : mMusicMap) ResumeMusic(kv.first);
}

void SDLMusicInterface::FadeIn(int theSongId, int theOffset, double theSpeed, bool noLoop) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return;
    it->second.mVolumeAdd = std::abs(theSpeed);
    it->second.mStopOnFade = false;
    if (theOffset >= 0 || !IsPlaying(theSongId)) {
        it->second.mVolume = 0.0;
        StartMusic(it->second, theOffset, noLoop);
    }
}

void SDLMusicInterface::FadeOut(int theSongId, bool stopSong, double theSpeed) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return;
    it->second.mVolumeAdd = -std::abs(theSpeed);
    it->second.mStopOnFade = stopSong;
}

void SDLMusicInterface::FadeOutAll(bool stopSong, double theSpeed) {
    std::scoped_lock lk(mMusicMapMutex);
    for (auto& kv : mMusicMap) FadeOut(kv.first, stopSong, theSpeed);
}

void SDLMusicInterface::SetSongVolume(int theSongId, double theVolume) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return;
    it->second.mVolume = std::clamp(theVolume, 0.0, it->second.mVolumeCap);
    float g = static_cast<float>(it->second.mVolume);
    if (it->second.mOpenMpt && it->second.mOpenMpt->GetStream()) {
        SDL_SetAudioStreamGain(it->second.mOpenMpt->GetStream(), g * mGlobalVolume);
    }
    if (it->second.mTrack) {
        it->second.mTrack->gain_l = g;
        it->second.mTrack->gain_r = g;
    }
}

void SDLMusicInterface::SetSongMaxVolume(int theSongId, double theMaxVolume) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return;
    it->second.mVolumeCap = std::clamp(theMaxVolume, 0.0, 1.0);
    if (it->second.mVolume > it->second.mVolumeCap) {
        SetSongVolume(theSongId, it->second.mVolumeCap);
    }
}

bool SDLMusicInterface::IsPlaying(int theSongId) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end()) return false;
    if (it->second.mTrack) return it->second.mTrack->playing && !it->second.mTrack->paused;
    return it->second.mOpenMpt != nullptr;
}

void SDLMusicInterface::SetVolume(double theVolume) {
    std::scoped_lock lk(mMusicMapMutex);
    mGlobalVolume = static_cast<float>(std::clamp(theVolume, 0.0, 1.0));
    if (mMixer) mMixer->master_music_gain = mGlobalVolume;
    for (auto& kv : mMusicMap) {
        if (kv.second.mOpenMpt && kv.second.mOpenMpt->GetStream()) {
            SDL_SetAudioStreamGain(kv.second.mOpenMpt->GetStream(),
                                   static_cast<float>(kv.second.mVolume) * mGlobalVolume);
        }
    }
}

void SDLMusicInterface::SetMusicAmplify(int, double) {}

void SDLMusicInterface::Update() {
    std::scoped_lock lk(mMusicMapMutex);
    for (auto& kv : mMusicMap) {
        auto& info = kv.second;
        if (info.mVolumeAdd != 0.0) {
            info.mVolume += info.mVolumeAdd;
            if (info.mVolume >= info.mVolumeCap) {
                info.mVolume = info.mVolumeCap;
                info.mVolumeAdd = 0.0;
            } else if (info.mVolume <= 0.0) {
                info.mVolume = 0.0;
                info.mVolumeAdd = 0.0;
                if (info.mStopOnFade) StopMusic(kv.first);
            }
            float g = static_cast<float>(info.mVolume);
            if (info.mOpenMpt && info.mOpenMpt->GetStream()) {
                SDL_SetAudioStreamGain(info.mOpenMpt->GetStream(), g * mGlobalVolume);
            }
            if (info.mTrack) {
                info.mTrack->gain_l = g;
                info.mTrack->gain_r = g;
            }
        }
    }
}

int SDLMusicInterface::GetMusicOrder(int theSongId) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end() || !it->second.mOpenMpt) return -1;
    return it->second.mOpenMpt->GetOrder();
}

bool SDLMusicInterface::JumpToOrder(int theSongId, int thePackedOrder) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end() || !it->second.mOpenMpt) return false;
    it->second.mOpenMpt->JumpToOrder(thePackedOrder);
    return true;
}

bool SDLMusicInterface::SetChannelVolume(int theSongId, int theChannel, double theVolume) {
    std::scoped_lock lk(mMusicMapMutex);
    auto it = mMusicMap.find(theSongId);
    if (it == mMusicMap.end() || !it->second.mOpenMpt) return false;
    it->second.mOpenMpt->SetChannelVolume(theChannel, theVolume);
    return true;
}

} /* namespace Sexy */
